#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "fb96/netplay_p2p.h"
#include "fb96/p2p_signaling.h"
#include "fb96/recomp_runtime.h"
#include "fb96/app_log.h"
#include "input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* --------------------------------------------------------------------------
 * Wire Protocol Magic & Packet Types (UDP Peer-to-Peer + Zero-Hosting Signaling)
 * -------------------------------------------------------------------------- */
#define FB96_MAGIC 0x36394246u /* 'FB96' little-endian */

enum {
    PKT_DISCOVER_BEACON = 1, /* Broadcast by Host on LAN/VPN port 27961 */
    PKT_HELLO           = 2, /* Connection & NAT hole-punch handshake */
    PKT_LOBBY_STATE     = 3, /* Ready state, nickname, ROM hash check & RTT ping/pong */
    PKT_START_MATCH     = 4, /* Host -> Guest deterministic match start + seed */
    PKT_START_ACK       = 5, /* Guest -> Host ack */
    PKT_INPUT_BUNDLE    = 6, /* Rollback redundant input + periodic WRAM checksum */
    PKT_PING            = 7,
    PKT_PONG            = 8,
    PKT_DISCONNECT      = 9,
    PKT_ENDPOINT_SYNC   = 10, /* Auto-exchanges STUN WAN + LAN endpoints for simultaneous hole-punch */
    PKT_MATCH_FORFEIT   = 11  /* Player exited match -> opponent wins by W.O., room stays alive for Lobby! */
};

#pragma pack(push, 1)
typedef struct PktHeader {
    uint32_t magic;
    uint8_t  type;
    uint8_t  version;
    uint16_t payload_len;
    uint32_t room_key;
    uint32_t seq;
} PktHeader;

typedef struct PktMatchForfeit {
    PktHeader hdr;
    uint32_t  match_seed;
} PktMatchForfeit;

typedef struct PktEndpointSync {
    PktHeader hdr;
    uint32_t  lan_ip_be;
    uint16_t  lan_port;
    uint32_t  wan_ip_be;
    uint16_t  wan_port;
} PktEndpointSync;

typedef struct PktBeacon {
    PktHeader hdr;
    uint16_t  host_port;
    uint32_t  rom_crc4;
    char      host_name[32];
    char      token[160];
} PktBeacon;

typedef struct PktHello {
    PktHeader hdr;
    uint8_t   is_host;
    uint8_t   input_delay;
    uint32_t  rom_crc4;
    uint32_t  send_tick_ms;
    char      nickname[32];
    char      rom_sha256[65];
} PktHello;

typedef struct PktLobbyState {
    PktHeader hdr;
    uint8_t   ready;
    uint8_t   rom_ok;
    uint8_t   input_delay;
    uint32_t  match_seed;
    uint32_t  ping_echo_ms;
    uint32_t  send_tick_ms;
    char      nickname[32];
} PktLobbyState;

typedef struct PktStartMatch {
    PktHeader hdr;
    uint32_t  match_seed;
    uint8_t   input_delay;
} PktStartMatch;

typedef struct PktInputBundle {
    PktHeader hdr;
    uint32_t  start_frame;              /* Oldest frame included in inputs[0] (starts at peer_acked + 1!) */
    uint8_t   count;                    /* Up to FB96_P2P_INPUT_REDUNDANCY (32): inputs[k] = start_frame + k */
    int32_t   ack_remote_frame;         /* Highest contiguous remote frame received (-1 if none) */
    uint16_t  inputs[FB96_P2P_INPUT_REDUNDANCY];
    uint32_t  checksum_frame;           /* Frame of periodic FNV-1a64 state hash (0xFFFFFFFF if none) */
    uint64_t  checksum_fnv64;
    uint32_t  send_tick_ms;
    uint32_t  echo_tick_ms;
} PktInputBundle;
#pragma pack(pop)

/* --------------------------------------------------------------------------
 * Ring-buffer structures for Deterministic Rollback Netcode
 * -------------------------------------------------------------------------- */
#define INPUT_HIST_MASK 2047u
#define SNAP_RING_SIZE  32

typedef struct FrameSnap {
    uint32_t frame;
    bool     valid;
    uint8_t* data;
} FrameSnap;

#define MAX_PUNCH_TARGETS 8

struct Fb96P2PSession {
    SOCKET   sock;
    SOCKET   disc_sock;
    uint16_t discovery_port;
    bool     wsa_ok;

    Fb96SigChannel* sig;

    Fb96P2PStatus st;
    char     local_rom_sha[65];
    uint32_t local_rom_crc4;

    uint32_t my_lan_ip_be;
    uint16_t my_lan_port;
    uint32_t my_wan_ip_be;
    uint16_t my_wan_port;

    struct sockaddr_in peer_addr;
    bool               has_peer_addr;
    struct sockaddr_in initial_punch_targets[MAX_PUNCH_TARGETS];
    int                initial_punch_count;
    struct sockaddr_in punch_targets[MAX_PUNCH_TARGETS];
    int                punch_count;
    bool               udp_direct_locked;
    uint32_t           last_udp_rx_ms;
    uint32_t           last_sig_sync_ms;
    uint32_t           last_stun_refresh_ms;
    struct sockaddr_in stun_srv_addr;
    bool               has_stun_srv_addr;

    uint32_t tx_seq;
    uint32_t last_rx_ms;
    uint32_t last_tx_ms;
    uint32_t last_beacon_ms;
    uint32_t last_remote_tick_ms;
    uint32_t last_ended_seed;
    bool     peer_left_room;
    bool     start_acked;

    /* Discovered LAN/VPN rooms */
    Fb96DiscoveredRoom discovered[FB96_P2P_MAX_DISCOVERED];
    int                discovered_count;

    /* Rollback Netcode buffers */
    int       state_blob_size;
    FrameSnap snaps[SNAP_RING_SIZE];

    uint16_t local_inputs[INPUT_HIST_MASK + 1u];
    bool     has_local_input[INPUT_HIST_MASK + 1u];

    uint16_t remote_inputs[INPUT_HIST_MASK + 1u];
    bool     has_remote_input[INPUT_HIST_MASK + 1u];

    uint64_t local_checksums[INPUT_HIST_MASK + 1u];
    uint32_t local_checksum_frame[INPUT_HIST_MASK + 1u];

    int32_t  highest_local_frame;
    int32_t  highest_remote_frame;   /* Highest contiguous confirmed remote frame */
    int32_t  peer_acked_local_frame; /* Highest frame our peer has confirmed from us */
    uint32_t pace_counter;
};

static uint32_t now_ms(void) {
    return (uint32_t)GetTickCount64();
}

static uint32_t parse_rom_crc4(const char* sha_hex) {
    if (!sha_hex || strlen(sha_hex) < 8) return 0x1BA75780u;
    char tmp[9] = {0};
    memcpy(tmp, sha_hex, 8);
    return (uint32_t)strtoul(tmp, NULL, 16);
}

/* 64-bit FNV-1a checksum over deterministic gameplay WRAM ($0000..$1FFF) */
static uint64_t compute_gameplay_wram_fnv64(const Snes* snes) {
    uint64_t h = 14695981039346656037ull;
    for (uint32_t i = 0; i < 0x2000u; i++) {
        h ^= (uint64_t)snes->ram[i];
        h *= 1099511628211ull;
    }
    return h;
}

/* --------------------------------------------------------------------------
 * Crockford-style Base32 Token Codec ("FB96-1-XXXX-XXXX-...")
 * Binary payload = 20 bytes (160 bits -> 32 Base32 chars):
 *   [0..3]   LAN IPv4 (network byte order)
 *   [4..5]   LAN port (big-endian)
 *   [6..9]   WAN IPv4 (network byte order, 0 if none)
 *   [10..11] WAN port (big-endian, 0 if none)
 *   [12..15] Room Key (big-endian)
 *   [16..19] ROM CRC4 ^ Checksum
 * -------------------------------------------------------------------------- */
static const char kB32[33] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static int b32_val(char c) {
    c = (char)toupper((unsigned char)c);
    if (c == 'O') c = '0';
    if (c == 'I' || c == 'L') c = '1';
    const char* p = strchr(kB32, c);
    return p ? (int)(p - kB32) : -1;
}

bool fb96_p2p_encode_token(uint32_t lan_ip_be, uint16_t lan_port,
                           uint32_t wan_ip_be, uint16_t wan_port,
                           uint32_t room_key, uint32_t rom_crc4,
                           char* out_token, size_t cap) {
    if (!out_token || cap < 48) return false;
    uint8_t raw[20];
    memcpy(raw + 0, &lan_ip_be, 4);
    raw[4] = (uint8_t)(lan_port >> 8);
    raw[5] = (uint8_t)(lan_port & 0xFFu);
    memcpy(raw + 6, &wan_ip_be, 4);
    raw[10] = (uint8_t)(wan_port >> 8);
    raw[11] = (uint8_t)(wan_port & 0xFFu);
    raw[12] = (uint8_t)(room_key >> 24);
    raw[13] = (uint8_t)(room_key >> 16);
    raw[14] = (uint8_t)(room_key >> 8);
    raw[15] = (uint8_t)(room_key & 0xFFu);
    raw[16] = (uint8_t)(rom_crc4 >> 24);
    raw[17] = (uint8_t)(rom_crc4 >> 16);
    raw[18] = (uint8_t)(rom_crc4 >> 8);
    raw[19] = (uint8_t)(rom_crc4 & 0xFFu);

    char b32[33];
    uint32_t bitbuf = 0;
    int bits = 0, out_i = 0;
    for (int i = 0; i < 20; i++) {
        bitbuf = (bitbuf << 8) | raw[i];
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            b32[out_i++] = kB32[(bitbuf >> bits) & 31u];
        }
    }
    b32[32] = '\0';

    snprintf(out_token, cap, "FB96-1-%.8s-%.8s-%.8s-%.8s",
             b32, b32 + 8, b32 + 16, b32 + 24);
    return true;
}

bool fb96_p2p_decode_token(const char* token,
                           uint32_t* out_lan_ip_be, uint16_t* out_lan_port,
                           uint32_t* out_wan_ip_be, uint16_t* out_wan_port,
                           uint32_t* out_room_key, uint32_t* out_rom_crc4) {
    if (!token) return false;
    while (*token && isspace((unsigned char)*token)) token++;

    /* Also accept 8-char Short Room Code ("FB96-3E23517B" or bare "3E23517B") or raw "IP:Port"! */
    if (_strnicmp(token, "FB96-", 5) != 0) {
        const char* colon = strchr(token, ':');
        if (colon) {
            char host[64] = {0};
            size_t hlen = (size_t)(colon - token);
            if (hlen == 0 || hlen >= sizeof(host)) return false;
            memcpy(host, token, hlen);
            int port = atoi(colon + 1);
            if (port <= 0 || port > 65535) return false;
            struct in_addr addr;
            if (inet_pton(AF_INET, host, &addr) != 1) return false;
            if (out_lan_ip_be) *out_lan_ip_be = addr.s_addr;
            if (out_lan_port)  *out_lan_port  = (uint16_t)port;
            if (out_wan_ip_be) *out_wan_ip_be = 0;
            if (out_wan_port)  *out_wan_port  = 0;
            if (out_room_key)  *out_room_key  = 0;
            if (out_rom_crc4)  *out_rom_crc4  = 0;
            return true;
        }
        /* Check bare 8-hex-digit Short Room Code */
        char hex8[9] = {0};
        int hn = 0;
        for (const char* q = token; *q && hn < 9; q++) {
            if (*q == '-' || isspace((unsigned char)*q)) continue;
            if (!isxdigit((unsigned char)*q)) { hn = -1; break; }
            hex8[hn++] = *q;
        }
        if (hn == 8) {
            uint32_t rk = (uint32_t)strtoul(hex8, NULL, 16);
            if (rk == 0) return false;
            if (out_lan_ip_be) *out_lan_ip_be = 0;
            if (out_lan_port)  *out_lan_port  = 0;
            if (out_wan_ip_be) *out_wan_ip_be = 0;
            if (out_wan_port)  *out_wan_port  = 0;
            if (out_room_key)  *out_room_key  = rk;
            if (out_rom_crc4)  *out_rom_crc4  = 0;
            return true;
        }
        return false;
    }

    const char* p = token + 5;
    /* Check "FB96-XXXXXXXX" 8-hex Short Room Code before 32-char Base32 token */
    {
        char hex8[10] = {0};
        int hn = 0;
        bool all_hex = true;
        for (const char* q = p; *q; q++) {
            if (*q == '-' || isspace((unsigned char)*q)) continue;
            if (!isxdigit((unsigned char)*q) || hn >= 9) { all_hex = false; break; }
            hex8[hn++] = *q;
        }
        if (all_hex && hn == 8) {
            uint32_t rk = (uint32_t)strtoul(hex8, NULL, 16);
            if (rk == 0) return false;
            if (out_lan_ip_be) *out_lan_ip_be = 0;
            if (out_lan_port)  *out_lan_port  = 0;
            if (out_wan_ip_be) *out_wan_ip_be = 0;
            if (out_wan_port)  *out_wan_port  = 0;
            if (out_room_key)  *out_room_key  = rk;
            if (out_rom_crc4)  *out_rom_crc4  = 0;
            return true;
        }
    }
    if (*p == '1') p++;
    char clean[33];
    int n = 0;
    while (*p && n < 32) {
        if (*p == '-' || isspace((unsigned char)*p)) { p++; continue; }
        int v = b32_val(*p++);
        if (v < 0) return false;
        clean[n++] = (char)v;
    }
    if (n != 32) return false;

    uint8_t raw[20];
    uint32_t bitbuf = 0;
    int bits = 0, bi = 0;
    for (int i = 0; i < 32; i++) {
        bitbuf = (bitbuf << 5) | (uint32_t)clean[i];
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            raw[bi++] = (uint8_t)((bitbuf >> bits) & 0xFFu);
        }
    }
    if (bi != 20) return false;

    uint32_t lan_ip = 0, wan_ip = 0;
    memcpy(&lan_ip, raw + 0, 4);
    memcpy(&wan_ip, raw + 6, 4);
    uint16_t lan_pt = (uint16_t)(((uint16_t)raw[4] << 8) | raw[5]);
    uint16_t wan_pt = (uint16_t)(((uint16_t)raw[10] << 8) | raw[11]);
    uint32_t rkey   = ((uint32_t)raw[12] << 24) | ((uint32_t)raw[13] << 16) | ((uint32_t)raw[14] << 8) | raw[15];
    uint32_t rcrc   = ((uint32_t)raw[16] << 24) | ((uint32_t)raw[17] << 16) | ((uint32_t)raw[18] << 8) | raw[19];

    if (lan_pt == 0 && wan_pt == 0) return false;
    if (out_lan_ip_be) *out_lan_ip_be = lan_ip;
    if (out_lan_port)  *out_lan_port  = lan_pt;
    if (out_wan_ip_be) *out_wan_ip_be = wan_ip;
    if (out_wan_port)  *out_wan_port  = wan_pt;
    if (out_room_key)  *out_room_key  = rkey;
    if (out_rom_crc4)  *out_rom_crc4  = rcrc;
    return true;
}

/* --------------------------------------------------------------------------
 * Local IP detection + RFC 5389 Public STUN Reflexive Endpoint Discovery
 * (Uses standard free public STUN servers only to read our own external IP:Port;
 *  zero user data or hosting ever touches any server, and works 100% offline on LAN/VPN!)
 * -------------------------------------------------------------------------- */
static uint32_t detect_primary_lan_ip_be(void) {
    SOCKET tmp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (tmp != INVALID_SOCKET) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(53);
        inet_pton(AF_INET, "8.8.8.8", &dst.sin_addr);
        if (connect(tmp, (struct sockaddr*)&dst, sizeof(dst)) == 0) {
            struct sockaddr_in loc;
            int len = sizeof(loc);
            if (getsockname(tmp, (struct sockaddr*)&loc, &len) == 0 && loc.sin_addr.s_addr != 0) {
                closesocket(tmp);
                return loc.sin_addr.s_addr;
            }
        }
        closesocket(tmp);
    }
    uint32_t lo = 0;
    inet_pton(AF_INET, "127.0.0.1", &lo);
    return lo;
}

static bool parse_stun_binding_response(const uint8_t* resp, int n, uint32_t* out_wan_ip_be, uint16_t* out_wan_port) {
    if (n < 20 || resp[0] != 0x01 || resp[1] != 0x01) return false;
    if (resp[4] != 0x21 || resp[5] != 0x12 || resp[6] != 0xA4 || resp[7] != 0x42) return false;
    int pos = 20;
    while (pos + 4 <= n) {
        uint16_t atype = (uint16_t)(((uint16_t)resp[pos] << 8) | resp[pos + 1]);
        uint16_t alen  = (uint16_t)(((uint16_t)resp[pos + 2] << 8) | resp[pos + 3]);
        pos += 4;
        if (pos + alen > n) break;
        if (atype == 0x0020 && alen >= 8 && resp[pos + 1] == 0x01) {
            uint16_t xport = (uint16_t)(((uint16_t)resp[pos + 2] << 8) | resp[pos + 3]) ^ 0x2112u;
            uint8_t xip[4] = {
                (uint8_t)(resp[pos + 4] ^ 0x21u),
                (uint8_t)(resp[pos + 5] ^ 0x12u),
                (uint8_t)(resp[pos + 6] ^ 0xA4u),
                (uint8_t)(resp[pos + 7] ^ 0x42u)
            };
            memcpy(out_wan_ip_be, xip, 4);
            *out_wan_port = xport;
            return true;
        } else if (atype == 0x0001 && alen >= 8 && resp[pos + 1] == 0x01) {
            uint16_t mport = (uint16_t)(((uint16_t)resp[pos + 2] << 8) | resp[pos + 3]);
            memcpy(out_wan_ip_be, resp + pos + 4, 4);
            *out_wan_port = mport;
            return true;
        }
        pos += (alen + 3) & ~3;
    }
    return false;
}

static bool probe_public_stun(SOCKET sock, uint32_t* out_wan_ip_be, uint16_t* out_wan_port,
                              struct sockaddr_in* out_srv_addr, bool* out_has_srv) {
    static const struct { const char* host; uint16_t port; } kStunServers[] = {
        { "stun.cloudflare.com", 3478 },
        { "stun.l.google.com",   19302 }
    };
    uint8_t req[20] = {
        0x00, 0x01, /* Binding Request */
        0x00, 0x00, /* Length = 0 */
        0x21, 0x12, 0xA4, 0x42, /* Magic Cookie */
        0x46, 0x42, 0x39, 0x36, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08
    };

    for (size_t s = 0; s < sizeof(kStunServers) / sizeof(kStunServers[0]); s++) {
        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        char port_s[16];
        snprintf(port_s, sizeof(port_s), "%u", kStunServers[s].port);
        if (getaddrinfo(kStunServers[s].host, port_s, &hints, &res) != 0 || !res) continue;

        struct sockaddr_in srv_addr;
        memcpy(&srv_addr, res->ai_addr, sizeof(srv_addr));
        sendto(sock, (const char*)req, sizeof(req), 0, res->ai_addr, (int)res->ai_addrlen);
        freeaddrinfo(res);

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        struct timeval tv = { 0, 350000 }; /* 350 ms non-blocking timeout */
        if (select(0, &rfds, NULL, NULL, &tv) > 0) {
            uint8_t resp[256];
            struct sockaddr_in from;
            int flen = sizeof(from);
            int n = recvfrom(sock, (char*)resp, sizeof(resp), 0, (struct sockaddr*)&from, &flen);
            if (parse_stun_binding_response(resp, n, out_wan_ip_be, out_wan_port)) {
                if (out_srv_addr) *out_srv_addr = srv_addr;
                if (out_has_srv)  *out_has_srv  = true;
                return true;
            }
        }
    }
    return false;
}

static void format_ipv4_port(uint32_t ip_be, uint16_t port, char* out, size_t cap) {
    struct in_addr a;
    a.s_addr = ip_be;
    char ip_s[32] = "0.0.0.0";
    inet_ntop(AF_INET, &a, ip_s, sizeof(ip_s));
    snprintf(out, cap, "%s:%u", ip_s, (unsigned)port);
}

/* --------------------------------------------------------------------------
 * Windows Clipboard Helpers
 * -------------------------------------------------------------------------- */
bool fb96_clipboard_copy_text(const char* text) {
    if (!text || !text[0]) return false;
    if (!OpenClipboard(NULL)) return false;
    EmptyClipboard();
    size_t len = strlen(text) + 1u;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, len);
    if (!hMem) { CloseClipboard(); return false; }
    void* ptr = GlobalLock(hMem);
    if (ptr) {
        memcpy(ptr, text, len);
        GlobalUnlock(hMem);
        SetClipboardData(CF_TEXT, hMem);
    }
    CloseClipboard();
    return true;
}

bool fb96_clipboard_paste_text(char* out_buf, size_t cap) {
    if (!out_buf || cap == 0) return false;
    out_buf[0] = '\0';
    if (!OpenClipboard(NULL)) return false;
    HANDLE hData = GetClipboardData(CF_TEXT);
    bool ok = false;
    if (hData) {
        const char* src = (const char*)GlobalLock(hData);
        if (src) {
            size_t j = 0;
            for (size_t i = 0; src[i] && j + 1 < cap; i++) {
                if (src[i] == '\r' || src[i] == '\n') break;
                if (!isspace((unsigned char)src[i])) out_buf[j++] = src[i];
            }
            out_buf[j] = '\0';
            ok = (j > 0);
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return ok;
}

/* --------------------------------------------------------------------------
 * Session Lifecycle & Socket Management
 * -------------------------------------------------------------------------- */
static void close_main_sock(Fb96P2PSession* s) {
    if (s->sock != INVALID_SOCKET) {
        closesocket(s->sock);
        s->sock = INVALID_SOCKET;
    }
}

static void free_snaps(Fb96P2PSession* s) {
    for (int i = 0; i < SNAP_RING_SIZE; i++) {
        free(s->snaps[i].data);
        s->snaps[i].data = NULL;
        s->snaps[i].valid = false;
    }
}

Fb96P2PSession* fb96_p2p_create(void) {
    Fb96P2PSession* s = (Fb96P2PSession*)calloc(1, sizeof(Fb96P2PSession));
    if (!s) return NULL;
    s->sock = INVALID_SOCKET;
    s->disc_sock = INVALID_SOCKET;
    WSADATA wsa;
    s->wsa_ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    s->st.state = FB96_P2P_IDLE;
    snprintf(s->st.status_msg, sizeof(s->st.status_msg), "Pronto para criar ou entrar em sala P2P.");
    return s;
}

void fb96_p2p_destroy(Fb96P2PSession* s) {
    if (!s) return;
    fb96_p2p_leave(s, NULL);
    if (s->disc_sock != INVALID_SOCKET) closesocket(s->disc_sock);
    free_snaps(s);
    if (s->wsa_ok) WSACleanup();
    free(s);
}

static bool open_udp_socket(uint16_t preferred_port, SOCKET* out_sock, uint16_t* out_bound_port) {
    SOCKET sk = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sk == INVALID_SOCKET) return false;

    BOOL bcast = TRUE;
    setsockopt(sk, SOL_SOCKET, SO_BROADCAST, (const char*)&bcast, sizeof(bcast));
    int rcvbuf = 262144, sndbuf = 262144;
    setsockopt(sk, SOL_SOCKET, SO_RCVBUF, (const char*)&rcvbuf, sizeof(rcvbuf));
    setsockopt(sk, SOL_SOCKET, SO_SNDBUF, (const char*)&sndbuf, sizeof(sndbuf));

    /* Disable Windows UDP WSAECONNRESET (SIO_UDP_CONNRESET = 0x9800000C) */
    DWORD bytes_ret = 0;
    BOOL new_behav = FALSE;
    WSAIoctl(sk, 0x9800000Cu, &new_behav, sizeof(new_behav), NULL, 0, &bytes_ret, NULL, NULL);

    struct sockaddr_in local_addr;
    memset(&local_addr, 0, sizeof(local_addr));
    local_addr.sin_family = AF_INET;
    local_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    local_addr.sin_port = htons(preferred_port);

    if (bind(sk, (struct sockaddr*)&local_addr, sizeof(local_addr)) != 0) {
        /* Fallback to OS ephemeral port if preferred_port is busy (e.g. 2 instances on same PC!) */
        local_addr.sin_port = htons(0);
        if (bind(sk, (struct sockaddr*)&local_addr, sizeof(local_addr)) != 0) {
            closesocket(sk);
            return false;
        }
    }

    u_long nonblock = 1;
    ioctlsocket(sk, FIONBIO, &nonblock);

    int alen = sizeof(local_addr);
    getsockname(sk, (struct sockaddr*)&local_addr, &alen);
    *out_sock = sk;
    *out_bound_port = ntohs(local_addr.sin_port);
    return true;
}

static void stamp_pkt_header(Fb96P2PSession* s, void* pkt_buf, size_t total_len, uint8_t type) {
    PktHeader* h = (PktHeader*)pkt_buf;
    h->magic = FB96_MAGIC;
    h->type = type;
    h->version = 1;
    h->payload_len = (uint16_t)(total_len - sizeof(PktHeader));
    h->room_key = s->st.room_key;
    h->seq = ++s->tx_seq;
}

static void send_pkt(Fb96P2PSession* s, const struct sockaddr_in* dst, void* pkt_buf, size_t total_len, uint8_t type) {
    if (s->sock == INVALID_SOCKET || !dst) return;
    stamp_pkt_header(s, pkt_buf, total_len, type);
    sendto(s->sock, (const char*)pkt_buf, (int)total_len, 0, (const struct sockaddr*)dst, sizeof(*dst));
}

static void add_punch_candidate_one(Fb96P2PSession* s, uint32_t ip_be, uint16_t port_host_order) {
    if (ip_be == 0 || port_host_order == 0) return;
    uint16_t nport = htons(port_host_order);
    for (int i = 0; i < s->punch_count; i++) {
        if (s->punch_targets[i].sin_addr.s_addr == ip_be && s->punch_targets[i].sin_port == nport) return;
    }
    if (s->punch_count < MAX_PUNCH_TARGETS) {
        struct sockaddr_in* a = &s->punch_targets[s->punch_count++];
        memset(a, 0, sizeof(*a));
        a->sin_family = AF_INET;
        a->sin_addr.s_addr = ip_be;
        a->sin_port = nport;
    }
}

static void register_peer_endpoints(Fb96P2PSession* s, uint32_t lip_be, uint16_t lpt, uint32_t wip_be, uint16_t wpt) {
    /* Prefer WAN first if peer is on a different public IP (inter-city!), plus neighboring ports for sequential NATs */
    bool same_public_ip = (wip_be != 0 && s->my_wan_ip_be != 0 && wip_be == s->my_wan_ip_be);
    if (!same_public_ip && wip_be != 0 && wpt != 0) {
        add_punch_candidate_one(s, wip_be, wpt);
        if (wpt < 65534u) add_punch_candidate_one(s, wip_be, (uint16_t)(wpt + 1u));
        if (wpt > 1024u)  add_punch_candidate_one(s, wip_be, (uint16_t)(wpt - 1u));
        if (wpt < 65533u) add_punch_candidate_one(s, wip_be, (uint16_t)(wpt + 2u));
        add_punch_candidate_one(s, lip_be, lpt);
    } else {
        add_punch_candidate_one(s, lip_be, lpt);
        add_punch_candidate_one(s, wip_be, wpt);
        if (wip_be != 0 && wpt != 0 && wpt < 65534u) add_punch_candidate_one(s, wip_be, (uint16_t)(wpt + 1u));
    }

    if (!s->udp_direct_locked && s->punch_count > 0) {
        s->peer_addr = s->punch_targets[0];
        s->has_peer_addr = true;
        format_ipv4_port(s->peer_addr.sin_addr.s_addr, ntohs(s->peer_addr.sin_port),
                         s->st.peer_endpoint, sizeof(s->st.peer_endpoint));
    }
}

/* Sends packet via Direct UDP (all hole-punch candidates until locked) AND optional Signaling/CGNAT Tunnel */
static void send_pkt_hybrid(Fb96P2PSession* s, void* pkt_buf, size_t total_len, uint8_t type, bool also_via_tunnel) {
    stamp_pkt_header(s, pkt_buf, total_len, type);
    if (s->sock != INVALID_SOCKET) {
        if (s->udp_direct_locked && s->has_peer_addr) {
            sendto(s->sock, (const char*)pkt_buf, (int)total_len, 0, (const struct sockaddr*)&s->peer_addr, sizeof(s->peer_addr));
        } else {
            for (int i = 0; i < s->punch_count; i++) {
                sendto(s->sock, (const char*)pkt_buf, (int)total_len, 0,
                       (const struct sockaddr*)&s->punch_targets[i], sizeof(s->punch_targets[i]));
            }
        }
    }
    if (also_via_tunnel && s->sig) {
        fb96_sig_send(s->sig, pkt_buf, total_len);
    }
}

/* --------------------------------------------------------------------------
 * LAN / VPN Broadcast Room Discovery (Zero Server!)
 * -------------------------------------------------------------------------- */
bool fb96_p2p_start_discovery(Fb96P2PSession* s, uint16_t discovery_port) {
    if (!s || !s->wsa_ok) return false;
    if (s->disc_sock != INVALID_SOCKET) return true;
    s->discovery_port = discovery_port ? discovery_port : FB96_P2P_DISCOVERY_PORT;

    SOCKET d = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (d == INVALID_SOCKET) return false;
    BOOL reuse = TRUE;
    setsockopt(d, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(s->discovery_port);
    if (bind(d, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        closesocket(d);
        return false;
    }
    u_long nb = 1;
    ioctlsocket(d, FIONBIO, &nb);
    s->disc_sock = d;
    return true;
}

void fb96_p2p_poll_discovery(Fb96P2PSession* s) {
    if (!s || s->disc_sock == INVALID_SOCKET) return;
    uint32_t t = now_ms();
    PktBeacon b;
    struct sockaddr_in from;
    int flen = sizeof(from);
    while (recvfrom(s->disc_sock, (char*)&b, sizeof(b), 0, (struct sockaddr*)&from, &flen) >= (int)sizeof(PktHeader)) {
        if (b.hdr.magic == FB96_MAGIC && b.hdr.type == PKT_DISCOVER_BEACON) {
            /* Ignore our own beacon when hosting on the same machine */
            if (s->sock != INVALID_SOCKET && s->st.is_host && b.hdr.room_key == s->st.room_key) {
                flen = sizeof(from);
                continue;
            }
            int slot = -1;
            for (int i = 0; i < s->discovered_count; i++) {
                if (s->discovered[i].room_key == b.hdr.room_key) { slot = i; break; }
            }
            if (slot < 0) {
                if (s->discovered_count < FB96_P2P_MAX_DISCOVERED) slot = s->discovered_count++;
                else slot = FB96_P2P_MAX_DISCOVERED - 1;
            }
            Fb96DiscoveredRoom* r = &s->discovered[slot];
            b.host_name[sizeof(b.host_name) - 1] = '\0';
            b.token[sizeof(b.token) - 1] = '\0';
            snprintf(r->host_name, sizeof(r->host_name), "%s", b.host_name);
            snprintf(r->room_title, sizeof(r->room_title), "Sala de %s", b.host_name);
            snprintf(r->token, sizeof(r->token), "%s", b.token);
            format_ipv4_port(from.sin_addr.s_addr, b.host_port, r->addr_str, sizeof(r->addr_str));
            r->room_key = b.hdr.room_key;
            r->last_seen_ms = t;
        }
        flen = sizeof(from);
    }

    /* Expire stale beacons (> 6 seconds old) */
    int w = 0;
    for (int i = 0; i < s->discovered_count; i++) {
        if (t - s->discovered[i].last_seen_ms <= 6000u) {
            if (w != i) s->discovered[w] = s->discovered[i];
            w++;
        }
    }
    s->discovered_count = w;
}

int fb96_p2p_get_discovered_rooms(Fb96P2PSession* s, Fb96DiscoveredRoom* out_rooms, int max_rooms) {
    if (!s || !out_rooms || max_rooms <= 0) return 0;
    fb96_p2p_poll_discovery(s);
    int n = (s->discovered_count < max_rooms) ? s->discovered_count : max_rooms;
    memcpy(out_rooms, s->discovered, (size_t)n * sizeof(Fb96DiscoveredRoom));
    return n;
}

/* --------------------------------------------------------------------------
 * Host & Join Room Setup
 * -------------------------------------------------------------------------- */
static void reset_session_common(Fb96P2PSession* s, const char* nickname, int input_delay, const char* rom_sha256_hex) {
    if (s->sig) {
        fb96_sig_stop(s->sig);
        s->sig = NULL;
    }
    close_main_sock(s);
    free_snaps(s);
    memset(&s->st, 0, sizeof(s->st));
    s->my_lan_ip_be = 0;
    s->my_lan_port = 0;
    s->my_wan_ip_be = 0;
    s->my_wan_port = 0;
    s->has_peer_addr = false;
    s->initial_punch_count = 0;
    s->punch_count = 0;
    s->udp_direct_locked = false;
    s->last_udp_rx_ms = 0;
    s->last_sig_sync_ms = 0;
    s->last_stun_refresh_ms = 0;
    s->has_stun_srv_addr = false;
    s->tx_seq = 0;
    s->last_ended_seed = 0;
    s->peer_left_room = false;
    s->start_acked = false;
    s->last_rx_ms = 0;
    s->last_tx_ms = 0;
    s->last_beacon_ms = 0;
    s->st.input_delay = (input_delay >= 0 && input_delay <= 4) ? input_delay : 1;
    snprintf(s->st.local_name, sizeof(s->st.local_name), "%s", (nickname && nickname[0]) ? nickname : "Jogador");
    snprintf(s->local_rom_sha, sizeof(s->local_rom_sha), "%s", rom_sha256_hex ? rom_sha256_hex : "");
    s->local_rom_crc4 = parse_rom_crc4(s->local_rom_sha);
}

bool fb96_p2p_host_room(Fb96P2PSession* s, const char* nickname, uint16_t preferred_port,
                        int input_delay, const char* rom_sha256_hex, bool use_stun) {
    if (!s || !s->wsa_ok) return false;
    reset_session_common(s, nickname, input_delay, rom_sha256_hex);

    if (!open_udp_socket(preferred_port, &s->sock, &s->st.bound_port)) {
        s->st.state = FB96_P2P_ERROR;
        snprintf(s->st.status_msg, sizeof(s->st.status_msg), "Erro ao abrir porta UDP local.");
        return false;
    }

    uint32_t lan_ip = detect_primary_lan_ip_be();
    uint32_t wan_ip = 0;
    uint16_t wan_port = 0;
    if (use_stun) {
        s->st.stun_resolved = probe_public_stun(s->sock, &wan_ip, &wan_port, &s->stun_srv_addr, &s->has_stun_srv_addr);
    }
    s->my_lan_ip_be = lan_ip;
    s->my_lan_port  = s->st.bound_port;
    s->my_wan_ip_be = wan_ip;
    s->my_wan_port  = wan_port;
    s->last_stun_refresh_ms = now_ms();

    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    s->st.room_key = ((uint32_t)qpc.LowPart ^ (now_ms() * 2654435761u)) | 1u;
    s->st.match_seed = (uint32_t)(qpc.HighPart ^ qpc.LowPart ^ 0x96FB1996u) & 0xFFFFu;
    if (s->st.match_seed == 0) s->st.match_seed = 0x5A96u;
    s->st.is_host = true;
    s->st.room_alive = true;
    s->st.state = FB96_P2P_HOSTING_LOBBY;
    snprintf(s->st.short_code, sizeof(s->st.short_code), "FB96-%08X", s->st.room_key);

    format_ipv4_port(lan_ip, s->st.bound_port, s->st.lan_endpoint, sizeof(s->st.lan_endpoint));
    if (s->st.stun_resolved) {
        format_ipv4_port(wan_ip, wan_port, s->st.wan_endpoint, sizeof(s->st.wan_endpoint));
    } else {
        snprintf(s->st.wan_endpoint, sizeof(s->st.wan_endpoint), "(LAN / VPN Direto)");
    }

    fb96_p2p_encode_token(lan_ip, s->st.bound_port, wan_ip, wan_port,
                          s->st.room_key, s->local_rom_crc4,
                          s->st.local_token, sizeof(s->st.local_token));
    snprintf(s->st.room_token, sizeof(s->st.room_token), "%s", s->st.local_token);

    /* Start automatic zero-hosting NAT rendezvous & CGNAT fallback channel */
    if (use_stun) {
        s->sig = fb96_sig_start(s->st.room_key, true);
    }

    snprintf(s->st.status_msg, sizeof(s->st.status_msg),
             "Sala criada! Envie o Codigo %s (ou o Token copiado) ao seu amigo.", s->st.short_code);
    LOG_INFO("[P2P] Host iniciado em %s (WAN=%s) Code=%s Token=%s",
             s->st.lan_endpoint, s->st.wan_endpoint, s->st.short_code, s->st.local_token);
    return true;
}

bool fb96_p2p_host_connect_guest_token(Fb96P2PSession* s, const char* guest_token) {
    if (!s || s->sock == INVALID_SOCKET || !s->st.is_host) return false;
    uint32_t lip = 0, wip = 0, rkey = 0, rcrc = 0;
    uint16_t lpt = 0, wpt = 0;
    if (!fb96_p2p_decode_token(guest_token, &lip, &lpt, &wip, &wpt, &rkey, &rcrc)) return false;
    register_peer_endpoints(s, lip, lpt, wip, wpt);
    snprintf(s->st.status_msg, sizeof(s->st.status_msg), "Perfurando NAT simultaneo rumo ao convidado...");
    return true;
}

bool fb96_p2p_join_room(Fb96P2PSession* s, const char* nickname, const char* host_token,
                        uint16_t preferred_local_port, int input_delay,
                        const char* rom_sha256_hex, bool use_stun) {
    if (!s || !s->wsa_ok) return false;
    uint32_t host_lip = 0, host_wip = 0, rkey = 0, rcrc = 0;
    uint16_t host_lpt = 0, host_wpt = 0;
    if (!fb96_p2p_decode_token(host_token, &host_lip, &host_lpt, &host_wip, &host_wpt, &rkey, &rcrc)) {
        s->st.state = FB96_P2P_ERROR;
        snprintf(s->st.status_msg, sizeof(s->st.status_msg), "Codigo/Token invalido! Verifique o texto colado.");
        return false;
    }
    uint32_t join_crc4 = parse_rom_crc4(rom_sha256_hex);
    if (rcrc != 0 && rom_sha256_hex && rom_sha256_hex[0] && rcrc != join_crc4) {
        s->st.state = FB96_P2P_ERROR;
        snprintf(s->st.status_msg, sizeof(s->st.status_msg), "ROM incompativel com a do Host (SHA-256 diferente)!");
        return false;
    }

    reset_session_common(s, nickname, input_delay, rom_sha256_hex);
    if (!open_udp_socket(preferred_local_port, &s->sock, &s->st.bound_port)) {
        s->st.state = FB96_P2P_ERROR;
        snprintf(s->st.status_msg, sizeof(s->st.status_msg), "Falha ao abrir socket UDP local.");
        return false;
    }

    uint32_t my_lip = detect_primary_lan_ip_be();
    uint32_t my_wip = 0;
    uint16_t my_wpt = 0;
    if (use_stun) {
        s->st.stun_resolved = probe_public_stun(s->sock, &my_wip, &my_wpt, &s->stun_srv_addr, &s->has_stun_srv_addr);
    }
    s->my_lan_ip_be = my_lip;
    s->my_lan_port  = s->st.bound_port;
    s->my_wan_ip_be = my_wip;
    s->my_wan_port  = my_wpt;
    s->last_stun_refresh_ms = now_ms();

    s->st.is_host = false;
    s->st.room_alive = true;
    s->st.room_key = rkey;
    s->st.state = FB96_P2P_JOINING_LOBBY;
    if (rkey != 0) snprintf(s->st.short_code, sizeof(s->st.short_code), "FB96-%08X", rkey);
    format_ipv4_port(my_lip, s->st.bound_port, s->st.lan_endpoint, sizeof(s->st.lan_endpoint));
    if (s->st.stun_resolved) format_ipv4_port(my_wip, my_wpt, s->st.wan_endpoint, sizeof(s->st.wan_endpoint));
    else snprintf(s->st.wan_endpoint, sizeof(s->st.wan_endpoint), "(LAN / VPN Direto)");

    fb96_p2p_encode_token(my_lip, s->st.bound_port, my_wip, my_wpt,
                          s->st.room_key, s->local_rom_crc4,
                          s->st.local_token, sizeof(s->st.local_token));
    /* Preserve the Host's invite token/code in room_token so Guest can reconnect or copy the Room Token! */
    snprintf(s->st.room_token, sizeof(s->st.room_token), "%s", host_token);

    /* Register WAN + neighboring ports + LAN punch candidates (and preserve them for reconnection!) */
    register_peer_endpoints(s, host_lip, host_lpt, host_wip, host_wpt);
    s->initial_punch_count = s->punch_count;
    memcpy(s->initial_punch_targets, s->punch_targets, sizeof(s->punch_targets));

    /* Start automatic signaling & CGNAT tunnel so Host automatically learns Guest's WAN IP:Port! */
    if (use_stun && rkey != 0) {
        s->sig = fb96_sig_start(rkey, false);
    }

    snprintf(s->st.status_msg, sizeof(s->st.status_msg),
             "Conectando a sala %s (Hole-Punch UDP + Sinalizacao Automatica)...",
             s->st.short_code[0] ? s->st.short_code : s->st.peer_endpoint);
    LOG_INFO("[P2P] Entrando na sala key=%08X alvo=%s", s->st.room_key, s->st.peer_endpoint);
    return true;
}

void fb96_p2p_set_ready(Fb96P2PSession* s, bool ready) {
    if (!s) return;
    s->st.local_ready = ready;
}

static void award_victory_wo(Fb96P2PSession* s, bool opponent_closed_app, const char* custom_reason) {
    s->last_ended_seed = s->st.match_seed;
    s->peer_left_room = opponent_closed_app;
    s->st.local_ready = false;
    s->st.remote_ready = false;
    s->st.outcome = FB96_OUTCOME_VICTORY_WO;
    s->st.room_alive = (s->sock != INVALID_SOCKET);
    snprintf(s->st.winner_name, sizeof(s->st.winner_name), "%s", s->st.local_name);
    snprintf(s->st.quitter_name, sizeof(s->st.quitter_name), "%s",
             s->st.remote_name[0] ? s->st.remote_name : "Adversario");
    snprintf(s->st.outcome_title, sizeof(s->st.outcome_title),
             "VITORIA POR W.O.  —  %s SAIU!", s->st.quitter_name);
    if (custom_reason && custom_reason[0]) {
        snprintf(s->st.status_msg, sizeof(s->st.status_msg), "%s", custom_reason);
    } else {
        snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                 "%s abandonou a partida! Vitoria concedida a %s.",
                 s->st.quitter_name, s->st.winner_name);
    }
    s->st.state = FB96_P2P_FINISHED;
    free_snaps(s);
    LOG_INFO("[P2P] Vitoria por W.O. declarada para %s (saiu: %s, app_closed=%d)",
             s->st.winner_name, s->st.quitter_name, opponent_closed_app ? 1 : 0);
}

void fb96_p2p_forfeit_match(Fb96P2PSession* s) {
    if (!s) return;
    if (s->sock != INVALID_SOCKET || s->sig != NULL) {
        PktMatchForfeit mf;
        memset(&mf, 0, sizeof(mf));
        mf.match_seed = s->st.match_seed;
        /* Burst 5 UDP packets + Tunnel frame so opponent gets W.O. Victory in <25ms! */
        for (int i = 0; i < 5; i++) {
            send_pkt_hybrid(s, &mf, sizeof(mf), PKT_MATCH_FORFEIT, i == 0);
        }
    }
    s->last_ended_seed = s->st.match_seed;
    s->peer_left_room = false;
    s->st.local_ready = false;
    s->st.remote_ready = false;
    s->st.outcome = FB96_OUTCOME_DEFEAT_FORFEIT;
    s->st.room_alive = (s->sock != INVALID_SOCKET);
    snprintf(s->st.winner_name, sizeof(s->st.winner_name), "%s",
             s->st.remote_name[0] ? s->st.remote_name : "Adversario");
    snprintf(s->st.quitter_name, sizeof(s->st.quitter_name), "%s", s->st.local_name);
    snprintf(s->st.outcome_title, sizeof(s->st.outcome_title), "DERROTA POR ABANDONO (W.O.)");
    snprintf(s->st.status_msg, sizeof(s->st.status_msg),
             "Voce saiu da partida. Vitoria concedida a %s!", s->st.winner_name);
    s->st.state = FB96_P2P_FINISHED;
    free_snaps(s);
    LOG_INFO("[P2P] Jogador local (%s) abandonou a partida -> Vitoria por W.O. para %s",
             s->st.quitter_name, s->st.winner_name);
}

bool fb96_p2p_return_to_lobby(Fb96P2PSession* s) {
    if (!s || s->sock == INVALID_SOCKET) return false;
    s->st.local_ready = false;
    s->st.remote_ready = false;
    s->st.outcome = FB96_OUTCOME_NONE;
    s->st.outcome_title[0] = '\0';
    s->start_acked = false;

    /* Roll a fresh match seed on Host so stale packets from the previous match can never re-trigger */
    if (s->st.is_host) {
        LARGE_INTEGER qpc;
        QueryPerformanceCounter(&qpc);
        uint32_t next_seed = (uint32_t)(qpc.LowPart ^ (now_ms() * 1103515245u)) & 0xFFFFu;
        if (next_seed == 0 || next_seed == s->last_ended_seed) next_seed = (s->last_ended_seed + 0x1357u) & 0xFFFFu;
        if (next_seed == 0) next_seed = 0x5A96u;
        s->st.match_seed = next_seed;
    }

    if (s->peer_left_room) {
        /* Opponent closed the whole app or timed out: reset peer slot, keep Room open in Lobby! */
        s->peer_left_room = false;
        s->st.peer_connected = false;
        s->st.rom_verified = false;
        s->udp_direct_locked = false;
        s->st.udp_direct = false;
        if (s->st.is_host) {
            s->has_peer_addr = false;
            s->punch_count = 0;
            s->st.remote_name[0] = '\0';
            s->st.peer_endpoint[0] = '\0';
            s->st.state = FB96_P2P_HOSTING_LOBBY;
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "De volta a Sala de Lobby (%s)! Aguardando reconexao ou novo jogador.", s->st.short_code);
        } else {
            /* Restore Host's initial punch targets so Guest keeps punching toward Host too! */
            s->punch_count = s->initial_punch_count;
            memcpy(s->punch_targets, s->initial_punch_targets, sizeof(s->punch_targets));
            s->has_peer_addr = (s->punch_count > 0);
            if (s->has_peer_addr) s->peer_addr = s->punch_targets[0];
            s->st.state = FB96_P2P_JOINING_LOBBY;
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "De volta a Sala de Lobby! Aguardando reconexao com a sala %s...", s->st.short_code);
        }
    } else if (s->st.peer_connected) {
        s->st.state = FB96_P2P_LOBBY_CONNECTED;
        snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                 "De volta a Sala de Lobby com %s! Marque PRONTO para nova partida.", s->st.remote_name);
    } else {
        s->st.state = s->st.is_host ? FB96_P2P_HOSTING_LOBBY : FB96_P2P_JOINING_LOBBY;
    }
    return true;
}

void fb96_p2p_leave(Fb96P2PSession* s, const char* reason) {
    if (!s) return;
    if (s->sock != INVALID_SOCKET || s->sig != NULL) {
        PktHeader bye = {0};
        /* Burst 5 UDP disconnect packets + 1 Tunnel packet so remote side detects exit instantaneously! */
        for (int i = 0; i < 5; i++) {
            send_pkt_hybrid(s, &bye, sizeof(bye), PKT_DISCONNECT, i == 0);
            if (i == 0 && s->sock != INVALID_SOCKET) Sleep(2);
        }
    }
    if (s->sig) {
        Sleep(45); /* Ensure worker thread flushes TCP frame before closing socket */
        fb96_sig_stop(s->sig);
        s->sig = NULL;
    }
    close_main_sock(s);
    free_snaps(s);
    s->st.room_alive = false;
    s->st.peer_connected = false;
    s->st.sig_connected = false;
    s->st.udp_direct = false;
    s->st.local_ready = false;
    s->st.remote_ready = false;
    if (reason && reason[0]) {
        s->st.state = FB96_P2P_FINISHED;
        snprintf(s->st.status_msg, sizeof(s->st.status_msg), "%s", reason);
    } else {
        s->st.state = FB96_P2P_IDLE;
        snprintf(s->st.status_msg, sizeof(s->st.status_msg), "Sessao P2P encerrada.");
    }
}

/* --------------------------------------------------------------------------
 * Unified Lobby Packet Processor (handles both Direct UDP and Auto-Signaling/Tunnel)
 * -------------------------------------------------------------------------- */
static bool handle_lobby_packet(Fb96P2PSession* s, const uint8_t* rx, int n,
                                const struct sockaddr_in* udp_from, uint32_t t, bool* io_trigger_start) {
    if (n < (int)sizeof(PktHeader)) return true;
    const PktHeader* h = (const PktHeader*)rx;
    if (h->magic != FB96_MAGIC) return true;
    if (h->type == PKT_DISCOVER_BEACON) return true; /* Never lock peer_addr onto a LAN broadcast beacon! */
    if (s->st.room_key != 0 && h->room_key != 0 && h->room_key != s->st.room_key) return true;
    if (s->st.room_key == 0 && h->room_key != 0) s->st.room_key = h->room_key;

    s->last_rx_ms = t;
    if (udp_from) {
        /* Direct UDP packet traversed NAT! Lock onto exact verified UDP address! */
        bool first_lock = !s->udp_direct_locked;
        s->peer_addr = *udp_from;
        s->has_peer_addr = true;
        s->udp_direct_locked = true;
        s->st.udp_direct = true;
        s->last_udp_rx_ms = t;
        format_ipv4_port(udp_from->sin_addr.s_addr, ntohs(udp_from->sin_port),
                         s->st.peer_endpoint, sizeof(s->st.peer_endpoint));
        if (first_lock) {
            LOG_INFO("[P2P] Furo de NAT UDP Direto confirmado com %s!", s->st.peer_endpoint);
        }
    } else if (!s->udp_direct_locked) {
        snprintf(s->st.peer_endpoint, sizeof(s->st.peer_endpoint), "Tunel Auto CGNAT");
    }

    if (h->type == PKT_ENDPOINT_SYNC && n >= (int)sizeof(PktEndpointSync)) {
        const PktEndpointSync* es = (const PktEndpointSync*)rx;
        register_peer_endpoints(s, es->lan_ip_be, es->lan_port, es->wan_ip_be, es->wan_port);
        /* Immediately fire simultaneous UDP Hole-Punch packets toward newly learned peer WAN:Port! */
        if (!s->udp_direct_locked && s->sock != INVALID_SOCKET) {
            PktHello hel;
            memset(&hel, 0, sizeof(hel));
            hel.is_host = s->st.is_host ? 1 : 0;
            hel.input_delay = (uint8_t)s->st.input_delay;
            hel.rom_crc4 = s->local_rom_crc4;
            hel.send_tick_ms = t;
            snprintf(hel.nickname, sizeof(hel.nickname), "%s", s->st.local_name);
            snprintf(hel.rom_sha256, sizeof(hel.rom_sha256), "%s", s->local_rom_sha);
            send_pkt_hybrid(s, &hel, sizeof(hel), PKT_HELLO, false);
        }
        return true;
    }

    if (h->type == PKT_HELLO && n >= (int)sizeof(PktHello)) {
        const PktHello* ph = (const PktHello*)rx;
        snprintf(s->st.remote_name, sizeof(s->st.remote_name), "%.31s", ph->nickname);
        bool sha_match = (s->local_rom_sha[0] == '\0' || ph->rom_sha256[0] == '\0' ||
                          _stricmp(s->local_rom_sha, ph->rom_sha256) == 0);
        s->st.rom_verified = sha_match;
        s->last_remote_tick_ms = ph->send_tick_ms;
        if (!sha_match) {
            s->st.state = FB96_P2P_ERROR;
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "ROM diferente entre %s e %s! Ambos precisam da mesma ROM.",
                     s->st.local_name, s->st.remote_name);
            return false;
        }
        s->st.peer_connected = true;
        if (s->st.state == FB96_P2P_HOSTING_LOBBY || s->st.state == FB96_P2P_JOINING_LOBBY) {
            s->st.state = FB96_P2P_LOBBY_CONNECTED;
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "Conectado com %s (%s)! Marque PRONTO para iniciar.",
                     s->st.remote_name, s->st.udp_direct ? "UDP Direto" : "Tunel Auto CGNAT");
            LOG_INFO("[P2P] Par conectado no lobby: %s (%s)", s->st.remote_name, s->st.peer_endpoint);
        }
    } else if (h->type == PKT_LOBBY_STATE && n >= (int)sizeof(PktLobbyState)) {
        const PktLobbyState* ls = (const PktLobbyState*)rx;
        snprintf(s->st.remote_name, sizeof(s->st.remote_name), "%.31s", ls->nickname);
        s->st.peer_connected = true;
        s->st.rom_verified = (ls->rom_ok != 0);
        s->st.remote_ready = (ls->ready != 0);
        s->last_remote_tick_ms = ls->send_tick_ms;
        if (ls->ping_echo_ms != 0 && t >= ls->ping_echo_ms) {
            int rtt = (int)(t - ls->ping_echo_ms);
            s->st.ping_ms = (s->st.ping_ms == 0) ? rtt : ((s->st.ping_ms * 3 + rtt) / 4);
        }
        if (!s->st.is_host) {
            s->st.match_seed = ls->match_seed;
            s->st.input_delay = ls->input_delay;
        }
        if (s->st.state == FB96_P2P_HOSTING_LOBBY || s->st.state == FB96_P2P_JOINING_LOBBY) {
            s->st.state = FB96_P2P_LOBBY_CONNECTED;
        }
    } else if (h->type == PKT_START_MATCH && !s->st.is_host) {
        const PktStartMatch* sm = (const PktStartMatch*)rx;
        /* Ignore stale PKT_START_MATCH from a previously ended match or when local player isn't READY! */
        if (sm->match_seed == s->last_ended_seed || !s->st.local_ready) return true;
        s->st.match_seed = sm->match_seed;
        s->st.input_delay = sm->input_delay;
        PktHeader ack = {0};
        for (int k = 0; k < 3; k++) send_pkt_hybrid(s, &ack, sizeof(ack), PKT_START_ACK, true);
        *io_trigger_start = true;
    } else if (h->type == PKT_START_ACK && s->st.is_host) {
        if (!s->st.local_ready || !s->st.remote_ready) return true;
        s->start_acked = true;
        *io_trigger_start = true;
    } else if (h->type == PKT_MATCH_FORFEIT) {
        /* Ignore duplicate forfeit packets once already in Lobby or Result screen */
        return true;
    } else if (h->type == PKT_DISCONNECT) {
        if (s->st.is_host) {
            /* Guest left the Lobby -> Host stays in Lobby with room open! */
            s->st.peer_connected = false;
            s->st.remote_ready = false;
            s->st.local_ready = false;
            s->udp_direct_locked = false;
            s->st.udp_direct = false;
            s->has_peer_addr = false;
            s->punch_count = 0;
            s->st.remote_name[0] = '\0';
            s->st.peer_endpoint[0] = '\0';
            if (s->st.state == FB96_P2P_LOBBY_CONNECTED) {
                s->st.state = FB96_P2P_HOSTING_LOBBY;
            }
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "O convidado saiu da sala. Aguardando reconexao ou novo jogador...");
            return true;
        } else {
            fb96_p2p_leave(s, "O Host encerrou a sala de Lobby.");
            return false;
        }
    }
    return true;
}

bool fb96_p2p_lobby_tick(Fb96P2PSession* s) {
    if (!s || s->sock == INVALID_SOCKET) return false;
    uint32_t t = now_ms();
    bool trigger_match_start = false;
    s->st.sig_connected = fb96_sig_is_connected(s->sig);

    /* 1. Drain Direct UDP packets (and non-blocking STUN NAT-mapping refresh responses!) */
    uint8_t rx[512];
    struct sockaddr_in from;
    int flen = sizeof(from);
    int n = 0;
    while ((n = recvfrom(s->sock, (char*)rx, sizeof(rx), 0, (struct sockaddr*)&from, &flen)) >= (int)sizeof(PktHeader)) {
        uint32_t refreshed_wip = 0;
        uint16_t refreshed_wpt = 0;
        if (n >= 20 && parse_stun_binding_response(rx, n, &refreshed_wip, &refreshed_wpt)) {
            if (refreshed_wip != 0 && refreshed_wpt != 0 &&
                (refreshed_wip != s->my_wan_ip_be || refreshed_wpt != s->my_wan_port)) {
                s->my_wan_ip_be = refreshed_wip;
                s->my_wan_port  = refreshed_wpt;
                format_ipv4_port(refreshed_wip, refreshed_wpt, s->st.wan_endpoint, sizeof(s->st.wan_endpoint));
                fb96_p2p_encode_token(s->my_lan_ip_be, s->st.bound_port, refreshed_wip, refreshed_wpt,
                                      s->st.room_key, s->local_rom_crc4,
                                      s->st.local_token, sizeof(s->st.local_token));
                if (s->st.is_host) {
                    snprintf(s->st.room_token, sizeof(s->st.room_token), "%s", s->st.local_token);
                }
                LOG_INFO("[P2P] Porta publica CGNAT atualizada via STUN: %s", s->st.wan_endpoint);
            }
            flen = sizeof(from);
            continue;
        }
        if (n >= (int)sizeof(PktHeader)) {
            if (!handle_lobby_packet(s, rx, n, &from, t, &trigger_match_start)) return false;
        }
        flen = sizeof(from);
    }

    /* 2. Drain Automatic Signaling / CGNAT Tunnel packets */
    while (s->sig && (n = fb96_sig_recv(s->sig, rx, sizeof(rx))) >= (int)sizeof(PktHeader)) {
        if (!handle_lobby_packet(s, rx, n, NULL, t, &trigger_match_start)) return false;
    }

    /* 2b. Lobby Peer Liveness Watchdog (if connected peer closed app without PKT_DISCONNECT arriving,
     *     free the slot after 6 seconds so they or another friend can reconnect with the same Token!) */
    if (s->st.peer_connected && s->last_rx_ms != 0 && (t - s->last_rx_ms > 6000u)) {
        LOG_INFO("[P2P] Par sem resposta no Lobby por >6s; reabrindo vaga para reconexao na sala %s.", s->st.short_code);
        s->st.peer_connected = false;
        s->st.remote_ready = false;
        s->st.local_ready = false;
        s->st.rom_verified = false;
        s->udp_direct_locked = false;
        s->st.udp_direct = false;
        if (s->st.is_host) {
            s->has_peer_addr = false;
            s->punch_count = 0;
            s->st.remote_name[0] = '\0';
            s->st.peer_endpoint[0] = '\0';
            s->st.state = FB96_P2P_HOSTING_LOBBY;
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "Conexao encerrada pelo convidado. Sala %s aberta para reconexao!", s->st.short_code);
        } else {
            s->punch_count = s->initial_punch_count;
            memcpy(s->punch_targets, s->initial_punch_targets, sizeof(s->punch_targets));
            s->st.state = FB96_P2P_JOINING_LOBBY;
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "Host sem resposta. Tentando reconectar automaticamente a sala %s...", s->st.short_code);
        }
    }

    /* 2c. Keep Host/Guest CGNAT UDP mapping alive & up-to-date every 12s while waiting in Lobby! */
    if (!s->st.peer_connected && s->has_stun_srv_addr && (t - s->last_stun_refresh_ms >= 12000u)) {
        s->last_stun_refresh_ms = t;
        static const uint8_t kStunReq[20] = {
            0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xA4, 0x42,
            0x46, 0x42, 0x39, 0x36, 0x09, 0x09, 0x09, 0x09, 0x09, 0x09, 0x09, 0x09
        };
        sendto(s->sock, (const char*)kStunReq, sizeof(kStunReq), 0,
               (const struct sockaddr*)&s->stun_srv_addr, sizeof(s->stun_srv_addr));
    }

    /* 3. Host broadcasts LAN/VPN discovery beacon (global 255.255.255.255 + /24 subnet + loopback) every 750 ms */
    if (s->st.is_host && s->st.state == FB96_P2P_HOSTING_LOBBY && (t - s->last_beacon_ms >= 750u)) {
        s->last_beacon_ms = t;
        PktBeacon b;
        memset(&b, 0, sizeof(b));
        b.host_port = s->st.bound_port;
        b.rom_crc4 = s->local_rom_crc4;
        snprintf(b.host_name, sizeof(b.host_name), "%s", s->st.local_name);
        snprintf(b.token, sizeof(b.token), "%s", s->st.local_token);
        uint16_t dport = s->discovery_port ? s->discovery_port : FB96_P2P_DISCOVERY_PORT;

        struct sockaddr_in bcast_addr;
        memset(&bcast_addr, 0, sizeof(bcast_addr));
        bcast_addr.sin_family = AF_INET;
        bcast_addr.sin_port = htons(dport);
        bcast_addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        send_pkt(s, &bcast_addr, &b, sizeof(b), PKT_DISCOVER_BEACON);

        /* Also send directed /24 subnet broadcast (e.g. x.x.x.255) — required on Windows 11 with VirtualBox/Hyper-V NICs! */
        if (s->my_lan_ip_be != 0) {
            bcast_addr.sin_addr.s_addr = s->my_lan_ip_be | htonl(0x000000FFu);
            send_pkt(s, &bcast_addr, &b, sizeof(b), PKT_DISCOVER_BEACON);
        }

        inet_pton(AF_INET, "127.0.0.1", &bcast_addr.sin_addr);
        send_pkt(s, &bcast_addr, &b, sizeof(b), PKT_DISCOVER_BEACON);
    }

    /* 4. Exchange STUN WAN+LAN Endpoints over Signaling every 250 ms until Direct UDP locks! */
    if (s->sig && s->st.sig_connected && !s->udp_direct_locked && (t - s->last_sig_sync_ms >= 250u)) {
        s->last_sig_sync_ms = t;
        PktEndpointSync es;
        memset(&es, 0, sizeof(es));
        es.lan_ip_be = s->my_lan_ip_be;
        es.lan_port  = s->my_lan_port;
        es.wan_ip_be = s->my_wan_ip_be;
        es.wan_port  = s->my_wan_port;
        stamp_pkt_header(s, &es, sizeof(es), PKT_ENDPOINT_SYNC);
        fb96_sig_send(s->sig, &es, sizeof(es));
    }

    /* 5. Periodic Hello / Lobby State keepalive & RTT probe every 120 ms */
    if (t - s->last_tx_ms >= 120u) {
        s->last_tx_ms = t;
        bool use_tunnel_ctrl = (s->sig != NULL && !s->udp_direct_locked);
        if (!s->st.peer_connected) {
            PktHello hel;
            memset(&hel, 0, sizeof(hel));
            hel.is_host = s->st.is_host ? 1 : 0;
            hel.input_delay = (uint8_t)s->st.input_delay;
            hel.rom_crc4 = s->local_rom_crc4;
            hel.send_tick_ms = t;
            snprintf(hel.nickname, sizeof(hel.nickname), "%s", s->st.local_name);
            snprintf(hel.rom_sha256, sizeof(hel.rom_sha256), "%s", s->local_rom_sha);
            send_pkt_hybrid(s, &hel, sizeof(hel), PKT_HELLO, use_tunnel_ctrl);
        } else {
            PktHello hel;
            memset(&hel, 0, sizeof(hel));
            hel.is_host = s->st.is_host ? 1 : 0;
            hel.input_delay = (uint8_t)s->st.input_delay;
            hel.rom_crc4 = s->local_rom_crc4;
            hel.send_tick_ms = t;
            snprintf(hel.nickname, sizeof(hel.nickname), "%s", s->st.local_name);
            snprintf(hel.rom_sha256, sizeof(hel.rom_sha256), "%s", s->local_rom_sha);
            send_pkt_hybrid(s, &hel, sizeof(hel), PKT_HELLO, use_tunnel_ctrl);

            PktLobbyState ls;
            memset(&ls, 0, sizeof(ls));
            ls.ready = s->st.local_ready ? 1 : 0;
            ls.rom_ok = s->st.rom_verified ? 1 : 0;
            ls.input_delay = (uint8_t)s->st.input_delay;
            ls.match_seed = s->st.match_seed;
            ls.ping_echo_ms = s->last_remote_tick_ms;
            ls.send_tick_ms = t;
            snprintf(ls.nickname, sizeof(ls.nickname), "%s", s->st.local_name);
            send_pkt_hybrid(s, &ls, sizeof(ls), PKT_LOBBY_STATE, use_tunnel_ctrl);

            if (s->st.is_host && s->st.rom_verified && s->st.local_ready && s->st.remote_ready) {
                /* If running over CGNAT Tunnel (UDP blocked by ISP), ensure at least 3-frame input delay
                 * so ~150ms TCP broker RTT stays silky-smooth! */
                uint8_t eff_delay = (uint8_t)s->st.input_delay;
                if (!s->udp_direct_locked && eff_delay < 3u) {
                    eff_delay = 3u;
                    s->st.input_delay = 3;
                }
                PktStartMatch sm;
                memset(&sm, 0, sizeof(sm));
                sm.match_seed = s->st.match_seed;
                sm.input_delay = eff_delay;
                send_pkt_hybrid(s, &sm, sizeof(sm), PKT_START_MATCH, true);
            }
        }
    }

    return trigger_match_start;
}

/* --------------------------------------------------------------------------
 * Deterministic 1v1 Match Setup + Rollback Netcode Frame Execution
 * -------------------------------------------------------------------------- */
static void apply_ports_for_frame(Snes* snes, uint16_t p1_mask, uint16_t p2_mask) {
    for (int b = 0; b < 12; b++) {
        snes_setButtonState(snes, 1, b, (p1_mask & (1u << b)) != 0);
        snes_setButtonState(snes, 2, b, (p2_mask & (1u << b)) != 0);
    }
}

static void save_ring_snapshot(Fb96P2PSession* s, Snes* snes, uint32_t frame) {
    FrameSnap* slot = &s->snaps[frame % SNAP_RING_SIZE];
    if (!slot->data) slot->data = (uint8_t*)malloc((size_t)s->state_blob_size);
    snes_saveState(snes, slot->data);
    slot->frame = frame;
    slot->valid = true;
}

static bool load_ring_snapshot(Fb96P2PSession* s, Snes* snes, uint32_t frame) {
    FrameSnap* slot = &s->snaps[frame % SNAP_RING_SIZE];
    if (!slot->valid || slot->frame != frame || !slot->data) return false;
    snes_loadState(snes, slot->data, s->state_blob_size);
    return true;
}

void fb96_p2p_begin_match(Fb96P2PSession* s, Snes* snes) {
    if (!s || !snes) return;

    /* Deterministic fast-forward to TIMES DO BRASIL in [1 VS 2] mode with identical PRNG seed! */
    static const struct { int frame; int btn; } boot_steps[] = {
        {  700, 3 }, /* Start: skip intro */
        { 1350, 3 }, /* Start: enter Main Menu */
        { 1560, 8 }, /* A: ABRE JOGO */
        { 1740, 8 }, /* A: EXIBICAO */
        { 1860, 7 }, /* Right: select [1 VS 2] */
        { 1950, 8 }, /* A: confirm [1 VS 2] -> TIMES DO BRASIL */
    };
    snes_reset(snes, true);
    snes->palTiming = false;
    for (int f = 0; f < 2045; f++) {
        apply_ports_for_frame(snes, 0, 0);
        for (size_t k = 0; k < sizeof(boot_steps) / sizeof(boot_steps[0]); k++) {
            if (f >= boot_steps[k].frame && f < boot_steps[k].frame + 8) {
                snes_setButtonState(snes, 1, boot_steps[k].btn, true);
            }
        }
        snes_runFrame(snes);
    }

    /* Inject shared room PRNG seed into $0078 so coin toss & AI goalkeeper timing match 100% */
    snes->ram[0x0078] = (uint8_t)(s->st.match_seed & 0xFFu);
    snes->ram[0x0079] = (uint8_t)((s->st.match_seed >> 8) & 0xFFu);

    free_snaps(s);
    s->state_blob_size = snes_saveState(snes, NULL);
    memset(s->local_inputs, 0, sizeof(s->local_inputs));
    memset(s->has_local_input, 0, sizeof(s->has_local_input));
    memset(s->remote_inputs, 0, sizeof(s->remote_inputs));
    memset(s->has_remote_input, 0, sizeof(s->has_remote_input));
    memset(s->local_checksum_frame, 0xFF, sizeof(s->local_checksum_frame));

    int delay = s->st.input_delay;
    for (int f = 0; f < delay; f++) {
        s->local_inputs[f] = 0;
        s->has_local_input[f] = true;
        s->remote_inputs[f] = 0;
        s->has_remote_input[f] = true;
    }
    s->highest_local_frame = delay - 1;
    s->highest_remote_frame = delay - 1;
    s->peer_acked_local_frame = delay - 1;
    s->pace_counter = 0;

    s->st.match_frame = 0;
    s->st.rollback_count = 0;
    s->st.max_rollback_depth = 0;
    s->st.desync_detected = false;
    s->st.last_score_p1 = 0;
    s->st.last_score_p2 = 0;
    s->st.match_kickoff_reached = false;
    s->st.outcome = FB96_OUTCOME_NONE;
    s->st.outcome_title[0] = '\0';
    s->peer_left_room = false;
    s->st.state = FB96_P2P_IN_MATCH;
    s->last_rx_ms = now_ms();
    save_ring_snapshot(s, snes, 0);

    snprintf(s->st.status_msg, sizeof(s->st.status_msg),
             "Partida P2P 1v1 ativa (%s = 1P vs %s = 2P)!",
             s->st.is_host ? s->st.local_name : s->st.remote_name,
             s->st.is_host ? s->st.remote_name : s->st.local_name);
    LOG_INFO("[P2P] Partida 1v1 iniciada! Seed=0x%04X Delay=%d Role=%s",
             s->st.match_seed, delay, s->st.is_host ? "HOST(1P)" : "GUEST(2P)");
}

static void transmit_input_bundle(Fb96P2PSession* s, uint32_t now_tick) {
    if (s->highest_local_frame < 0) return;

    /* Start sending from the oldest frame our peer has NOT acknowledged yet!
     * This guarantees 100% gap-free delivery even if the peer paused, alt-tabbed,
     * dragged the window, or runs inside a slower VirtualBox VM! */
    int32_t first_unacked = s->peer_acked_local_frame + 1;
    if (first_unacked < 0) first_unacked = 0;

    /* If we have small unacked data, include extra trailing redundancy up to 16 frames back
     * so out-of-order UDP packets never wait for an extra RTT. */
    int32_t ideal_start = s->highest_local_frame - 15;
    if (ideal_start < 0) ideal_start = 0;
    int32_t start_f = (first_unacked < ideal_start) ? first_unacked : ideal_start;

    /* Guard against ring-buffer wrap if peer stalled > 2000 frames */
    if (s->highest_local_frame - start_f > (int32_t)(INPUT_HIST_MASK - 64u)) {
        start_f = s->highest_local_frame - (int32_t)(INPUT_HIST_MASK - 64u);
    }

    int32_t total_to_send = s->highest_local_frame - start_f + 1;
    if (total_to_send <= 0) {
        start_f = s->highest_local_frame;
        total_to_send = 1;
    }

    /* Send up to 2 chunks per tick if peer fell > 32 frames behind (catches up 64 frames/tick!) */
    int chunks_sent = 0;
    int32_t cursor = start_f;
    do {
        PktInputBundle pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.start_frame = (uint32_t)cursor;
        int cnt = s->highest_local_frame - cursor + 1;
        if (cnt > FB96_P2P_INPUT_REDUNDANCY) cnt = FB96_P2P_INPUT_REDUNDANCY;
        if (cnt < 1) cnt = 1;
        pkt.count = (uint8_t)cnt;
        pkt.ack_remote_frame = s->highest_remote_frame;
        for (int i = 0; i < cnt; i++) {
            uint32_t f = (uint32_t)(cursor + i);
            pkt.inputs[i] = s->local_inputs[f & INPUT_HIST_MASK];
        }

        pkt.checksum_frame = 0xFFFFFFFFu;
        if (s->st.match_frame >= 16u) {
            uint32_t cf = (s->st.match_frame - 1u) & ~15u;
            if ((int32_t)cf <= s->highest_remote_frame &&
                s->local_checksum_frame[cf & INPUT_HIST_MASK] == cf) {
                pkt.checksum_frame = cf;
                pkt.checksum_fnv64 = s->local_checksums[cf & INPUT_HIST_MASK];
            }
        }
        pkt.send_tick_ms = now_tick;
        pkt.echo_tick_ms = s->last_remote_tick_ms;

        /* Use Direct UDP exclusively once locked & healthy; otherwise also mirror over CGNAT Tunnel
         * every 2nd tick (30 pkts/s carrying full unacked window -> zero stall even on 100% UDP-blocked ISPs!) */
        bool need_tunnel = (s->sig != NULL) &&
                           (!s->udp_direct_locked || (now_tick - s->last_udp_rx_ms > 900u)) &&
                           ((s->pace_counter & 1u) == 0u || chunks_sent > 0);
        send_pkt_hybrid(s, &pkt, sizeof(pkt), PKT_INPUT_BUNDLE, need_tunnel);

        cursor += cnt;
        chunks_sent++;
    } while (cursor <= s->highest_local_frame && chunks_sent < 2);
}

static void advance_one_sim_frame(Fb96P2PSession* s, Snes* snes, uint16_t local_pad_mask) {
    uint32_t target_f = s->st.match_frame + (uint32_t)s->st.input_delay;
    if ((int32_t)target_f > s->highest_local_frame) {
        for (int32_t f = s->highest_local_frame + 1; f <= (int32_t)target_f; f++) {
            uint32_t idx = (uint32_t)f & INPUT_HIST_MASK;
            s->local_inputs[idx] = local_pad_mask;
            s->has_local_input[idx] = true;
            /* Clear future ring slot beyond horizon so wrap-around after 2048 frames is always clean! */
            uint32_t clear_idx = (uint32_t)(f + 512) & INPUT_HIST_MASK;
            s->has_remote_input[clear_idx] = false;
            s->has_local_input[clear_idx] = false;
        }
        s->highest_local_frame = (int32_t)target_f;
    }

    uint32_t cur_f = s->st.match_frame;
    uint32_t cidx = cur_f & INPUT_HIST_MASK;
    uint16_t loc_in = s->local_inputs[cidx];
    uint16_t rem_in;
    if (s->has_remote_input[cidx]) {
        rem_in = s->remote_inputs[cidx];
    } else {
        rem_in = (cur_f > 0) ? s->remote_inputs[(cur_f - 1u) & INPUT_HIST_MASK] : 0u;
        s->remote_inputs[cidx] = rem_in;
    }

    uint16_t p1_mask = s->st.is_host ? loc_in : rem_in;
    uint16_t p2_mask = s->st.is_host ? rem_in : loc_in;
    apply_ports_for_frame(snes, p1_mask, p2_mask);
    snes_runFrame(snes);

    s->st.last_p1_club  = (uint16_t)(snes->ram[0x0DA0] | ((uint16_t)snes->ram[0x0DA1] << 8));
    s->st.last_p2_club  = (uint16_t)(snes->ram[0x0EA0] | ((uint16_t)snes->ram[0x0EA1] << 8));

    /* Only read $0DA2/$0EA2 once the stadium geometry ($12A2 == 1856 field length) is initialized!
     * Before kickoff (during club/formation menus), $0DA2/$0EA2 are not yet zeroed by $8B:D87C,
     * and $0DA4/$0EA4 are team control flags (0x8003 / 133), NOT goals! */
    uint16_t pitch_len = (uint16_t)(snes->ram[0x12A2] | ((uint16_t)snes->ram[0x12A3] << 8));
    if (pitch_len >= 1000u && pitch_len <= 3000u) {
        s->st.match_kickoff_reached = true;
    }
    if (s->st.match_kickoff_reached) {
        uint16_t s1 = (uint16_t)(snes->ram[0x0DA2] | ((uint16_t)snes->ram[0x0DA3] << 8));
        uint16_t s2 = (uint16_t)(snes->ram[0x0EA2] | ((uint16_t)snes->ram[0x0EA3] << 8));
        if (s1 <= 99u && s2 <= 99u) {
            s->st.last_score_p1 = s1;
            s->st.last_score_p2 = s2;
        }
    } else {
        s->st.last_score_p1 = 0;
        s->st.last_score_p2 = 0;
    }

    if ((cur_f & 15u) == 0u && (int32_t)cur_f <= s->highest_remote_frame) {
        s->local_checksums[cidx] = compute_gameplay_wram_fnv64(snes);
        s->local_checksum_frame[cidx] = cur_f;
    }

    s->st.match_frame = cur_f + 1u;
    save_ring_snapshot(s, snes, s->st.match_frame);
}

static bool handle_match_packet(Fb96P2PSession* s, const uint8_t* rx, int n,
                                const struct sockaddr_in* udp_from, uint32_t t,
                                int32_t* io_earliest_mispred, int32_t* io_max_peer_sent) {
    if (n < (int)sizeof(PktHeader)) return true;
    const PktHeader* h = (const PktHeader*)rx;
    if (h->magic != FB96_MAGIC || h->type == PKT_DISCOVER_BEACON || h->room_key != s->st.room_key) return true;
    s->last_rx_ms = t;

    if (udp_from) {
        bool promoted = !s->udp_direct_locked;
        s->peer_addr = *udp_from;
        s->has_peer_addr = true;
        s->udp_direct_locked = true;
        s->st.udp_direct = true;
        s->last_udp_rx_ms = t;
        if (promoted) {
            format_ipv4_port(udp_from->sin_addr.s_addr, ntohs(udp_from->sin_port),
                             s->st.peer_endpoint, sizeof(s->st.peer_endpoint));
            LOG_INFO("[P2P] Promovido em tempo real para UDP Direto (%s)!", s->st.peer_endpoint);
        }
    }

    if (h->type == PKT_ENDPOINT_SYNC && n >= (int)sizeof(PktEndpointSync)) {
        const PktEndpointSync* es = (const PktEndpointSync*)rx;
        register_peer_endpoints(s, es->lan_ip_be, es->lan_port, es->wan_ip_be, es->wan_port);
        return true;
    } else if (h->type == PKT_START_MATCH && !s->st.is_host) {
        PktHeader ack = {0};
        send_pkt_hybrid(s, &ack, sizeof(ack), PKT_START_ACK, true);
    } else if (h->type == PKT_MATCH_FORFEIT) {
        if (n >= (int)sizeof(PktMatchForfeit)) {
            const PktMatchForfeit* mf = (const PktMatchForfeit*)rx;
            if (mf->match_seed != 0 && mf->match_seed != s->st.match_seed) return true;
        }
        award_victory_wo(s, false, NULL);
        return false;
    } else if (h->type == PKT_DISCONNECT) {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s desconectou do jogo! Vitoria por W.O. concedida a %s.",
                 s->st.remote_name[0] ? s->st.remote_name : "Adversario", s->st.local_name);
        award_victory_wo(s, true, msg);
        return false;
    } else if (h->type == PKT_INPUT_BUNDLE && n >= (int)sizeof(PktInputBundle)) {
        const PktInputBundle* b = (const PktInputBundle*)rx;
        s->last_remote_tick_ms = b->send_tick_ms;
        if (b->echo_tick_ms != 0 && t >= b->echo_tick_ms) {
            int rtt = (int)(t - b->echo_tick_ms);
            s->st.ping_ms = (s->st.ping_ms == 0) ? rtt : ((s->st.ping_ms * 3 + rtt) / 4);
        }
        if (b->ack_remote_frame > s->peer_acked_local_frame) {
            s->peer_acked_local_frame = b->ack_remote_frame;
        }

        uint8_t cnt = b->count;
        if (cnt > FB96_P2P_INPUT_REDUNDANCY) cnt = FB96_P2P_INPUT_REDUNDANCY;
        for (int i = 0; i < (int)cnt; i++) {
            int32_t rf = (int32_t)b->start_frame + i;
            if (rf < 0) continue;
            if (rf <= s->highest_remote_frame) continue;
            if (rf - s->highest_remote_frame > 240) continue;
            if (rf > *io_max_peer_sent) *io_max_peer_sent = rf;

            uint32_t idx = (uint32_t)rf & INPUT_HIST_MASK;
            uint16_t val = b->inputs[i];
            if (!s->has_remote_input[idx]) {
                if ((uint32_t)rf < s->st.match_frame && s->remote_inputs[idx] != val) {
                    if (*io_earliest_mispred < 0 || rf < *io_earliest_mispred) {
                        *io_earliest_mispred = rf;
                    }
                }
                s->remote_inputs[idx] = val;
                s->has_remote_input[idx] = true;
            }
        }
        while (s->has_remote_input[(uint32_t)(s->highest_remote_frame + 1) & INPUT_HIST_MASK]) {
            s->highest_remote_frame++;
        }

        if (b->checksum_frame != 0xFFFFFFFFu && b->checksum_frame < s->st.match_frame &&
            (int32_t)b->checksum_frame <= s->highest_remote_frame && *io_earliest_mispred < 0) {
            uint32_t cidx = b->checksum_frame & INPUT_HIST_MASK;
            if (s->local_checksum_frame[cidx] == b->checksum_frame &&
                s->local_checksums[cidx] != b->checksum_fnv64) {
                s->st.desync_detected = true;
                LOG_WARN("[P2P] Divergencia detectada no frame %u (local=%016llX != par=%016llX)",
                         b->checksum_frame,
                         (unsigned long long)s->local_checksums[cidx],
                         (unsigned long long)b->checksum_fnv64);
            }
        }
    }
    return true;
}

bool fb96_p2p_step_match_frame(Fb96P2PSession* s, Snes* snes, uint16_t local_pad_mask) {
    if (!s || !snes || s->sock == INVALID_SOCKET) return false;
    if (s->st.state != FB96_P2P_IN_MATCH && s->st.state != FB96_P2P_RECONNECTING) return false;

    uint32_t t = now_ms();
    int32_t earliest_misprediction = -1;
    int32_t max_peer_sent_frame = s->highest_remote_frame;

    for (int ahead = 1; ahead <= 96; ahead++) {
        uint32_t clr = (uint32_t)(s->highest_remote_frame + 256 + ahead) & INPUT_HIST_MASK;
        s->has_remote_input[clr] = false;
    }

    /* 1a. Drain Direct UDP packets */
    uint8_t rx[512];
    struct sockaddr_in from;
    int flen = sizeof(from);
    int n = 0;
    while ((n = recvfrom(s->sock, (char*)rx, sizeof(rx), 0, (struct sockaddr*)&from, &flen)) >= (int)sizeof(PktHeader)) {
        if (!handle_match_packet(s, rx, n, &from, t, &earliest_misprediction, &max_peer_sent_frame)) return false;
        flen = sizeof(from);
    }

    /* 1b. Drain CGNAT Tunnel packets */
    while (s->sig && (n = fb96_sig_recv(s->sig, rx, sizeof(rx))) >= (int)sizeof(PktHeader)) {
        if (!handle_match_packet(s, rx, n, NULL, t, &earliest_misprediction, &max_peer_sent_frame)) return false;
    }

    /* Keep attempting background UDP Hole-Punching every 1s if still on CGNAT Tunnel */
    if (s->sig && !s->udp_direct_locked && (t - s->last_sig_sync_ms >= 1000u)) {
        s->last_sig_sync_ms = t;
        PktEndpointSync es;
        memset(&es, 0, sizeof(es));
        es.lan_ip_be = s->my_lan_ip_be;
        es.lan_port  = s->my_lan_port;
        es.wan_ip_be = s->my_wan_ip_be;
        es.wan_port  = s->my_wan_port;
        stamp_pkt_header(s, &es, sizeof(es), PKT_ENDPOINT_SYNC);
        fb96_sig_send(s->sig, &es, sizeof(es));
    }

    /* 2. Fast Match Disconnection Watchdog (5.0 seconds -> immediate W.O. Victory if opponent's internet/PC died!) */
    uint32_t silence_ms = t - s->last_rx_ms;
    if (silence_ms > 5000u) {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s perdeu a conexao! Vitoria por W.O. concedida a %s.",
                 s->st.remote_name[0] ? s->st.remote_name : "Adversario", s->st.local_name);
        award_victory_wo(s, true, msg);
        return false;
    }

    /* 3. Execute Instantaneous Rollback + Resimulation if prediction differed! */
    if (earliest_misprediction >= 0 && (uint32_t)earliest_misprediction < s->st.match_frame) {
        uint32_t rb_from = (uint32_t)earliest_misprediction;
        uint32_t depth = s->st.match_frame - rb_from;
        if (depth <= FB96_P2P_ROLLBACK_WINDOW && load_ring_snapshot(s, snes, rb_from)) {
            s->st.rollback_count++;
            if (depth > s->st.max_rollback_depth) s->st.max_rollback_depth = depth;

            for (uint32_t f = rb_from; f < s->st.match_frame; f++) {
                uint32_t idx = f & INPUT_HIST_MASK;
                uint16_t loc = s->local_inputs[idx];
                uint16_t rem;
                if (s->has_remote_input[idx]) {
                    rem = s->remote_inputs[idx];
                } else {
                    rem = (f > 0) ? s->remote_inputs[(f - 1u) & INPUT_HIST_MASK] : 0u;
                    s->remote_inputs[idx] = rem;
                }
                uint16_t p1 = s->st.is_host ? loc : rem;
                uint16_t p2 = s->st.is_host ? rem : loc;
                apply_ports_for_frame(snes, p1, p2);
                snes_runFrame(snes);
                if ((f & 15u) == 0u && (int32_t)f <= s->highest_remote_frame) {
                    s->local_checksums[idx] = compute_gameplay_wram_fnv64(snes);
                    s->local_checksum_frame[idx] = f;
                }
                save_ring_snapshot(s, snes, f + 1u);
            }
        }
    }

    /* 4. Rollback Window Stall Guard + GGPO Frame-Advantage Pacing + VM Catch-Up:
     *    - `lead` > 0 means WE are ahead of our peer (e.g. Host at 60 FPS, VirtualBox VM at 40 FPS):
     *      gently skip 1 sim frame every 4 ticks when lead >= 4, and hard-hold before Rollback Window (20 frames).
     *    - `lag` > 0 means WE are behind our peer (e.g. VirtualBox VM catching up):
     *      step up to 3 sim frames in a single render tick so the slower VM stays locked at 60 Hz! */
    int32_t lead = (int32_t)s->st.match_frame - (s->highest_remote_frame + 1);
    if (lead >= FB96_P2P_ROLLBACK_WINDOW - 4 || silence_ms > 900u) {
        if (silence_ms > 900u) {
            s->st.state = FB96_P2P_RECONNECTING;
            snprintf(s->st.status_msg, sizeof(s->st.status_msg),
                     "Adversario sem resposta (%u.%us / 5.0s para W.O.)...",
                     silence_ms / 1000u, (silence_ms % 1000u) / 100u);
        }
        transmit_input_bundle(s, t);
        return true;
    }
    if (s->st.state == FB96_P2P_RECONNECTING) {
        s->st.state = FB96_P2P_IN_MATCH;
    }

    /* GGPO soft frame-advantage pacing: if we are >= 4 frames ahead of peer, yield 1 frame every 3 ticks */
    s->pace_counter++;
    if (lead >= 4 && (s->pace_counter % 3u) == 0u) {
        transmit_input_bundle(s, t);
        return true;
    }

    /* Determine how many simulation frames to run this tick (1 normally, up to 3 if catching up!) */
    int steps_to_run = 1;
    int32_t lag_behind_confirmed = (s->highest_remote_frame - (int32_t)s->st.match_frame);
    if (lag_behind_confirmed >= 6) steps_to_run = 3;
    else if (lag_behind_confirmed >= 2) steps_to_run = 2;

    for (int step = 0; step < steps_to_run; step++) {
        advance_one_sim_frame(s, snes, local_pad_mask);
    }
    transmit_input_bundle(s, t);
    return true;
}

void fb96_p2p_get_status(const Fb96P2PSession* s, Fb96P2PStatus* out_status) {
    if (!out_status) return;
    if (!s) { memset(out_status, 0, sizeof(*out_status)); return; }
    *out_status = s->st;
}
