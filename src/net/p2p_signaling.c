#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "fb96/p2p_signaling.h"
#include "fb96/app_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIG_MAX_PKT  480
#define SIG_RING_CAP 128

typedef struct SigSlot {
    uint16_t len;
    uint8_t  data[SIG_MAX_PKT];
} SigSlot;

struct Fb96SigChannel {
    uint32_t         room_key;
    bool             is_host;
    volatile LONG    running;
    volatile LONG    connected;
    char             broker_label[64];
    HANDLE           thread;
    CRITICAL_SECTION cs;

    SigSlot          tx_ring[SIG_RING_CAP];
    int              tx_head;
    int              tx_tail;

    SigSlot          rx_ring[SIG_RING_CAP];
    int              rx_head;
    int              rx_tail;
};

static const struct {
    const char* host;
    uint16_t    port;
} kPublicBrokers[] = {
    { "broker.hivemq.com",   1883 },
    { "broker.emqx.io",      1883 },
    { "test.mosquitto.org",  1883 }
};

static bool send_all(SOCKET sk, const uint8_t* buf, int len) {
    int sent = 0;
    while (sent < len) {
        int n = send(sk, (const char*)(buf + sent), len - sent, 0);
        if (n <= 0) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) {
                Sleep(2);
                continue;
            }
            return false;
        }
        sent += n;
    }
    return true;
}

static int encode_mqtt_rem_len(uint8_t out[4], int rem_len) {
    int i = 0;
    do {
        uint8_t byte = (uint8_t)(rem_len % 128);
        rem_len /= 128;
        if (rem_len > 0) byte |= 0x80u;
        out[i++] = byte;
    } while (rem_len > 0 && i < 4);
    return i;
}

static SOCKET connect_mqtt_broker(uint32_t room_key, bool is_host, const char* sub_topic, char* out_name, size_t name_cap) {
    for (size_t b = 0; b < sizeof(kPublicBrokers) / sizeof(kPublicBrokers[0]); b++) {
        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        char port_s[16];
        snprintf(port_s, sizeof(port_s), "%u", kPublicBrokers[b].port);
        if (getaddrinfo(kPublicBrokers[b].host, port_s, &hints, &res) != 0 || !res) continue;

        SOCKET sk = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sk == INVALID_SOCKET) { freeaddrinfo(res); continue; }

        /* Non-blocking connect with 2.2s timeout */
        u_long nb = 1;
        ioctlsocket(sk, FIONBIO, &nb);
        connect(sk, res->ai_addr, (int)res->ai_addrlen);
        freeaddrinfo(res);

        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sk, &wfds);
        struct timeval tv = { 2, 200000 };
        if (select(0, NULL, &wfds, NULL, &tv) <= 0) {
            closesocket(sk);
            continue;
        }
        int so_err = 0, so_len = sizeof(so_err);
        getsockopt(sk, SOL_SOCKET, SO_ERROR, (char*)&so_err, &so_len);
        if (so_err != 0) {
            closesocket(sk);
            continue;
        }

        BOOL nodelay = TRUE;
        setsockopt(sk, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));

        /* Send MQTT v3.1.1 CONNECT with unique QPC suffix so Host+Guest or rapid reconnects never collide! */
        LARGE_INTEGER qpc;
        QueryPerformanceCounter(&qpc);
        char cid[56];
        snprintf(cid, sizeof(cid), "fb96_%08X_%c_%08X",
                 room_key, is_host ? 'H' : 'G',
                 (unsigned)(qpc.LowPart ^ ((uint32_t)GetCurrentThreadId() * 2654435761u)));
        uint16_t cid_len = (uint16_t)strlen(cid);
        uint8_t vh[10] = { 0x00, 0x04, 'M', 'Q', 'T', 'T', 0x04, 0x02, 0x00, 0x1E }; /* CleanSession, KeepAlive=30s */
        int rem = 10 + 2 + (int)cid_len;
        uint8_t pkt[128];
        int p = 0;
        pkt[p++] = 0x10u;
        p += encode_mqtt_rem_len(pkt + p, rem);
        memcpy(pkt + p, vh, 10); p += 10;
        pkt[p++] = (uint8_t)(cid_len >> 8);
        pkt[p++] = (uint8_t)(cid_len & 0xFFu);
        memcpy(pkt + p, cid, cid_len); p += cid_len;
        if (!send_all(sk, pkt, p)) { closesocket(sk); continue; }

        /* Wait for CONNACK (4 bytes: 20 02 00 00) */
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sk, &rfds);
        struct timeval rtv = { 2, 0 };
        if (select(0, &rfds, NULL, NULL, &rtv) <= 0) { closesocket(sk); continue; }
        uint8_t connack[4] = {0};
        if (recv(sk, (char*)connack, 4, 0) < 4 || connack[0] != 0x20u || connack[3] != 0x00u) {
            closesocket(sk);
            continue;
        }

        /* Send MQTT SUBSCRIBE QoS 0 to incoming peer topic */
        uint16_t top_len = (uint16_t)strlen(sub_topic);
        int srem = 2 + 2 + (int)top_len + 1;
        p = 0;
        pkt[p++] = 0x82u;
        p += encode_mqtt_rem_len(pkt + p, srem);
        pkt[p++] = 0x00u; pkt[p++] = 0x01u; /* Packet ID = 1 */
        pkt[p++] = (uint8_t)(top_len >> 8);
        pkt[p++] = (uint8_t)(top_len & 0xFFu);
        memcpy(pkt + p, sub_topic, top_len); p += top_len;
        pkt[p++] = 0x00u; /* QoS 0 */
        if (!send_all(sk, pkt, p)) { closesocket(sk); continue; }

        /* Wait for SUBACK (5 bytes: 90 03 00 01 00) so broker confirms topic subscription is active! */
        FD_ZERO(&rfds);
        FD_SET(sk, &rfds);
        struct timeval stv = { 2, 0 };
        if (select(0, &rfds, NULL, NULL, &stv) <= 0) { closesocket(sk); continue; }
        uint8_t suback[5] = {0};
        if (recv(sk, (char*)suback, 5, 0) < 5 || (suback[0] & 0xF0u) != 0x90u || suback[4] >= 0x80u) {
            closesocket(sk);
            continue;
        }

        snprintf(out_name, name_cap, "%s", kPublicBrokers[b].host);
        LOG_INFO("[P2P Sig] Canal automatico de sinalizacao conectado via %s (topico %s)", out_name, sub_topic);
        return sk;
    }
    return INVALID_SOCKET;
}

static DWORD WINAPI sig_worker_thread(LPVOID param) {
    Fb96SigChannel* ch = (Fb96SigChannel*)param;
    char pub_topic[64], sub_topic[64];
    snprintf(pub_topic, sizeof(pub_topic), "fb96/v1/%08X/%s", ch->room_key, ch->is_host ? "h2g" : "g2h");
    snprintf(sub_topic, sizeof(sub_topic), "fb96/v1/%08X/%s", ch->room_key, ch->is_host ? "g2h" : "h2g");
    uint16_t pub_top_len = (uint16_t)strlen(pub_topic);

    uint8_t rx_stream[8192];
    int rx_len = 0;

    while (InterlockedCompareExchange(&ch->running, 1, 1) == 1) {
        SOCKET sk = connect_mqtt_broker(ch->room_key, ch->is_host, sub_topic, ch->broker_label, sizeof(ch->broker_label));
        if (sk == INVALID_SOCKET) {
            for (int w = 0; w < 10 && InterlockedCompareExchange(&ch->running, 1, 1) == 1; w++) Sleep(100);
            continue;
        }

        InterlockedExchange(&ch->connected, 1);
        rx_len = 0;
        uint64_t last_ping_ms = GetTickCount64();

        while (InterlockedCompareExchange(&ch->running, 1, 1) == 1) {
            bool did_work = false;

            /* 1. Flush all queued outgoing packets as MQTT QoS 0 PUBLISH frames */
            for (;;) {
                SigSlot item;
                bool has_item = false;
                EnterCriticalSection(&ch->cs);
                if (ch->tx_tail != ch->tx_head) {
                    item = ch->tx_ring[ch->tx_tail];
                    ch->tx_tail = (ch->tx_tail + 1) % SIG_RING_CAP;
                    has_item = true;
                }
                LeaveCriticalSection(&ch->cs);
                if (!has_item) break;

                uint8_t frame[600];
                int rem = 2 + (int)pub_top_len + (int)item.len;
                int p = 0;
                frame[p++] = 0x30u; /* PUBLISH QoS 0 */
                p += encode_mqtt_rem_len(frame + p, rem);
                frame[p++] = (uint8_t)(pub_top_len >> 8);
                frame[p++] = (uint8_t)(pub_top_len & 0xFFu);
                memcpy(frame + p, pub_topic, pub_top_len); p += pub_top_len;
                memcpy(frame + p, item.data, item.len); p += item.len;
                if (!send_all(sk, frame, p)) {
                    rx_len = -1;
                    break;
                }
                did_work = true;
            }
            if (rx_len < 0) break;

            /* 2. Read incoming TCP stream non-blockingly and parse MQTT packets */
            int space = (int)sizeof(rx_stream) - rx_len;
            if (space > 0) {
                int n = recv(sk, (char*)(rx_stream + rx_len), space, 0);
                if (n > 0) {
                    rx_len += n;
                    did_work = true;
                } else if (n == 0) {
                    break; /* Remote closed */
                } else {
                    int err = WSAGetLastError();
                    if (err != WSAEWOULDBLOCK) break;
                }
            }

            /* Parse complete MQTT frames in rx_stream */
            int parse_off = 0;
            while (parse_off + 2 <= rx_len) {
                uint8_t ftype = rx_stream[parse_off];
                int mult = 1, rem_val = 0, idx = parse_off + 1;
                bool got_len = false;
                while (idx < rx_len && idx < parse_off + 5) {
                    uint8_t eb = rx_stream[idx++];
                    rem_val += (eb & 127) * mult;
                    mult *= 128;
                    if ((eb & 0x80u) == 0) { got_len = true; break; }
                }
                if (!got_len) break;
                if (idx + rem_val > rx_len) break; /* Wait for rest of frame */

                if ((ftype & 0xF0u) == 0x30u && rem_val >= 2) {
                    /* PUBLISH packet */
                    const uint8_t* pl = rx_stream + idx;
                    uint16_t tlen = (uint16_t)(((uint16_t)pl[0] << 8) | pl[1]);
                    int hdr_skip = 2 + (int)tlen;
                    if (((ftype >> 1) & 3u) > 0) hdr_skip += 2; /* QoS > 0 packet identifier */
                    int body_len = rem_val - hdr_skip;
                    if (body_len > 0 && body_len <= SIG_MAX_PKT) {
                        EnterCriticalSection(&ch->cs);
                        int next_head = (ch->rx_head + 1) % SIG_RING_CAP;
                        if (next_head == ch->rx_tail) {
                            ch->rx_tail = (ch->rx_tail + 1) % SIG_RING_CAP; /* Drop oldest on overflow */
                        }
                        ch->rx_ring[ch->rx_head].len = (uint16_t)body_len;
                        memcpy(ch->rx_ring[ch->rx_head].data, pl + hdr_skip, (size_t)body_len);
                        ch->rx_head = next_head;
                        LeaveCriticalSection(&ch->cs);
                    }
                }
                parse_off = idx + rem_val;
            }
            if (parse_off > 0) {
                if (parse_off < rx_len) {
                    memmove(rx_stream, rx_stream + parse_off, (size_t)(rx_len - parse_off));
                }
                rx_len -= parse_off;
            }

            /* 3. MQTT PINGREQ every 15s */
            uint64_t now = GetTickCount64();
            if (now - last_ping_ms >= 15000ull) {
                last_ping_ms = now;
                uint8_t pingreq[2] = { 0xC0u, 0x00u };
                if (!send_all(sk, pingreq, 2)) break;
            }

            if (!did_work) Sleep(2);
        }

        InterlockedExchange(&ch->connected, 0);
        closesocket(sk);
    }
    return 0;
}

Fb96SigChannel* fb96_sig_start(uint32_t room_key, bool is_host) {
    if (room_key == 0) return NULL;
    Fb96SigChannel* ch = (Fb96SigChannel*)calloc(1, sizeof(Fb96SigChannel));
    if (!ch) return NULL;
    ch->room_key = room_key;
    ch->is_host = is_host;
    ch->running = 1;
    InitializeCriticalSection(&ch->cs);
    ch->thread = CreateThread(NULL, 0, sig_worker_thread, ch, 0, NULL);
    return ch;
}

void fb96_sig_stop(Fb96SigChannel* ch) {
    if (!ch) return;
    InterlockedExchange(&ch->running, 0);
    if (ch->thread) {
        WaitForSingleObject(ch->thread, 2500);
        CloseHandle(ch->thread);
    }
    DeleteCriticalSection(&ch->cs);
    free(ch);
}

bool fb96_sig_is_connected(const Fb96SigChannel* ch) {
    if (!ch) return false;
    return InterlockedCompareExchange((volatile LONG*)&ch->connected, 0, 0) != 0;
}

const char* fb96_sig_broker_name(const Fb96SigChannel* ch) {
    return (ch && ch->broker_label[0]) ? ch->broker_label : "";
}

bool fb96_sig_send(Fb96SigChannel* ch, const void* data, size_t len) {
    if (!ch || !data || len == 0 || len > SIG_MAX_PKT) return false;
    EnterCriticalSection(&ch->cs);
    int next_head = (ch->tx_head + 1) % SIG_RING_CAP;
    if (next_head == ch->tx_tail) {
        ch->tx_tail = (ch->tx_tail + 1) % SIG_RING_CAP;
    }
    ch->tx_ring[ch->tx_head].len = (uint16_t)len;
    memcpy(ch->tx_ring[ch->tx_head].data, data, len);
    ch->tx_head = next_head;
    LeaveCriticalSection(&ch->cs);
    return true;
}

int fb96_sig_recv(Fb96SigChannel* ch, void* out_buf, size_t cap) {
    if (!ch || !out_buf || cap == 0) return 0;
    int got = 0;
    EnterCriticalSection(&ch->cs);
    if (ch->rx_tail != ch->rx_head) {
        uint16_t len = ch->rx_ring[ch->rx_tail].len;
        if (len <= cap) {
            memcpy(out_buf, ch->rx_ring[ch->rx_tail].data, len);
            got = (int)len;
        }
        ch->rx_tail = (ch->rx_tail + 1) % SIG_RING_CAP;
    }
    LeaveCriticalSection(&ch->cs);
    return got;
}
