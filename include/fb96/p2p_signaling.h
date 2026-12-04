#ifndef FB96_P2P_SIGNALING_H
#define FB96_P2P_SIGNALING_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * p2p_signaling.h — Zero-Hosting Automatic P2P Rendezvous & CGNAT Fallback Channel
 *
 * Uses standard public MQTT v3.1.1 brokers over TCP_NODELAY (zero accounts, zero AWS,
 * zero user-hosted servers) on ephemeral per-room topics ("fb96/v1/<room_key>/...")
 * to:
 *  1. Automatically exchange Host <-> Guest STUN reflexive endpoints so BOTH sides
 *     perform simultaneous bidirectional UDP Hole Punching with a SINGLE shared token!
 *  2. Provide seamless fallback packet transport whenever one or both ISPs enforce
 *     strict Symmetric CGNAT that blocks all inbound UDP.
 */

typedef struct Fb96SigChannel Fb96SigChannel;

Fb96SigChannel* fb96_sig_start(uint32_t room_key, bool is_host);
void            fb96_sig_stop(Fb96SigChannel* ch);

bool            fb96_sig_is_connected(const Fb96SigChannel* ch);
const char*     fb96_sig_broker_name(const Fb96SigChannel* ch);

/* Non-blocking enqueue of a binary packet (up to 480 bytes) to peer */
bool            fb96_sig_send(Fb96SigChannel* ch, const void* data, size_t len);

/* Non-blocking dequeue of next binary packet from peer (returns byte length, 0 if empty) */
int             fb96_sig_recv(Fb96SigChannel* ch, void* out_buf, size_t cap);

#endif
