#ifndef FB96_NETPLAY_P2P_H
#define FB96_NETPLAY_P2P_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "snes.h"

/*
 * fb96_netplay_p2p.h — 100% Serverless Peer-to-Peer 1v1 Multiplayer & Rollback Netcode
 *
 * Architecture:
 *  - ZERO backend servers, ZERO AWS, ZERO accounts/hosting fees.
 *  - Each player runs only their own local copy of fb96_port.exe + their own local ROM.
 *  - Connection methods (100% Peer-to-Peer):
 *      1. Shareable Room Token ("FB96-1-<Base32Payload>") encoding LAN IP:Port,
 *         optional STUN-discovered Public IP:Port (via free public RFC 5389 STUN),
 *         32-bit Room Key, and 32-bit ROM SHA-256 prefix.
 *         Supports simultaneous bidirectional UDP Hole Punching (Host <-> Guest tokens).
 *      2. Zero-Config Local/VPN Lobby Discovery via UDP Broadcast/Multicast (port 27961)
 *         so rooms on LAN, Radmin VPN, ZeroTier, Tailscale, or Hamachi appear automatically!
 *  - Synchronized Lobby:
 *      - Verifies identical ROM SHA-256 on both peers before allowing match start.
 *      - Live RTT/Ping measurement in milliseconds + Ready ("PRONTO") state per peer.
 *  - Deterministic 1v1 Rollback Netcode (GGPO-style):
 *      - Exchanges 16-bit joypad masks per frame (with 16-frame redundant input window
 *        so single UDP packet drops cause zero stalls).
 *      - 16-slot ring buffer of full SNES hardware states (`snes_saveState`):
 *        predicts remote input locally and rolls back + resimulates instantaneously
 *        within the same frame whenever actual remote input differs from prediction.
 *      - Periodic 64-bit FNV-1a WRAM gameplay checksum comparison to guarantee 0 desyncs,
 *        plus automatic pause/reconnection window if packets drop temporarily.
 */

#define FB96_P2P_DISCOVERY_PORT 27961
#define FB96_P2P_ROLLBACK_WINDOW 24
#define FB96_P2P_INPUT_REDUNDANCY 32
#define FB96_P2P_MAX_DISCOVERED 8

typedef enum Fb96P2PState {
    FB96_P2P_IDLE = 0,
    FB96_P2P_HOSTING_LOBBY = 1,
    FB96_P2P_JOINING_LOBBY = 2,
    FB96_P2P_LOBBY_CONNECTED = 3,
    FB96_P2P_IN_MATCH = 4,
    FB96_P2P_RECONNECTING = 5,
    FB96_P2P_FINISHED = 6,
    FB96_P2P_ERROR = 7
} Fb96P2PState;

typedef enum Fb96MatchOutcome {
    FB96_OUTCOME_NONE = 0,
    FB96_OUTCOME_VICTORY_WO = 1,     /* Opponent quit/disconnected -> local player wins by W.O.! */
    FB96_OUTCOME_DEFEAT_FORFEIT = 2  /* Local player abandoned match -> local player loses by W.O. */
} Fb96MatchOutcome;

typedef struct Fb96DiscoveredRoom {
    char     host_name[32];
    char     room_title[40];
    char     token[160];
    char     addr_str[64];
    uint32_t room_key;
    uint32_t last_seen_ms;
} Fb96DiscoveredRoom;

typedef struct Fb96P2PStatus {
    Fb96P2PState state;
    bool         is_host;          /* Host = Player 1 (Port 1), Guest = Player 2 (Port 2) */
    uint16_t     bound_port;
    uint32_t     room_key;
    uint32_t     match_seed;
    char         local_name[32];
    char         remote_name[32];
    char         short_code[20];   /* Easy 8-hex room code (e.g. "FB96-3E23517B") */
    char         local_token[160]; /* Full Token to copy & send to friend */
    char         room_token[160];  /* Host's Room Invite Token (for both Host & Guest!) */
    char         lan_endpoint[64];
    char         wan_endpoint[64];
    char         peer_endpoint[64];
    bool         stun_resolved;
    bool         sig_connected;    /* Auto-signaling / CGNAT fallback channel ready */
    bool         udp_direct;       /* True = direct P2P UDP hole-punched; False = CGNAT Tunnel active */
    bool         peer_connected;
    bool         rom_verified;
    bool         local_ready;
    bool         remote_ready;
    int          ping_ms;
    int          input_delay;
    uint32_t     match_frame;
    uint32_t     rollback_count;
    uint32_t     max_rollback_depth;
    bool         desync_detected;
    uint16_t     last_p1_club;
    uint16_t     last_p2_club;
    uint16_t     last_score_p1;
    uint16_t     last_score_p2;
    bool         match_kickoff_reached; /* True only once gameplay on the pitch actually started */
    Fb96MatchOutcome outcome;
    bool         room_alive;       /* Socket & signaling still open -> can return straight to Lobby! */
    char         winner_name[32];
    char         quitter_name[32];
    char         outcome_title[96];
    char         status_msg[160];
} Fb96P2PStatus;

typedef struct Fb96P2PSession Fb96P2PSession;

Fb96P2PSession* fb96_p2p_create(void);
void            fb96_p2p_destroy(Fb96P2PSession* s);

/* Start/stop passive UDP broadcast discovery for the Available Rooms lobby screen */
bool fb96_p2p_start_discovery(Fb96P2PSession* s, uint16_t discovery_port);
void fb96_p2p_poll_discovery(Fb96P2PSession* s);
int  fb96_p2p_get_discovered_rooms(Fb96P2PSession* s, Fb96DiscoveredRoom* out_rooms, int max_rooms);

/* Host a serverless P2P room (bind_port = 0 picks an available port or uses preferred port) */
bool fb96_p2p_host_room(Fb96P2PSession* s, const char* nickname, uint16_t preferred_port,
                        int input_delay, const char* rom_sha256_hex, bool use_stun);

/* Optional for CGNAT/symmetric NAT: Host can paste Guest's token to punch outward simultaneously */
bool fb96_p2p_host_connect_guest_token(Fb96P2PSession* s, const char* guest_token);

/* Join a Host's room using a pasted Token ("FB96-1-...") or direct "IP:Port" */
bool fb96_p2p_join_room(Fb96P2PSession* s, const char* nickname, const char* host_token,
                        uint16_t preferred_local_port, int input_delay,
                        const char* rom_sha256_hex, bool use_stun);

/* Lobby & Match Exit controls */
void fb96_p2p_set_ready(Fb96P2PSession* s, bool ready);
/* Forfeit active match (notifies opponent so they get W.O. Victory, keeps Room alive for Lobby return!) */
void fb96_p2p_forfeit_match(Fb96P2PSession* s);
/* Transition from Post-Match W.O./Result screen directly back into the active 1v1 Lobby */
bool fb96_p2p_return_to_lobby(Fb96P2PSession* s);
/* Completely close room & sockets */
void fb96_p2p_leave(Fb96P2PSession* s, const char* reason);

/* Poll network packets during Lobby / Menus; returns true at the exact moment Match Starts! */
bool fb96_p2p_lobby_tick(Fb96P2PSession* s);

/* Initialize deterministic match state on both peers once fb96_p2p_lobby_tick triggers start */
void fb96_p2p_begin_match(Fb96P2PSession* s, Snes* snes);

/* Advance 1 deterministic 60Hz frame with Rollback Netcode!
 * Reads local controller mask, exchanges UDP input frames, performs rollback+resimulation
 * if remote prediction differed, and steps `snes_runFrame(snes)`.
 * Returns false if match ended or peer disconnected. */
bool fb96_p2p_step_match_frame(Fb96P2PSession* s, Snes* snes, uint16_t local_pad_mask);

/* Query current immutable status snapshot for UI / HUD / Tests */
void fb96_p2p_get_status(const Fb96P2PSession* s, Fb96P2PStatus* out_status);

/* Token codec helpers (exposed for unit tests & clipboard utilities) */
bool fb96_p2p_encode_token(uint32_t lan_ip_be, uint16_t lan_port,
                           uint32_t wan_ip_be, uint16_t wan_port,
                           uint32_t room_key, uint32_t rom_crc4,
                           char* out_token, size_t cap);

bool fb96_p2p_decode_token(const char* token,
                           uint32_t* out_lan_ip_be, uint16_t* out_lan_port,
                           uint32_t* out_wan_ip_be, uint16_t* out_wan_port,
                           uint32_t* out_room_key, uint32_t* out_rom_crc4);

/* Windows Clipboard helpers so users can copy/paste tokens with 1 click */
bool fb96_clipboard_copy_text(const char* text);
bool fb96_clipboard_paste_text(char* out_buf, size_t cap);

#endif
