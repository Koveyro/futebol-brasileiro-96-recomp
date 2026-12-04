#ifndef FB96_APP_SETTINGS_H
#define FB96_APP_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

#define FB96_BTN_COUNT 12
#define FB96_MAX_RECENT_PEERS 6

typedef struct Fb96SavedPeer {
    char name[32];
    char last_token[160];
} Fb96SavedPeer;

typedef enum Fb96AspectMode {
    FB96_ASPECT_4_3 = 0,          /* TV CRT 4:3 Classica */
    FB96_ASPECT_PIXEL_8_7 = 1,    /* 8:7 Nativo SNES (256x224) */
    FB96_ASPECT_STRETCH_16_9 = 2  /* Esticado (Preencher Janela) */
} Fb96AspectMode;

typedef struct Fb96Settings {
    char rom_path[512];
    char update_manifest_url[512];
    char player_nickname[32];     /* Apelido P2P exibido na sala e no placar */
    int  p2p_default_port;        /* Porta UDP padrao (ex.: 27960) */
    int  p2p_input_delay;         /* Input delay base (0..3 frames, padrao 1) */
    int  resolution_index;   /* 0=960x720, 1=1280x720, 2=1600x900, 3=1920x1080 */
    bool fullscreen;
    int  aspect_mode;        /* Fb96AspectMode */
    int  scale_filter;       /* 0=Pixel Nitido (Nearest), 1=Suave (Linear) */
    bool crt_scanlines;      /* Efeito Scanlines TV Anos 90 */
    bool vsync;
    int  master_volume;      /* 0..100 */
    bool muted;
    bool swap_gamepads;      /* Swap physical Gamepad 1 <-> Gamepad 2 */
    bool auto_check_updates;
    int  p1_keys[FB96_BTN_COUNT]; /* SDL_Scancode per SNES button 0..11 */
    int  p2_keys[FB96_BTN_COUNT];
    int  recent_peer_count;
    Fb96SavedPeer recent_peers[FB96_MAX_RECENT_PEERS];
} Fb96Settings;

void fb96_settings_defaults(Fb96Settings* s);
void fb96_settings_reset_controls(Fb96Settings* s);
bool fb96_settings_load(Fb96Settings* s);
bool fb96_settings_save(const Fb96Settings* s);
void fb96_settings_add_recent_peer(Fb96Settings* s, const char* name, const char* token);
void fb96_settings_file_path(char* out, size_t cap);
void fb96_resolution_dims(int index, int* out_w, int* out_h);
const char* fb96_snes_button_label(int btn_idx);

/* Native Windows Open File Dialog for selecting Futebol Brasileiro 96.smc/.sfc */
bool fb96_pick_rom_dialog(void* hwnd_opt, char* out_path, size_t cap);

#endif
