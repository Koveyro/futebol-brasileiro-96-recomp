#ifndef FB96_APP_UI_H
#define FB96_APP_UI_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include "fb96/app_settings.h"
#include "fb96/netplay_p2p.h"

typedef enum Fb96UiScreen {
    FB96_UI_NONE = 0,          /* In active fullscreen/windowed gameplay */
    FB96_UI_HOME = 1,          /* Main Launcher / Pause Overlay */
    FB96_UI_CONTROLS = 2,      /* 1P / 2P Interactive Remapping */
    FB96_UI_VIDEO = 3,         /* Resolution, Fullscreen, Aspect, Filter, Scanlines */
    FB96_UI_AUDIO = 4,         /* Master Volume & Mute */
    FB96_UI_UPDATER = 5,       /* App Updater, ROM Selector & Diagnostic Logs */
    FB96_UI_P2P_HOME = 6,      /* Serverless P2P Hub (Nickname, Host, Join, LAN/VPN Rooms, Contacts) */
    FB96_UI_P2P_HOST = 7,      /* Create Room & Copy Token / Lobby */
    FB96_UI_P2P_JOIN = 8,      /* Paste Token / Direct IP:Port to Join */
    FB96_UI_P2P_ROOMS = 9,     /* Auto-Discovered LAN/VPN Rooms & Recent Peers */
    FB96_UI_P2P_LOBBY = 10,    /* Connected 1v1 Lobby (ROM Verified, Ping ms, READY) */
    FB96_UI_P2P_RESULT = 11    /* Post-Match / Disconnection Summary Screen */
} Fb96UiScreen;

typedef enum Fb96UiAction {
    FB96_ACT_NONE = 0,
    FB96_ACT_START_OR_RESUME_GAME = 1,
    FB96_ACT_END_MATCH = 2,
    FB96_ACT_RESTART_GAME = 3,
    FB96_ACT_PICK_ROM = 4,
    FB96_ACT_APPLY_VIDEO = 5,
    FB96_ACT_APPLY_AUDIO = 6,
    FB96_ACT_P2P_HOST_CREATE = 7,
    FB96_ACT_P2P_HOST_PUNCH_GUEST = 8,
    FB96_ACT_P2P_JOIN_CONNECT = 9,
    FB96_ACT_P2P_TOGGLE_READY = 10,
    FB96_ACT_P2P_RETURN_LOBBY = 11,
    FB96_ACT_P2P_LEAVE = 12,
    FB96_ACT_QUIT_APP = 13
} Fb96UiAction;

typedef struct Fb96UiContext Fb96UiContext;

Fb96UiContext* fb96_ui_create(SDL_Renderer* renderer);
void           fb96_ui_destroy(Fb96UiContext* ui);

void           fb96_ui_set_screen(Fb96UiContext* ui, Fb96UiScreen screen);
Fb96UiScreen   fb96_ui_get_screen(const Fb96UiContext* ui);
void           fb96_ui_set_status_banner(Fb96UiContext* ui, const char* msg, bool is_error);

/* Access token input buffer typed or pasted by user on Join / Bilateral NAT screen */
const char*    fb96_ui_get_token_input(const Fb96UiContext* ui);
void           fb96_ui_set_token_input(Fb96UiContext* ui, const char* token);

Fb96UiAction   fb96_ui_handle_event(Fb96UiContext* ui, const SDL_Event* ev, Fb96Settings* settings,
                                    bool game_loaded, Fb96P2PSession* p2p);

void           fb96_ui_render(Fb96UiContext* ui, SDL_Renderer* renderer, int win_w, int win_h,
                              const Fb96Settings* settings, bool game_loaded, bool pad1_ok, bool pad2_ok,
                              uint16_t p1_live_mask, uint16_t p2_live_mask,
                              Fb96P2PSession* p2p);

/* Live compact P2P Ping / Rollback HUD overlay drawn in top corner during an active 1v1 online match */
void           fb96_ui_render_netplay_hud(Fb96UiContext* ui, SDL_Renderer* renderer, int win_w,
                                          const Fb96P2PStatus* p2p_st);

/* Renders subtle 90s CRT scanlines over the active game destination rectangle when enabled */
void           fb96_ui_render_scanlines(SDL_Renderer* renderer, const SDL_FRect* game_rect);

#endif
