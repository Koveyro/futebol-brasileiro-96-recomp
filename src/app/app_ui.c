#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wingdi.h>

#include "fb96/app_ui.h"
#include "fb96/app_updater.h"
#include "fb96/app_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#define TEXT_CACHE_CAP 320

typedef struct TextCacheEntry {
    bool         used;
    uint64_t     hash;
    SDL_Texture* tex;
    int          w, h;
    uint32_t     last_frame;
} TextCacheEntry;

struct Fb96UiContext {
    SDL_Renderer*  renderer;
    Fb96UiScreen   screen;
    int            selected_idx;
    int            ctrl_player_tab; /* 0 = Jogador 1, 1 = Jogador 2 */
    int            capturing_btn;   /* -1 if not capturing, else 0..11 */
    int            editing_field;   /* 0 = none, 1 = nickname, 2 = token input */
    char           token_input[160];
    uint32_t       frame_tick;
    float          mouse_x, mouse_y;
    bool           mouse_down;
    char           banner_msg[256];
    bool           banner_err;
    uint32_t       banner_until_tick;
    HDC            mem_dc;
    HFONT          fonts[4];        /* 0=Small(16), 1=Body(20), 2=Sub(27), 3=Hero(44) */
    TextCacheEntry cache[TEXT_CACHE_CAP];
};

/* ---------------- Palette inspired by 90s Brazilian Football + Modern Dark UI ---------------- */
static const SDL_Color COL_GOLD       = { 255, 212,   0, 255 };
static const SDL_Color COL_GOLD_SOFT  = { 255, 232, 110, 255 };
static const SDL_Color COL_GREEN_BR   = {   0, 168,  68, 255 };
static const SDL_Color COL_GREEN_LITE = {  72, 238, 134, 255 };
static const SDL_Color COL_BLUE_BR    = {  12,  58, 148, 255 };
static const SDL_Color COL_CARD_BG    = {  12,  24,  44, 232 };
static const SDL_Color COL_CARD_HOVER = {  22,  46,  84, 245 };
static const SDL_Color COL_WHITE      = { 246, 250, 255, 255 };
static const SDL_Color COL_MUTED      = { 168, 188, 214, 255 };
static const SDL_Color COL_ERR_RED    = { 255,  88,  88, 255 };

static uint64_t hash_text_key(int font_slot, const char* utf8, SDL_Color col) {
    uint64_t h = 14695981039346656037ull;
    h = (h ^ (uint64_t)font_slot) * 1099511628211ull;
    h = (h ^ col.r) * 1099511628211ull;
    h = (h ^ col.g) * 1099511628211ull;
    h = (h ^ col.b) * 1099511628211ull;
    for (const unsigned char* p = (const unsigned char*)utf8; *p; p++) {
        h = (h ^ *p) * 1099511628211ull;
    }
    return h;
}

static HFONT create_ui_font(int px_height, int weight, const wchar_t* face_primary) {
    HFONT f = CreateFontW(-px_height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                          ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face_primary);
    if (!f) {
        f = CreateFontW(-px_height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    }
    return f;
}

Fb96UiContext* fb96_ui_create(SDL_Renderer* renderer) {
    Fb96UiContext* ui = (Fb96UiContext*)calloc(1, sizeof(Fb96UiContext));
    if (!ui) return NULL;
    ui->renderer = renderer;
    ui->screen = FB96_UI_HOME;
    ui->selected_idx = 0;
    ui->capturing_btn = -1;
    ui->editing_field = 0;
    ui->mem_dc = CreateCompatibleDC(NULL);
    ui->fonts[0] = create_ui_font(16, FW_SEMIBOLD,  L"Segoe UI");
    ui->fonts[1] = create_ui_font(20, FW_BOLD,      L"Segoe UI");
    ui->fonts[2] = create_ui_font(27, FW_EXTRABOLD, L"Bahnschrift");
    ui->fonts[3] = create_ui_font(44, FW_HEAVY,     L"Impact");
    return ui;
}

void fb96_ui_destroy(Fb96UiContext* ui) {
    if (!ui) return;
    for (int i = 0; i < TEXT_CACHE_CAP; i++) {
        if (ui->cache[i].used && ui->cache[i].tex) SDL_DestroyTexture(ui->cache[i].tex);
    }
    for (int i = 0; i < 4; i++) {
        if (ui->fonts[i]) DeleteObject(ui->fonts[i]);
    }
    if (ui->mem_dc) DeleteDC(ui->mem_dc);
    free(ui);
}

void fb96_ui_set_screen(Fb96UiContext* ui, Fb96UiScreen screen) {
    if (!ui) return;
    ui->screen = screen;
    ui->selected_idx = 0;
    ui->capturing_btn = -1;
    ui->editing_field = 0;
}

Fb96UiScreen fb96_ui_get_screen(const Fb96UiContext* ui) {
    return ui ? ui->screen : FB96_UI_NONE;
}

void fb96_ui_set_status_banner(Fb96UiContext* ui, const char* msg, bool is_error) {
    if (!ui || !msg) return;
    snprintf(ui->banner_msg, sizeof(ui->banner_msg), "%s", msg);
    ui->banner_err = is_error;
    ui->banner_until_tick = ui->frame_tick + 240u;
}

const char* fb96_ui_get_token_input(const Fb96UiContext* ui) {
    return ui ? ui->token_input : "";
}

void fb96_ui_set_token_input(Fb96UiContext* ui, const char* token) {
    if (!ui) return;
    snprintf(ui->token_input, sizeof(ui->token_input), "%s", token ? token : "");
}

static TextCacheEntry* get_text_texture(Fb96UiContext* ui, int font_slot, const char* utf8, SDL_Color col) {
    if (!utf8 || !utf8[0]) return NULL;
    if (font_slot < 0 || font_slot > 3) font_slot = 1;
    uint64_t h = hash_text_key(font_slot, utf8, col);

    int victim = 0;
    uint32_t oldest = 0xFFFFFFFFu;
    for (int i = 0; i < TEXT_CACHE_CAP; i++) {
        if (ui->cache[i].used && ui->cache[i].hash == h) {
            ui->cache[i].last_frame = ui->frame_tick;
            return &ui->cache[i];
        }
        if (!ui->cache[i].used) {
            victim = i;
            oldest = 0;
            break;
        }
        if (ui->cache[i].last_frame < oldest) {
            oldest = ui->cache[i].last_frame;
            victim = i;
        }
    }

    wchar_t wtext[512] = {0};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wtext, 511);
    if (wlen <= 1) return NULL;
    wlen--;

    SelectObject(ui->mem_dc, ui->fonts[font_slot]);
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(ui->mem_dc, wtext, wlen, &sz);
    int bw = (int)sz.cx + 8;
    int bh = (int)sz.cy + 4;
    if (bw <= 0 || bh <= 0) return NULL;
    if (bw > 1600) bw = 1600;

    BITMAPINFO bmi;
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = bw;
    bmi.bmiHeader.biHeight = -bh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* dib_bits = NULL;
    HBITMAP hbm = CreateDIBSection(ui->mem_dc, &bmi, DIB_RGB_COLORS, &dib_bits, NULL, 0);
    if (!hbm || !dib_bits) return NULL;

    HGDIOBJ old_bm = SelectObject(ui->mem_dc, hbm);
    memset(dib_bits, 0, (size_t)bw * (size_t)bh * 4u);
    SetBkMode(ui->mem_dc, TRANSPARENT);
    SetTextColor(ui->mem_dc, RGB(255, 255, 255));
    RECT rc = { 2, 1, bw - 2, bh - 1 };
    DrawTextW(ui->mem_dc, wtext, wlen, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

    uint8_t* rgba = (uint8_t*)calloc((size_t)bw * (size_t)bh, 4u);
    const uint8_t* src = (const uint8_t*)dib_bits;
    bool add_shadow = ((int)col.r + (int)col.g + (int)col.b) > 180;
    if (add_shadow) {
        for (int y = 0; y < bh; y++) {
            for (int x = 0; x < bw; x++) {
                const uint8_t* sp = &src[(y * bw + x) * 4];
                uint8_t lum = sp[0];
                if (sp[1] > lum) lum = sp[1];
                if (sp[2] > lum) lum = sp[2];
                if (lum > 0 && x + 2 < bw && y + 2 < bh) {
                    uint8_t* sh = &rgba[((y + 2) * bw + (x + 2)) * 4];
                    uint16_t sa = (uint16_t)sh[3] + (uint16_t)((lum * 165u) / 255u);
                    sh[3] = (uint8_t)(sa > 255u ? 255u : sa);
                }
            }
        }
    }
    for (int y = 0; y < bh; y++) {
        for (int x = 0; x < bw; x++) {
            const uint8_t* sp = &src[(y * bw + x) * 4];
            uint8_t lum = sp[0];
            if (sp[1] > lum) lum = sp[1];
            if (sp[2] > lum) lum = sp[2];
            if (lum > 0) {
                uint8_t* dp = &rgba[(y * bw + x) * 4];
                uint8_t a = (uint8_t)((lum * col.a) / 255u);
                dp[0] = col.r;
                dp[1] = col.g;
                dp[2] = col.b;
                dp[3] = (a > dp[3]) ? a : dp[3];
            }
        }
    }

    SelectObject(ui->mem_dc, old_bm);
    DeleteObject(hbm);

    if (ui->cache[victim].used && ui->cache[victim].tex) {
        SDL_DestroyTexture(ui->cache[victim].tex);
    }

    SDL_Texture* tex = SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STATIC, bw, bh);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        SDL_UpdateTexture(tex, NULL, rgba, bw * 4);
    }
    free(rgba);
    if (!tex) return NULL;

    ui->cache[victim].used = true;
    ui->cache[victim].hash = h;
    ui->cache[victim].tex = tex;
    ui->cache[victim].w = bw;
    ui->cache[victim].h = bh;
    ui->cache[victim].last_frame = ui->frame_tick;
    return &ui->cache[victim];
}

static void draw_text(Fb96UiContext* ui, int font_slot, const char* utf8, float x, float y, SDL_Color col, int align) {
    TextCacheEntry* e = get_text_texture(ui, font_slot, utf8, col);
    if (!e || !e->tex) return;
    float dx = x;
    if (align == 1) dx -= e->w * 0.5f;
    else if (align == 2) dx -= (float)e->w;
    SDL_FRect dst = { floorf(dx), floorf(y), (float)e->w, (float)e->h };
    SDL_RenderTexture(ui->renderer, e->tex, NULL, &dst);
}

static void fill_rect(SDL_Renderer* r, float x, float y, float w, float h, SDL_Color c) {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_FRect rc = { x, y, w, h };
    SDL_RenderFillRect(r, &rc);
}

static void stroke_rect(SDL_Renderer* r, float x, float y, float w, float h, float thick, SDL_Color c) {
    fill_rect(r, x, y, w, thick, c);
    fill_rect(r, x, y + h - thick, w, thick, c);
    fill_rect(r, x, y + thick, thick, h - 2.0f * thick, c);
    fill_rect(r, x + w - thick, y + thick, thick, h - 2.0f * thick, c);
}

static void draw_gradient_bg(SDL_Renderer* r, int w, int h, uint32_t tick, bool translucent_overlay) {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    if (translucent_overlay) {
        SDL_Color ov = { 6, 14, 28, 214 };
        fill_rect(r, 0, 0, (float)w, (float)h, ov);
    } else {
        SDL_Vertex verts[4] = {
            { { 0.0f,     0.0f     }, { 0.02f, 0.07f, 0.18f, 1.0f }, { 0, 0 } },
            { { (float)w, 0.0f     }, { 0.03f, 0.14f, 0.28f, 1.0f }, { 0, 0 } },
            { { (float)w, (float)h }, { 0.02f, 0.24f, 0.13f, 1.0f }, { 0, 0 } },
            { { 0.0f,     (float)h }, { 0.01f, 0.12f, 0.10f, 1.0f }, { 0, 0 } }
        };
        int indices[6] = { 0, 1, 2, 0, 2, 3 };
        SDL_RenderGeometry(r, NULL, verts, 4, indices, 6);

        float phase = fmodf((float)tick * 0.45f, 96.0f);
        SDL_Color stripe = { 255, 255, 255, 8 };
        for (float sx = -96.0f + phase; sx < (float)w; sx += 96.0f) {
            fill_rect(r, sx, 0.0f, 36.0f, (float)h, stripe);
        }
        SDL_Color line_col = { 0, 210, 110, 24 };
        float cx = w * 0.5f, cy = h * 0.54f;
        fill_rect(r, cx - 1.0f, 92.0f, 2.0f, (float)h - 140.0f, line_col);
        stroke_rect(r, w * 0.06f, 102.0f, w * 0.88f, (float)h - 154.0f, 2.0f, line_col);
        stroke_rect(r, cx - 110.0f, cy - 90.0f, 220.0f, 180.0f, 2.0f, line_col);
    }

    fill_rect(r, 0, 0, (float)w, 84.0f, (SDL_Color){ 6, 18, 38, 245 });
    fill_rect(r, 0, 80.0f, (float)w * 0.34f, 5.0f, COL_GREEN_BR);
    fill_rect(r, (float)w * 0.34f, 80.0f, (float)w * 0.32f, 5.0f, COL_GOLD);
    fill_rect(r, (float)w * 0.66f, 80.0f, (float)w * 0.34f, 5.0f, COL_BLUE_BR);
}

static bool point_in_rect(float px, float py, float x, float y, float w, float h) {
    return px >= x && px <= x + w && py >= y && py <= y + h;
}

static bool draw_menu_button(Fb96UiContext* ui, int idx, float x, float y, float w, float h,
                             const char* label, const char* right_value, bool hero_gold) {
    bool hovered = point_in_rect(ui->mouse_x, ui->mouse_y, x, y, w, h);
    if (hovered) ui->selected_idx = idx;
    bool selected = (ui->selected_idx == idx);

    SDL_Color bg = hero_gold
        ? (selected ? (SDL_Color){ 255, 206, 0, 255 } : (SDL_Color){ 224, 174, 0, 245 })
        : (selected ? COL_CARD_HOVER : COL_CARD_BG);
    SDL_Color border = hero_gold
        ? COL_WHITE
        : (selected ? COL_GOLD : (SDL_Color){ 48, 86, 138, 190 });

    fill_rect(ui->renderer, x, y, w, h, bg);
    if (selected && !hero_gold) {
        fill_rect(ui->renderer, x, y, 7.0f, h, COL_GOLD);
    } else if (!hero_gold) {
        fill_rect(ui->renderer, x, y, 4.0f, h, COL_GREEN_BR);
    }
    stroke_rect(ui->renderer, x, y, w, h, selected ? 2.0f : 1.0f, border);

    SDL_Color fg = hero_gold ? (SDL_Color){ 10, 22, 42, 255 } : (selected ? COL_GOLD_SOFT : COL_WHITE);
    int font_slot = hero_gold ? 2 : 1;
    if (right_value && right_value[0]) {
        draw_text(ui, font_slot, label, x + 22.0f, y + (h - 24.0f) * 0.5f, fg, 0);
        draw_text(ui, 1, right_value, x + w - 20.0f, y + (h - 24.0f) * 0.5f,
                  hero_gold ? fg : (selected ? COL_GOLD : COL_MUTED), 2);
    } else {
        draw_text(ui, font_slot, label, x + w * 0.5f, y + (h - (hero_gold ? 30.0f : 24.0f)) * 0.5f, fg, 1);
    }
    return hovered;
}

static int screen_item_count(Fb96UiScreen sc, bool game_loaded) {
    switch (sc) {
        case FB96_UI_HOME:       return game_loaded ? 8 : 7;
        case FB96_UI_CONTROLS:   return FB96_BTN_COUNT + 4;
        case FB96_UI_VIDEO:      return 7;
        case FB96_UI_AUDIO:      return 3;
        case FB96_UI_UPDATER:    return 4;
        case FB96_UI_P2P_HOME:   return 6; /* Nickname, Host Room, Join by Token, LAN/VPN Rooms, Input Delay, Back */
        case FB96_UI_P2P_HOST:   return 4; /* Copy Token, Paste Guest Token (NAT bilateral), Open Lobby, Cancel */
        case FB96_UI_P2P_JOIN:   return 4; /* Token Input Box, Paste Clipboard, Connect Now, Back */
        case FB96_UI_P2P_ROOMS:  return 6; /* Up to 5 discovered/recent rooms + Back */
        case FB96_UI_P2P_LOBBY:  return 3; /* Toggle READY, Copy Token, Leave Room */
        case FB96_UI_P2P_RESULT: return 2; /* Back to P2P Hub, Back to Main Menu */
        default:                 return 0;
    }
}

static Fb96UiAction activate_item(Fb96UiContext* ui, int idx, int dir, Fb96Settings* s,
                                  bool game_loaded, Fb96P2PSession* p2p) {
    if (ui->screen == FB96_UI_HOME) {
        if (dir != 0) return FB96_ACT_NONE;
        if (game_loaded) {
            switch (idx) {
                case 0: return FB96_ACT_START_OR_RESUME_GAME;
                case 1: return FB96_ACT_END_MATCH;
                case 2: return FB96_ACT_RESTART_GAME;
                case 3: fb96_ui_set_screen(ui, FB96_UI_CONTROLS); break;
                case 4: fb96_ui_set_screen(ui, FB96_UI_VIDEO);    break;
                case 5: fb96_ui_set_screen(ui, FB96_UI_AUDIO);    break;
                case 6: fb96_ui_set_screen(ui, FB96_UI_UPDATER);  break;
                case 7: return FB96_ACT_QUIT_APP;
            }
        } else {
            /* Clean Home Menu (without the Local 2P shortcut, plus Serverless Online 1v1 P2P!) */
            switch (idx) {
                case 0: return FB96_ACT_START_OR_RESUME_GAME;
                case 1: fb96_ui_set_screen(ui, FB96_UI_P2P_HOME); break;
                case 2: fb96_ui_set_screen(ui, FB96_UI_CONTROLS); break;
                case 3: fb96_ui_set_screen(ui, FB96_UI_VIDEO);    break;
                case 4: fb96_ui_set_screen(ui, FB96_UI_AUDIO);    break;
                case 5: fb96_ui_set_screen(ui, FB96_UI_UPDATER);  break;
                case 6: return FB96_ACT_QUIT_APP;
            }
        }
    } else if (ui->screen == FB96_UI_P2P_HOME) {
        int step = (dir == 0) ? 1 : dir;
        switch (idx) {
            case 0:
                if (dir == 0) {
                    ui->editing_field = 1;
                    SDL_StartTextInput(SDL_GetRenderWindow(ui->renderer));
                    fb96_ui_set_status_banner(ui, "Digite seu apelido e pressione ENTER para salvar.", false);
                }
                break;
            case 1:
                if (dir == 0) return FB96_ACT_P2P_HOST_CREATE;
                break;
            case 2:
                if (dir == 0) {
                    fb96_ui_set_screen(ui, FB96_UI_P2P_JOIN);
                }
                break;
            case 3:
                if (dir == 0) {
                    if (p2p) fb96_p2p_start_discovery(p2p, FB96_P2P_DISCOVERY_PORT);
                    fb96_ui_set_screen(ui, FB96_UI_P2P_ROOMS);
                }
                break;
            case 4:
                s->p2p_input_delay = (s->p2p_input_delay + step + 4) % 4;
                fb96_settings_save(s);
                break;
            case 5:
                if (dir == 0) fb96_ui_set_screen(ui, FB96_UI_HOME);
                break;
        }
    } else if (ui->screen == FB96_UI_P2P_HOST) {
        if (dir != 0) return FB96_ACT_NONE;
        Fb96P2PStatus pst;
        fb96_p2p_get_status(p2p, &pst);
        switch (idx) {
            case 0:
                if (pst.local_token[0] && fb96_clipboard_copy_text(pst.local_token)) {
                    fb96_ui_set_status_banner(ui, "Token da Sala copiado para a Area de Transferencia! Envie ao seu amigo.", false);
                }
                break;
            case 1: {
                char clip[160] = {0};
                if (fb96_clipboard_paste_text(clip, sizeof(clip))) {
                    snprintf(ui->token_input, sizeof(ui->token_input), "%s", clip);
                    return FB96_ACT_P2P_HOST_PUNCH_GUEST;
                } else {
                    fb96_ui_set_status_banner(ui, "Area de transferencia vazia! Copie primeiro o token do convidado.", true);
                }
                break;
            }
            case 2:
                fb96_ui_set_screen(ui, FB96_UI_P2P_LOBBY);
                break;
            case 3:
                return FB96_ACT_P2P_LEAVE;
        }
    } else if (ui->screen == FB96_UI_P2P_JOIN) {
        if (dir != 0) return FB96_ACT_NONE;
        switch (idx) {
            case 0:
                ui->editing_field = 2;
                SDL_StartTextInput(SDL_GetRenderWindow(ui->renderer));
                fb96_ui_set_status_banner(ui, "Digite ou pressione Ctrl+V para colar o Token (ou IP:Porta) e tecle ENTER.", false);
                break;
            case 1: {
                char clip[160] = {0};
                if (fb96_clipboard_paste_text(clip, sizeof(clip))) {
                    snprintf(ui->token_input, sizeof(ui->token_input), "%s", clip);
                    fb96_ui_set_status_banner(ui, "Token colado da Area de Transferencia!", false);
                } else {
                    fb96_ui_set_status_banner(ui, "Nenhum texto encontrado na Area de Transferencia.", true);
                }
                break;
            }
            case 2:
                return FB96_ACT_P2P_JOIN_CONNECT;
            case 3:
                fb96_ui_set_screen(ui, FB96_UI_P2P_HOME);
                break;
        }
    } else if (ui->screen == FB96_UI_P2P_ROOMS) {
        if (dir != 0) return FB96_ACT_NONE;
        if (idx == 5) {
            fb96_ui_set_screen(ui, FB96_UI_P2P_HOME);
            return FB96_ACT_NONE;
        }
        Fb96DiscoveredRoom rooms[5];
        int nr = p2p ? fb96_p2p_get_discovered_rooms(p2p, rooms, 5) : 0;
        if (idx < nr) {
            snprintf(ui->token_input, sizeof(ui->token_input), "%s", rooms[idx].token);
            return FB96_ACT_P2P_JOIN_CONNECT;
        }
        int valid_rec[5];
        int nrec = 0;
        for (int r = 0; r < s->recent_peer_count && nrec < 5; r++) {
            if (s->recent_peers[r].last_token[0]) {
                valid_rec[nrec++] = r;
            }
        }
        int rec_idx = idx - nr;
        if (rec_idx >= 0 && rec_idx < nrec) {
            int sidx = valid_rec[rec_idx];
            snprintf(ui->token_input, sizeof(ui->token_input), "%s", s->recent_peers[sidx].last_token);
            return FB96_ACT_P2P_JOIN_CONNECT;
        }
    } else if (ui->screen == FB96_UI_P2P_LOBBY) {
        if (dir != 0) return FB96_ACT_NONE;
        Fb96P2PStatus pst;
        fb96_p2p_get_status(p2p, &pst);
        switch (idx) {
            case 0:
                if (!pst.peer_connected) {
                    fb96_ui_set_status_banner(ui, "Aguarde o outro jogador conectar na Sala de Lobby antes de marcar PRONTO!", true);
                    return FB96_ACT_NONE;
                }
                return FB96_ACT_P2P_TOGGLE_READY;
            case 1: {
                const char* copy_tok = pst.room_token[0] ? pst.room_token : pst.local_token;
                if (copy_tok[0] && fb96_clipboard_copy_text(copy_tok)) {
                    char cmsg[160];
                    snprintf(cmsg, sizeof(cmsg), "Token da Sala (%s) copiado para a Area de Transferencia!",
                             pst.short_code[0] ? pst.short_code : "P2P");
                    fb96_ui_set_status_banner(ui, cmsg, false);
                }
                break;
            }
            case 2: return FB96_ACT_P2P_LEAVE;
        }
    } else if (ui->screen == FB96_UI_P2P_RESULT) {
        if (dir != 0) return FB96_ACT_NONE;
        if (idx == 0) return FB96_ACT_P2P_RETURN_LOBBY;
        else return FB96_ACT_P2P_LEAVE;
    } else if (ui->screen == FB96_UI_VIDEO) {
        int step = (dir == 0) ? 1 : dir;
        switch (idx) {
            case 0: s->fullscreen = !s->fullscreen; fb96_settings_save(s); return FB96_ACT_APPLY_VIDEO;
            case 1: s->resolution_index = (s->resolution_index + step + 4) % 4; fb96_settings_save(s); return FB96_ACT_APPLY_VIDEO;
            case 2: s->aspect_mode = (s->aspect_mode + step + 3) % 3; fb96_settings_save(s); return FB96_ACT_APPLY_VIDEO;
            case 3: s->scale_filter = 1 - s->scale_filter; fb96_settings_save(s); return FB96_ACT_APPLY_VIDEO;
            case 4: s->crt_scanlines = !s->crt_scanlines; fb96_settings_save(s); break;
            case 5: s->vsync = !s->vsync; fb96_settings_save(s); return FB96_ACT_APPLY_VIDEO;
            case 6: if (dir == 0) fb96_ui_set_screen(ui, FB96_UI_HOME); break;
        }
    } else if (ui->screen == FB96_UI_AUDIO) {
        int step = (dir == 0) ? 10 : (dir * 5);
        switch (idx) {
            case 0:
                if (dir == 0) s->master_volume = (s->master_volume >= 100) ? 0 : s->master_volume + 10;
                else s->master_volume += step;
                if (s->master_volume < 0) s->master_volume = 0;
                if (s->master_volume > 100) s->master_volume = 100;
                fb96_settings_save(s);
                return FB96_ACT_APPLY_AUDIO;
            case 1:
                s->muted = !s->muted;
                fb96_settings_save(s);
                return FB96_ACT_APPLY_AUDIO;
            case 2:
                if (dir == 0) fb96_ui_set_screen(ui, FB96_UI_HOME);
                break;
        }
    } else if (ui->screen == FB96_UI_CONTROLS) {
        if (idx == 0) {
            ui->ctrl_player_tab = 1 - ui->ctrl_player_tab;
        } else if (idx >= 1 && idx <= FB96_BTN_COUNT) {
            if (dir == 0) ui->capturing_btn = idx - 1;
        } else if (idx == FB96_BTN_COUNT + 1) {
            s->swap_gamepads = !s->swap_gamepads;
            fb96_settings_save(s);
            fb96_ui_set_status_banner(ui, s->swap_gamepads ? "Gamepads 1P <-> 2P invertidos!" : "Ordem normal dos Gamepads 1P / 2P.", false);
        } else if (idx == FB96_BTN_COUNT + 2) {
            if (dir == 0) {
                fb96_settings_reset_controls(s);
                fb96_settings_save(s);
                fb96_ui_set_status_banner(ui, "Controles restaurados para o padrao original!", false);
            }
        } else if (idx == FB96_BTN_COUNT + 3) {
            if (dir == 0) fb96_ui_set_screen(ui, FB96_UI_HOME);
        }
    } else if (ui->screen == FB96_UI_UPDATER) {
        if (dir != 0) return FB96_ACT_NONE;
        switch (idx) {
            case 0: {
                Fb96UpdateStatus st;
                fb96_updater_get_status(&st);
                if (st.state == FB96_UPD_AVAILABLE && st.download_url[0]) {
                    fb96_updater_open_download();
                } else {
                    fb96_updater_check_async(s->update_manifest_url);
                }
                break;
            }
            case 1: return FB96_ACT_PICK_ROM;
            case 2: fb96_open_logs_folder(); break;
            case 3: fb96_ui_set_screen(ui, FB96_UI_HOME); break;
        }
    }
    return FB96_ACT_NONE;
}

static bool hit_test_current_screen(Fb96UiContext* ui, float mx, float my, int win_w, int win_h, bool game_loaded, int* out_idx) {
    float cx = win_w * 0.5f;
    if (ui->screen == FB96_UI_HOME) {
        int count = screen_item_count(FB96_UI_HOME, game_loaded);
        float bw = (win_w < 1050) ? 580.0f : 660.0f;
        float y = 158.0f;
        for (int i = 0; i < count; i++) {
            float bh = (i == 0) ? 54.0f : 42.0f;
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, bh)) { *out_idx = i; return true; }
            y += bh + 9.0f;
        }
    } else if (ui->screen == FB96_UI_P2P_HOME) {
        float bw = (win_w < 1050) ? 640.0f : 740.0f;
        float y = 166.0f;
        for (int i = 0; i < 6; i++) {
            float bh = (i == 1) ? 50.0f : 44.0f;
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, bh)) { *out_idx = i; return true; }
            y += bh + 10.0f;
        }
    } else if (ui->screen == FB96_UI_P2P_HOST || ui->screen == FB96_UI_P2P_JOIN) {
        float bw = (win_w < 1050) ? 720.0f : 820.0f;
        float y = 326.0f;
        for (int i = 0; i < 4; i++) {
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, 46.0f)) { *out_idx = i; return true; }
            y += 56.0f;
        }
    } else if (ui->screen == FB96_UI_P2P_ROOMS) {
        float bw = (win_w < 1050) ? 720.0f : 820.0f;
        float y = 168.0f;
        for (int i = 0; i < 6; i++) {
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, 46.0f)) { *out_idx = i; return true; }
            y += 55.0f;
        }
    } else if (ui->screen == FB96_UI_P2P_LOBBY) {
        float bw = (win_w < 1050) ? 700.0f : 780.0f;
        float y = 370.0f;
        for (int i = 0; i < 3; i++) {
            float bh = (i == 0) ? 52.0f : 44.0f;
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, bh)) { *out_idx = i; return true; }
            y += bh + 10.0f;
        }
    } else if (ui->screen == FB96_UI_P2P_RESULT) {
        float bw = 640.0f, y = 380.0f;
        for (int i = 0; i < 2; i++) {
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, 48.0f)) { *out_idx = i; return true; }
            y += 60.0f;
        }
    } else if (ui->screen == FB96_UI_VIDEO) {
        float bw = (win_w < 1050) ? 620.0f : 680.0f;
        float y = 165.0f;
        for (int i = 0; i < 7; i++) {
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, 44.0f)) { *out_idx = i; return true; }
            y += 54.0f;
        }
    } else if (ui->screen == FB96_UI_AUDIO) {
        float bw = 640.0f, y = 200.0f;
        for (int i = 0; i < 3; i++) {
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, 50.0f)) { *out_idx = i; return true; }
            y += 64.0f;
        }
    } else if (ui->screen == FB96_UI_UPDATER) {
        float bw = (win_w < 1050) ? 720.0f : 800.0f;
        float y = 310.0f;
        for (int i = 0; i < 4; i++) {
            if (point_in_rect(mx, my, cx - bw * 0.5f, y, bw, 46.0f)) { *out_idx = i; return true; }
            y += 56.0f;
        }
    } else if (ui->screen == FB96_UI_CONTROLS) {
        float panel_w = (win_w < 1100) ? (win_w - 80.0f) : 960.0f;
        float left_x = cx - panel_w * 0.5f;
        if (point_in_rect(mx, my, left_x, 134.0f, panel_w, 40.0f)) { *out_idx = 0; return true; }
        float col_w = (panel_w - 20.0f) * 0.5f;
        for (int b = 0; b < FB96_BTN_COUNT; b++) {
            int col = b / 6, row = b % 6;
            float bx = left_x + col * (col_w + 20.0f);
            float by = 184.0f + row * 42.0f;
            if (point_in_rect(mx, my, bx, by, col_w, 36.0f)) { *out_idx = 1 + b; return true; }
        }
        float fy = 184.0f + 6 * 42.0f + 10.0f;
        float third_w = (panel_w - 24.0f) / 3.0f;
        if (point_in_rect(mx, my, left_x, fy, third_w, 40.0f)) { *out_idx = FB96_BTN_COUNT + 1; return true; }
        if (point_in_rect(mx, my, left_x + third_w + 12.0f, fy, third_w, 40.0f)) { *out_idx = FB96_BTN_COUNT + 2; return true; }
        if (point_in_rect(mx, my, left_x + 2.0f * (third_w + 12.0f), fy, third_w, 40.0f)) { *out_idx = FB96_BTN_COUNT + 3; return true; }
    }
    (void)win_h;
    return false;
}

Fb96UiAction fb96_ui_handle_event(Fb96UiContext* ui, const SDL_Event* ev, Fb96Settings* settings,
                                  bool game_loaded, Fb96P2PSession* p2p) {
    if (!ui || !ev || ui->screen == FB96_UI_NONE) return FB96_ACT_NONE;

    /* Text field editing mode (Nickname or Room Token) */
    if (ui->editing_field != 0) {
        char* buf = (ui->editing_field == 1) ? settings->player_nickname : ui->token_input;
        size_t cap = (ui->editing_field == 1) ? sizeof(settings->player_nickname) : sizeof(ui->token_input);

        if (ev->type == SDL_EVENT_TEXT_INPUT) {
            size_t cur = strlen(buf);
            for (const char* p = ev->text.text; *p && cur + 1 < cap; p++) {
                if ((unsigned char)*p >= 32) buf[cur++] = *p;
            }
            buf[cur] = '\0';
            return FB96_ACT_NONE;
        } else if (ev->type == SDL_EVENT_KEY_DOWN) {
            SDL_Scancode sc = ev->key.scancode;
            if (sc == SDL_SCANCODE_BACKSPACE) {
                size_t cur = strlen(buf);
                if (cur > 0) buf[cur - 1] = '\0';
            } else if (sc == SDL_SCANCODE_V && (ev->key.mod & SDL_KMOD_CTRL)) {
                char clip[160] = {0};
                if (fb96_clipboard_paste_text(clip, sizeof(clip))) {
                    snprintf(buf, cap, "%s", clip);
                }
            } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_ESCAPE) {
                if (ui->editing_field == 1) {
                    if (!settings->player_nickname[0]) snprintf(settings->player_nickname, sizeof(settings->player_nickname), "Craque96");
                    fb96_settings_save(settings);
                    fb96_ui_set_status_banner(ui, "Apelido salvo!", false);
                }
                ui->editing_field = 0;
                SDL_StopTextInput(SDL_GetRenderWindow(ui->renderer));
            }
            return FB96_ACT_NONE;
        }
    }

    /* Interactive key-remapping capture mode */
    if (ui->capturing_btn >= 0) {
        if (ev->type == SDL_EVENT_KEY_DOWN) {
            if (ev->key.scancode != SDL_SCANCODE_ESCAPE) {
                int* target = (ui->ctrl_player_tab == 0) ? settings->p1_keys : settings->p2_keys;
                target[ui->capturing_btn] = (int)ev->key.scancode;
                fb96_settings_save(settings);
                char msg[128];
                snprintf(msg, sizeof(msg), "Tecla '%s' atribuida com sucesso!", SDL_GetScancodeName(ev->key.scancode));
                fb96_ui_set_status_banner(ui, msg, false);
            }
            ui->capturing_btn = -1;
        }
        return FB96_ACT_NONE;
    }

    /* Ctrl+V quick paste shortcut directly on Join screen */
    if (ui->screen == FB96_UI_P2P_JOIN && ev->type == SDL_EVENT_KEY_DOWN &&
        ev->key.scancode == SDL_SCANCODE_V && (ev->key.mod & SDL_KMOD_CTRL)) {
        char clip[160] = {0};
        if (fb96_clipboard_paste_text(clip, sizeof(clip))) {
            snprintf(ui->token_input, sizeof(ui->token_input), "%s", clip);
            fb96_ui_set_status_banner(ui, "Token colado com Ctrl+V!", false);
        }
        return FB96_ACT_NONE;
    }

    int count = screen_item_count(ui->screen, game_loaded);
    if (ev->type == SDL_EVENT_MOUSE_MOTION) {
        ui->mouse_x = ev->motion.x;
        ui->mouse_y = ev->motion.y;
    } else if (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev->button.button == SDL_BUTTON_LEFT) {
        ui->mouse_x = ev->button.x;
        ui->mouse_y = ev->button.y;
        int w = 1280, h = 720;
        SDL_GetCurrentRenderOutputSize(ui->renderer, &w, &h);
        int hit = -1;
        if (hit_test_current_screen(ui, ui->mouse_x, ui->mouse_y, w, h, game_loaded, &hit)) {
            ui->selected_idx = hit;
            if (ui->screen == FB96_UI_AUDIO && hit == 0) {
                float bx = w * 0.5f - 320.0f;
                float ratio = (ui->mouse_x - (bx + 260.0f)) / 240.0f;
                if (ratio >= 0.0f && ratio <= 1.05f) {
                    int vol = (int)lrintf(ratio * 100.0f);
                    if (vol < 0) vol = 0;
                    if (vol > 100) vol = 100;
                    settings->master_volume = vol;
                    fb96_settings_save(settings);
                    return FB96_ACT_APPLY_AUDIO;
                }
            }
            return activate_item(ui, hit, 0, settings, game_loaded, p2p);
        }
    } else if (ev->type == SDL_EVENT_KEY_DOWN) {
        SDL_Scancode sc = ev->key.scancode;
        if (sc == SDL_SCANCODE_ESCAPE) {
            if (ui->screen == FB96_UI_HOME) {
                if (game_loaded) return FB96_ACT_START_OR_RESUME_GAME;
            } else if (ui->screen == FB96_UI_P2P_HOST || ui->screen == FB96_UI_P2P_LOBBY) {
                return FB96_ACT_P2P_LEAVE;
            } else if (ui->screen == FB96_UI_P2P_RESULT) {
                return FB96_ACT_P2P_RETURN_LOBBY;
            } else if (ui->screen == FB96_UI_P2P_JOIN || ui->screen == FB96_UI_P2P_ROOMS) {
                fb96_ui_set_screen(ui, FB96_UI_P2P_HOME);
            } else {
                fb96_ui_set_screen(ui, FB96_UI_HOME);
            }
        } else if (sc == SDL_SCANCODE_UP) {
            ui->selected_idx = (ui->selected_idx - 1 + count) % count;
        } else if (sc == SDL_SCANCODE_DOWN) {
            ui->selected_idx = (ui->selected_idx + 1) % count;
        } else if (sc == SDL_SCANCODE_LEFT) {
            return activate_item(ui, ui->selected_idx, -1, settings, game_loaded, p2p);
        } else if (sc == SDL_SCANCODE_RIGHT) {
            return activate_item(ui, ui->selected_idx, +1, settings, game_loaded, p2p);
        } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE) {
            return activate_item(ui, ui->selected_idx, 0, settings, game_loaded, p2p);
        }
    } else if (ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch (ev->gbutton.button) {
            case SDL_GAMEPAD_BUTTON_DPAD_UP:
                ui->selected_idx = (ui->selected_idx - 1 + count) % count;
                break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
                ui->selected_idx = (ui->selected_idx + 1) % count;
                break;
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
                return activate_item(ui, ui->selected_idx, -1, settings, game_loaded, p2p);
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
                return activate_item(ui, ui->selected_idx, +1, settings, game_loaded, p2p);
            case SDL_GAMEPAD_BUTTON_SOUTH:
            case SDL_GAMEPAD_BUTTON_START:
                return activate_item(ui, ui->selected_idx, 0, settings, game_loaded, p2p);
            case SDL_GAMEPAD_BUTTON_EAST:
                if (ui->screen == FB96_UI_P2P_HOST || ui->screen == FB96_UI_P2P_LOBBY) return FB96_ACT_P2P_LEAVE;
                else if (ui->screen == FB96_UI_P2P_RESULT) return FB96_ACT_P2P_RETURN_LOBBY;
                else if (ui->screen != FB96_UI_HOME) fb96_ui_set_screen(ui, FB96_UI_HOME);
                else if (game_loaded) return FB96_ACT_START_OR_RESUME_GAME;
                break;
            default: break;
        }
    }
    return FB96_ACT_NONE;
}

static void format_live_mask(uint16_t mask, char* out, size_t cap) {
    static const char* short_names[12] = {
        "B", "Y", "SEL", "START", "CIMA", "BAIXO", "ESQ", "DIR", "A", "X", "L", "R"
    };
    out[0] = '\0';
    size_t pos = 0;
    for (int i = 0; i < 12; i++) {
        if (mask & (1u << i)) {
            int n = snprintf(out + pos, cap - pos, "%s%s", pos ? " + " : "", short_names[i]);
            if (n > 0 && pos + (size_t)n < cap) pos += (size_t)n;
        }
    }
    if (pos == 0) snprintf(out, cap, "(nenhum)");
}

void fb96_ui_render(Fb96UiContext* ui, SDL_Renderer* renderer, int win_w, int win_h,
                    const Fb96Settings* settings, bool game_loaded, bool pad1_ok, bool pad2_ok,
                    uint16_t p1_live_mask, uint16_t p2_live_mask,
                    Fb96P2PSession* p2p) {
    if (!ui || ui->screen == FB96_UI_NONE) return;
    ui->renderer = renderer;
    ui->frame_tick++;

    draw_gradient_bg(renderer, win_w, win_h, ui->frame_tick, game_loaded);

    /* Top Header Title */
    draw_text(ui, 3, "FUTEBOL BRASILEIRO '96", 32.0f, 14.0f, COL_GOLD, 0);
    draw_text(ui, 0, "PORT NATIVO WINDOWS x64  •  RECOMPILACAO 65816 -> C17", (float)win_w - 32.0f, 32.0f, COL_MUTED, 2);

    float cx = win_w * 0.5f;
    Fb96P2PStatus pst;
    fb96_p2p_get_status(p2p, &pst);

    if (ui->screen == FB96_UI_HOME) {
        const char* sub = game_loaded
            ? "PARTIDA PAUSADA  —  CONTINUAR, REINICIAR OU ENCERRAR PARTIDA"
            : "EDICAO DESKTOP BRASILEIRAO ANOS 90  •  SINGLE PLAYER, 2P LOCAL & P2P ONLINE";
        draw_text(ui, 1, sub, cx, 112.0f, COL_GOLD_SOFT, 1);

        float bw = (win_w < 1050) ? 580.0f : 660.0f;
        float bx = cx - bw * 0.5f;
        float y  = 158.0f;

        if (game_loaded) {
            bool online_active = (pst.state == FB96_P2P_IN_MATCH || pst.state == FB96_P2P_RECONNECTING);
            draw_menu_button(ui, 0, bx, y, bw, 54.0f, "CONTINUAR PARTIDA", "ESC", true); y += 63.0f;
            draw_menu_button(ui, 1, bx, y, bw, 42.0f,
                             online_active ? "ABANDONAR PARTIDA ONLINE (DERROTA W.O. -> LOBBY)"
                                           : "ENCERRAR PARTIDA (VOLTAR A TELA INICIAL)",
                             online_active ? "W.O." : NULL, false);
            y += 51.0f;
            draw_menu_button(ui, 2, bx, y, bw, 42.0f, "REINICIAR CONSOLE", online_active ? "Indisponivel Online" : "F5", false); y += 51.0f;
            draw_menu_button(ui, 3, bx, y, bw, 42.0f, "CONFIGURAR CONTROLES (1P / 2P)", pad2_ok ? "2 Gamepads + Teclado" : (pad1_ok ? "1 Gamepad + Teclado" : "Teclado 1P/2P"), false); y += 51.0f;
            draw_menu_button(ui, 4, bx, y, bw, 42.0f, "VIDEO & RESOLUCAO", settings->fullscreen ? "Tela Cheia" : "Modo Janela", false); y += 51.0f;
            char vstr[32]; snprintf(vstr, sizeof(vstr), settings->muted ? "Mudo" : "%d%%", settings->master_volume);
            draw_menu_button(ui, 5, bx, y, bw, 42.0f, "AUDIO & VOLUME", vstr, false); y += 51.0f;
            draw_menu_button(ui, 6, bx, y, bw, 42.0f, "ATUALIZADOR, ROM & LOGS", "v" FB96_APP_VERSION, false); y += 51.0f;
            draw_menu_button(ui, 7, bx, y, bw, 42.0f, "SAIR DO APLICATIVO", NULL, false);
        } else {
            const char* play_lbl = settings->rom_path[0] ? "JOGAR AGORA" : "SELECIONAR ROM E JOGAR";
            draw_menu_button(ui, 0, bx, y, bw, 54.0f, play_lbl, NULL, true); y += 63.0f;
            draw_menu_button(ui, 1, bx, y, bw, 42.0f, "MULTIPLAYER ONLINE 1v1 (P2P / TOKEN)", "Sem Servidor", false); y += 51.0f;
            draw_menu_button(ui, 2, bx, y, bw, 42.0f, "CONFIGURAR CONTROLES (1P / 2P)", pad2_ok ? "2 Gamepads + Teclado" : (pad1_ok ? "1 Gamepad + Teclado" : "Teclado 1P/2P"), false); y += 51.0f;
            int rw = 1280, rh = 720; fb96_resolution_dims(settings->resolution_index, &rw, &rh);
            char rstr[64]; snprintf(rstr, sizeof(rstr), settings->fullscreen ? "Tela Cheia" : "%dx%d Janela", rw, rh);
            draw_menu_button(ui, 3, bx, y, bw, 42.0f, "VIDEO & RESOLUCAO", rstr, false); y += 51.0f;
            char vstr[32]; snprintf(vstr, sizeof(vstr), settings->muted ? "Mudo" : "%d%%", settings->master_volume);
            draw_menu_button(ui, 4, bx, y, bw, 42.0f, "AUDIO & VOLUME", vstr, false); y += 51.0f;
            draw_menu_button(ui, 5, bx, y, bw, 42.0f, "ATUALIZADOR, ROM & LOGS", "v" FB96_APP_VERSION, false); y += 51.0f;
            draw_menu_button(ui, 6, bx, y, bw, 42.0f, "SAIR DO APLICATIVO", NULL, false);
        }
    } else if (ui->screen == FB96_UI_P2P_HOME) {
        draw_text(ui, 2, "MULTIPLAYER ONLINE 1v1  —  CONEXAO DIRETA P2P (SEM SERVIDOR)", cx, 102.0f, COL_GOLD, 1);
        draw_text(ui, 0, "Conecte dois PCs diretamente por Token de Sala ou Descoberta Automatica em Rede Local / VPN — Zero AWS, Zero Servidor!", cx, 136.0f, COL_MUTED, 1);

        float bw = (win_w < 1050) ? 640.0f : 740.0f;
        float bx = cx - bw * 0.5f, y = 166.0f;
        char nick_val[64];
        snprintf(nick_val, sizeof(nick_val), ui->editing_field == 1 ? "[ %s_ ]" : "%s  (Editar)", settings->player_nickname);
        char delay_val[48];
        snprintf(delay_val, sizeof(delay_val), "<  %d frame%s + Rollback  >", settings->p2p_input_delay, settings->p2p_input_delay == 1 ? "" : "s");

        draw_menu_button(ui, 0, bx, y, bw, 44.0f, "Seu Apelido no Jogo", nick_val, ui->editing_field == 1); y += 54.0f;
        draw_menu_button(ui, 1, bx, y, bw, 50.0f, "CRIAR SALA P2P (GERAR TOKEN DE CONVITE)", "Host = 1P", true); y += 60.0f;
        draw_menu_button(ui, 2, bx, y, bw, 44.0f, "ENTRAR EM SALA COM TOKEN (COLAR CONVITE)", "Convidado = 2P", false); y += 54.0f;
        draw_menu_button(ui, 3, bx, y, bw, 44.0f, "SALAS DE LOBBY NA REDE / JOGADORES RECENTES", "Auto-Descoberta", false); y += 54.0f;
        draw_menu_button(ui, 4, bx, y, bw, 44.0f, "Atraso Base de Entrada (Rollback Netcode)", delay_val, false); y += 54.0f;
        draw_menu_button(ui, 5, bx, y, bw, 44.0f, "VOLTAR AO MENU PRINCIPAL", "ESC", false);
    } else if (ui->screen == FB96_UI_P2P_HOST) {
        draw_text(ui, 2, "SALA P2P CRIADA  —  AGUARDANDO ADVERSARIO", cx, 102.0f, COL_GOLD, 1);
        float bw = (win_w < 1050) ? 720.0f : 820.0f, bx = cx - bw * 0.5f;

        fill_rect(renderer, bx, 146.0f, bw, 164.0f, COL_CARD_BG);
        stroke_rect(renderer, bx, 146.0f, bw, 164.0f, 1.5f, COL_GOLD);

        draw_text(ui, 1, "CODIGO RAPIDO OU TOKEN DA SALA (envie qualquer um dos dois ao seu amigo):", bx + 18.0f, 156.0f, COL_GOLD_SOFT, 0);
        char tok_and_code[220];
        snprintf(tok_and_code, sizeof(tok_and_code), "Codigo: %s    |    Token: %s",
                 pst.short_code[0] ? pst.short_code : "-",
                 pst.local_token[0] ? pst.local_token : "(Gerando...)");
        draw_text(ui, 0, tok_and_code, bx + 18.0f, 190.0f, COL_GREEN_LITE, 0);

        char ep_line[256];
        snprintf(ep_line, sizeof(ep_line), "LAN: %s  |  WAN STUN: %s  |  Travessia CGNAT: %s",
                 pst.lan_endpoint[0] ? pst.lan_endpoint : "-",
                 pst.wan_endpoint[0] ? pst.wan_endpoint : "-",
                 pst.sig_connected ? "PRONTA (Online)" : "Conectando...");
        draw_text(ui, 0, ep_line, bx + 18.0f, 228.0f, pst.sig_connected ? COL_GREEN_LITE : COL_MUTED, 0);
        draw_text(ui, 0, pst.status_msg, bx + 18.0f, 266.0f, pst.peer_connected ? COL_GREEN_LITE : COL_WHITE, 0);

        float y = 326.0f;
        draw_menu_button(ui, 0, bx, y, bw, 46.0f, "COPIAR TOKEN DA SALA (AREA DE TRANSFERENCIA)", "Ctrl+C", true); y += 56.0f;
        draw_menu_button(ui, 1, bx, y, bw, 46.0f, "COLAR TOKEN DO CONVIDADO (OPCIONAL)", "Hole Punch", false); y += 56.0f;
        draw_menu_button(ui, 2, bx, y, bw, 46.0f, "ABRIR TELA DE LOBBY (VER PING & PRONTO)", pst.peer_connected ? "Conectado!" : "Aguardando", false); y += 56.0f;
        draw_menu_button(ui, 3, bx, y, bw, 46.0f, "FECHAR SALA E VOLTAR", "ESC", false);
    } else if (ui->screen == FB96_UI_P2P_JOIN) {
        draw_text(ui, 2, "ENTRAR EM SALA P2P  —  POR CODIGO CURTO OU TOKEN", cx, 102.0f, COL_GOLD, 1);
        float bw = (win_w < 1050) ? 720.0f : 820.0f, bx = cx - bw * 0.5f;

        fill_rect(renderer, bx, 148.0f, bw, 160.0f, COL_CARD_BG);
        stroke_rect(renderer, bx, 148.0f, bw, 160.0f, 1.5f, (SDL_Color){ 60, 120, 190, 220 });
        draw_text(ui, 1, "Cole o Token (FB96-1-...) ou digite so o Codigo de 8 letras (ex: FB96-3E23517B):", bx + 18.0f, 162.0f, COL_GOLD_SOFT, 0);

        fill_rect(renderer, bx + 18.0f, 200.0f, bw - 36.0f, 46.0f, (SDL_Color){ 6, 14, 28, 255 });
        stroke_rect(renderer, bx + 18.0f, 200.0f, bw - 36.0f, 46.0f, ui->editing_field == 2 ? 2.0f : 1.0f,
                    ui->editing_field == 2 ? COL_GOLD : COL_MUTED);
        char tok_disp[180];
        if (ui->token_input[0]) {
            snprintf(tok_disp, sizeof(tok_disp), "%s%s", ui->token_input, ui->editing_field == 2 ? "_" : "");
        } else {
            snprintf(tok_disp, sizeof(tok_disp), "%s", ui->editing_field == 2 ? "_" : "(Pressione Ctrl+V ou clique em COLAR DA AREA DE TRANSFERENCIA)");
        }
        draw_text(ui, 1, tok_disp, bx + 30.0f, 211.0f, ui->token_input[0] ? COL_GREEN_LITE : COL_MUTED, 0);
        draw_text(ui, 0, "Travessia automatica entre cidades: fura o NAT dos dois lados simultaneamente (e usa Tunel Auto em CGNAT fechado)!",
                  bx + 18.0f, 264.0f, COL_MUTED, 0);

        float y = 326.0f;
        draw_menu_button(ui, 0, bx, y, bw, 46.0f, "DIGITAR / EDITAR TOKEN MANUALMENTE", "Teclado", ui->editing_field == 2); y += 56.0f;
        draw_menu_button(ui, 1, bx, y, bw, 46.0f, "COLAR TOKEN DA AREA DE TRANSFERENCIA", "Ctrl+V", false); y += 56.0f;
        draw_menu_button(ui, 2, bx, y, bw, 46.0f, "CONECTAR A SALA AGORA", "P2P UDP", true); y += 56.0f;
        draw_menu_button(ui, 3, bx, y, bw, 46.0f, "VOLTAR", "ESC", false);
    } else if (ui->screen == FB96_UI_P2P_ROOMS) {
        draw_text(ui, 2, "SALAS DE LOBBY NA REDE LOCAL / VPN  &  JOGADORES RECENTES", cx, 102.0f, COL_GOLD, 1);
        draw_text(ui, 0, "Salas na mesma Wi-Fi/Cabo/VPN aparecem ao vivo abaixo! Entre cidades diferentes, use ENTRAR EM SALA COM TOKEN / CODIGO.", cx, 136.0f, COL_MUTED, 1);

        float bw = (win_w < 1050) ? 720.0f : 820.0f, bx = cx - bw * 0.5f, y = 168.0f;
        Fb96DiscoveredRoom rooms[5];
        int nr = p2p ? fb96_p2p_get_discovered_rooms(p2p, rooms, 5) : 0;

        /* Show only Recent Peers that actually have a saved Room Token/Code to reconnect to! */
        int valid_rec[5];
        int nrec = 0;
        for (int r = 0; r < settings->recent_peer_count && nrec < 5; r++) {
            if (settings->recent_peers[r].last_token[0]) {
                valid_rec[nrec++] = r;
            }
        }

        for (int i = 0; i < 5; i++) {
            if (i < nr) {
                char lbl[128], rval[96];
                snprintf(lbl, sizeof(lbl), "[SALA ABERTA NA REDE]  %s", rooms[i].room_title);
                snprintf(rval, sizeof(rval), "%s  •  Clique p/ Entrar", rooms[i].addr_str);
                draw_menu_button(ui, i, bx, y, bw, 46.0f, lbl, rval, false);
            } else {
                int ri = i - nr;
                if (ri >= 0 && ri < nrec) {
                    int sidx = valid_rec[ri];
                    char lbl[128];
                    snprintf(lbl, sizeof(lbl), "[ULTIMA SALA DE %s]  Reconectar com Token salvo", settings->recent_peers[sidx].name);
                    draw_menu_button(ui, i, bx, y, bw, 46.0f, lbl, "Entrar na Sala", false);
                } else if (i == 0 && nr == 0 && nrec == 0) {
                    draw_menu_button(ui, i, bx, y, bw, 46.0f, "(Nenhuma sala aberta na mesma Wi-Fi/LAN no momento — escutando UDP 27961)", "Aguardando", false);
                } else {
                    draw_menu_button(ui, i, bx, y, bw, 46.0f, "—  Vaga livre na lista  —", "", false);
                }
            }
            y += 55.0f;
        }
        draw_menu_button(ui, 5, bx, y, bw, 46.0f, "VOLTAR AO MENU ONLINE P2P", "ESC", true);
    } else if (ui->screen == FB96_UI_P2P_LOBBY) {
        char lobby_hdr[160];
        if (pst.short_code[0]) {
            snprintf(lobby_hdr, sizeof(lobby_hdr), "SALA DE LOBBY 1v1  —  CODIGO DA SALA:  %s", pst.short_code);
        } else {
            snprintf(lobby_hdr, sizeof(lobby_hdr), "SALA DE LOBBY 1v1  —  SINCRONIZACAO & VERIFICACAO DE ROM");
        }
        draw_text(ui, 2, lobby_hdr, cx, 98.0f, COL_GOLD, 1);
        draw_text(ui, 0, pst.status_msg, cx, 126.0f, pst.peer_connected ? COL_GREEN_LITE : COL_GOLD_SOFT, 1);
        float bw = (win_w < 1050) ? 700.0f : 780.0f, bx = cx - bw * 0.5f;

        /* Two Player Cards (1P Host vs 2P Guest) */
        float card_w = (bw - 24.0f) * 0.5f;
        fill_rect(renderer, bx, 152.0f, card_w, 144.0f, COL_CARD_BG);
        stroke_rect(renderer, bx, 152.0f, card_w, 144.0f, 2.0f, COL_GOLD);

        fill_rect(renderer, bx + card_w + 24.0f, 152.0f, card_w, 144.0f, COL_CARD_BG);
        stroke_rect(renderer, bx + card_w + 24.0f, 152.0f, card_w, 144.0f, 2.0f,
                    pst.peer_connected ? COL_GREEN_BR : COL_MUTED);

        const char* p1_name = pst.is_host ? pst.local_name : (pst.peer_connected ? pst.remote_name : "(Conectando ao Host...)");
        const char* p2_name = pst.is_host ? (pst.peer_connected ? pst.remote_name : "(Sala aberta: aguardando amigo)") : pst.local_name;
        bool p1_rdy = pst.is_host ? pst.local_ready : pst.remote_ready;
        bool p2_rdy = pst.is_host ? pst.remote_ready : pst.local_ready;

        draw_text(ui, 1, "JOGADOR 1 (HOST • CONTROLE 1P)", bx + 16.0f, 162.0f, COL_GOLD_SOFT, 0);
        draw_text(ui, 2, p1_name, bx + 16.0f, 194.0f, COL_WHITE, 0);
        draw_text(ui, 1, pst.peer_connected ? (p1_rdy ? "STATUS: PRONTO!" : "STATUS: NAO PRONTO") : (pst.is_host ? "SALA ONLINE ABERTA" : "BUSCANDO HOST..."),
                  bx + 16.0f, 246.0f, (pst.peer_connected && p1_rdy) ? COL_GREEN_LITE : COL_GOLD_SOFT, 0);

        float c2x = bx + card_w + 24.0f;
        draw_text(ui, 1, "JOGADOR 2 (CONVIDADO • CONTROLE 2P)", c2x + 16.0f, 162.0f, COL_GOLD_SOFT, 0);
        draw_text(ui, 2, p2_name, c2x + 16.0f, 194.0f, pst.peer_connected || !pst.is_host ? COL_WHITE : COL_MUTED, 0);
        draw_text(ui, 1, pst.peer_connected ? (p2_rdy ? "STATUS: PRONTO!" : "STATUS: NAO PRONTO")
                                            : (pst.is_host ? "ENVIE O CODIGO/TOKEN AO AMIGO" : "CONECTANDO A SALA..."),
                  c2x + 16.0f, 246.0f, (pst.peer_connected && p2_rdy) ? COL_GREEN_LITE : COL_MUTED, 0);

        /* Telemetry Bar: Ping, ROM SHA-256 verification, CGNAT Signaling, Peer */
        fill_rect(renderer, bx, 310.0f, bw, 44.0f, COL_CARD_BG);
        stroke_rect(renderer, bx, 310.0f, bw, 44.0f, 1.0f, (SDL_Color){ 52, 102, 160, 200 });
        char net_info[256];
        if (pst.peer_connected) {
            snprintf(net_info, sizeof(net_info), "Latencia: %d ms   |   ROM: %s   |   Modo: %s   |   Par: %s",
                     pst.ping_ms,
                     pst.rom_verified ? "VERIFICADA (100% IGUAL)" : "VERIFICANDO...",
                     pst.udp_direct ? "UDP Direto" : "Tunel Auto CGNAT",
                     pst.peer_endpoint[0] ? pst.peer_endpoint : "-");
        } else {
            snprintf(net_info, sizeof(net_info), "Codigo: %s   |   Travessia CGNAT Internet: %s   |   WAN: %s",
                     pst.short_code[0] ? pst.short_code : "-",
                     pst.sig_connected ? "ONLINE (Pronta p/ reconexao)" : "Conectando...",
                     pst.wan_endpoint[0] ? pst.wan_endpoint : pst.lan_endpoint);
        }
        draw_text(ui, 0, net_info, cx, 321.0f, (pst.peer_connected ? pst.rom_verified : pst.sig_connected) ? COL_GREEN_LITE : COL_GOLD_SOFT, 1);

        float y = 370.0f;
        draw_menu_button(ui, 0, bx, y, bw, 52.0f,
                         !pst.peer_connected ? "AGUARDANDO ADVERSARIO ENTRAR NA SALA..."
                                             : (pst.local_ready ? "DESMARCAR PRONTO (AGUARDANDO ADVERSARIO)"
                                                                : "ESTOU PRONTO! (INICIAR QUANDO AMBOS MARCAREM)"),
                         pst.peer_connected ? (pst.local_ready ? "PRONTO" : "ENTER") : "Aguarde", pst.peer_connected);
        y += 62.0f;
        draw_menu_button(ui, 1, bx, y, bw, 44.0f, "COPIAR TOKEN DA SALA (PARA ENVIAR OU RECONECTAR)", pst.short_code[0] ? pst.short_code : "Ctrl+C", !pst.peer_connected); y += 54.0f;
        draw_menu_button(ui, 2, bx, y, bw, 44.0f, "FECHAR / SAIR DA SALA DE LOBBY", "ESC", false);
    } else if (ui->screen == FB96_UI_P2P_RESULT) {
        SDL_Color hdr_col = COL_GOLD;
        SDL_Color bdr_col = COL_GOLD;
        const char* hdr_txt = "ENCERRAMENTO DA PARTIDA ONLINE P2P";
        char verdict_ln[192] = {0};

        if (pst.outcome == FB96_OUTCOME_VICTORY_WO) {
            hdr_col = COL_GOLD;
            bdr_col = COL_GREEN_BR;
            hdr_txt = pst.outcome_title[0] ? pst.outcome_title : "VITORIA POR W.O. — ADVERSARIO SAIU DA PARTIDA!";
            snprintf(verdict_ln, sizeof(verdict_ln),
                     "RESULTADO OFICIAL:  VITORIA PARA %s  (DERROTA DE %s POR ABANDONO)",
                     pst.winner_name[0] ? pst.winner_name : "VOCE",
                     pst.quitter_name[0] ? pst.quitter_name : "ADVERSARIO");
        } else if (pst.outcome == FB96_OUTCOME_DEFEAT_FORFEIT) {
            hdr_col = COL_ERR_RED;
            bdr_col = COL_ERR_RED;
            hdr_txt = pst.outcome_title[0] ? pst.outcome_title : "DERROTA POR ABANDONO (W.O.)";
            snprintf(verdict_ln, sizeof(verdict_ln),
                     "VOCE SAIU DA PARTIDA — VITORIA CONCEDIDA A %s (W.O.)",
                     pst.winner_name[0] ? pst.winner_name : "SEU ADVERSARIO");
        } else {
            snprintf(verdict_ln, sizeof(verdict_ln),
                     "PARTIDA ENCERRADA — CONFIRME PARA VOLTAR A SALA DE LOBBY");
        }

        draw_text(ui, 2, hdr_txt, cx, 108.0f, hdr_col, 1);
        float bw = (win_w < 1050) ? 720.0f : 800.0f, bx = cx - bw * 0.5f;

        fill_rect(renderer, bx, 154.0f, bw, 200.0f, COL_CARD_BG);
        stroke_rect(renderer, bx, 154.0f, bw, 200.0f, 2.0f, bdr_col);

        /* Prominent W.O. / Verdict Banner inside card */
        fill_rect(renderer, bx + 16.0f, 168.0f, bw - 32.0f, 40.0f,
                  pst.outcome == FB96_OUTCOME_DEFEAT_FORFEIT
                      ? (SDL_Color){ 64, 18, 22, 240 }
                      : (SDL_Color){ 16, 56, 36, 240 });
        draw_text(ui, 1, verdict_ln, cx, 178.0f,
                  pst.outcome == FB96_OUTCOME_DEFEAT_FORFEIT ? COL_ERR_RED : COL_GREEN_LITE, 1);

        char score_ln[160];
        if (pst.match_kickoff_reached) {
            snprintf(score_ln, sizeof(score_ln), "PLACAR DA PARTIDA NO MOMENTO DA SAIDA:   1P  %u   x   %u  2P",
                     (unsigned)pst.last_score_p1, (unsigned)pst.last_score_p2);
        } else {
            snprintf(score_ln, sizeof(score_ln), "SAIDA ANTES DO APITO INICIAL  —  VITORIA POR W.O. (3 x 0 OFICIAL)");
        }
        draw_text(ui, 1, score_ln, cx, 222.0f, COL_GOLD_SOFT, 1);

        draw_text(ui, 0, pst.status_msg, cx, 264.0f, COL_WHITE, 1);

        char stats_ln[200];
        snprintf(stats_ln, sizeof(stats_ln), "Quadros Sincronizados: %u   |   Rollbacks: %u (max %u f)   |   Desyncs: %s",
                 pst.match_frame, pst.rollback_count, pst.max_rollback_depth,
                 pst.desync_detected ? "SIM" : "0 (100% Deterministico)");
        draw_text(ui, 0, stats_ln, cx, 308.0f, COL_MUTED, 1);

        const char* primary_btn = pst.room_alive
            ? "CONFIRMAR E VOLTAR A SALA DE LOBBY"
            : "CONFIRMAR E VOLTAR AO MENU ONLINE P2P";
        draw_menu_button(ui, 0, cx - 320.0f, 380.0f, 640.0f, 48.0f, primary_btn, "ENTER", true);
        draw_menu_button(ui, 1, cx - 320.0f, 440.0f, 640.0f, 48.0f, "FECHAR SALA E SAIR DO LOBBY", "ESC = Lobby", false);
    } else if (ui->screen == FB96_UI_VIDEO) {
        draw_text(ui, 2, "CONFIGURACAO DE VIDEO & RESOLUCAO", cx, 112.0f, COL_GOLD, 1);
        float bw = (win_w < 1050) ? 620.0f : 680.0f;
        float bx = cx - bw * 0.5f, y = 165.0f;
        int rw = 1280, rh = 720; fb96_resolution_dims(settings->resolution_index, &rw, &rh);
        char res_lbl[48]; snprintf(res_lbl, sizeof(res_lbl), "<  %d x %d  >", rw, rh);
        const char* asp_names[3] = { "<  4:3 TV Classica  >", "<  8:7 Nativo SNES  >", "<  16:9 Esticado  >" };

        draw_menu_button(ui, 0, bx, y, bw, 44.0f, "Modo de Exibicao (Atalho F11)", settings->fullscreen ? "<  Tela Cheia  >" : "<  Modo Janela  >", false); y += 54.0f;
        draw_menu_button(ui, 1, bx, y, bw, 44.0f, "Resolucao da Janela", res_lbl, false); y += 54.0f;
        draw_menu_button(ui, 2, bx, y, bw, 44.0f, "Proporcao da Imagem", asp_names[settings->aspect_mode % 3], false); y += 54.0f;
        draw_menu_button(ui, 3, bx, y, bw, 44.0f, "Filtro de Escala", settings->scale_filter ? "<  Suave (Linear)  >" : "<  Pixel Nitido  >", false); y += 54.0f;
        draw_menu_button(ui, 4, bx, y, bw, 44.0f, "Scanlines CRT Anos 90", settings->crt_scanlines ? "<  Ativado  >" : "<  Desativado  >", false); y += 54.0f;
        draw_menu_button(ui, 5, bx, y, bw, 44.0f, "Sincronizacao Vertical (VSync)", settings->vsync ? "<  Ativado  >" : "<  Desativado  >", false); y += 54.0f;
        draw_menu_button(ui, 6, bx, y, bw, 44.0f, "VOLTAR AO MENU PRINCIPAL", "ESC", true);
    } else if (ui->screen == FB96_UI_AUDIO) {
        draw_text(ui, 2, "CONFIGURACAO DE AUDIO & SOM", cx, 118.0f, COL_GOLD, 1);
        draw_text(ui, 0, "Processador Sonoro: SPC700 / DSP Estereo 32.040 Hz (Amostras BRR Originais)", cx, 154.0f, COL_MUTED, 1);

        float bw = 640.0f, bx = cx - bw * 0.5f, y = 200.0f;
        char vol_txt[32]; snprintf(vol_txt, sizeof(vol_txt), "<  %d%%  >", settings->master_volume);
        draw_menu_button(ui, 0, bx, y, bw, 50.0f, "Volume Geral", vol_txt, false);
        float bar_x = bx + 260.0f, bar_y = y + 19.0f, bar_w = 240.0f, bar_h = 12.0f;
        fill_rect(renderer, bar_x, bar_y, bar_w, bar_h, (SDL_Color){ 24, 42, 68, 255 });
        fill_rect(renderer, bar_x, bar_y, bar_w * (settings->master_volume / 100.0f), bar_h,
                  settings->muted ? COL_MUTED : COL_GREEN_BR);
        stroke_rect(renderer, bar_x, bar_y, bar_w, bar_h, 1.0f, COL_GOLD);
        y += 64.0f;

        draw_menu_button(ui, 1, bx, y, bw, 50.0f, "Silenciar Audio (Mudo)", settings->muted ? "<  Ativado (Mudo)  >" : "<  Desativado  >", false);
        y += 64.0f;
        draw_menu_button(ui, 2, bx, y, bw, 50.0f, "VOLTAR AO MENU PRINCIPAL", "ESC", true);
    } else if (ui->screen == FB96_UI_CONTROLS) {
        draw_text(ui, 2, "CONTROLES INDEPENDENTES  —  JOGADOR 1 & JOGADOR 2", cx, 98.0f, COL_GOLD, 1);
        float panel_w = (win_w < 1100) ? (win_w - 80.0f) : 960.0f;
        float left_x = cx - panel_w * 0.5f;

        const char* tab_lbl = (ui->ctrl_player_tab == 0)
            ? "EDITANDO: JOGADOR 1 (Clique ou Setas p/ alternar Jogador 2)"
            : "EDITANDO: JOGADOR 2 (Clique ou Setas p/ alternar Jogador 1)";
        const char* pad_status = (ui->ctrl_player_tab == 0)
            ? (pad1_ok ? "Gamepad 1 Ativo" : "Teclado 1P")
            : (pad2_ok ? "Gamepad 2 Ativo" : "Teclado 2P");
        draw_menu_button(ui, 0, left_x, 134.0f, panel_w, 40.0f, tab_lbl, pad_status, false);

        const int* keys = (ui->ctrl_player_tab == 0) ? settings->p1_keys : settings->p2_keys;
        float col_w = (panel_w - 20.0f) * 0.5f;
        for (int b = 0; b < FB96_BTN_COUNT; b++) {
            int col = b / 6, row = b % 6;
            float bx = left_x + col * (col_w + 20.0f);
            float by = 184.0f + row * 42.0f;
            const char* kname = (ui->capturing_btn == b)
                ? "[ PRESSIONE TECLA... ]"
                : SDL_GetScancodeName((SDL_Scancode)keys[b]);
            draw_menu_button(ui, 1 + b, bx, by, col_w, 36.0f, fb96_snes_button_label(b),
                             (kname && kname[0]) ? kname : "?", ui->capturing_btn == b);
        }
        float fy = 184.0f + 6 * 42.0f + 10.0f;
        float third_w = (panel_w - 24.0f) / 3.0f;
        draw_menu_button(ui, FB96_BTN_COUNT + 1, left_x, fy, third_w, 40.0f,
                         settings->swap_gamepads ? "GAMEPADS: INVERTIDOS" : "INVERTER GAMEPADS 1P/2P", NULL, false);
        draw_menu_button(ui, FB96_BTN_COUNT + 2, left_x + third_w + 12.0f, fy, third_w, 40.0f,
                         "RESTAURAR PADRAO", NULL, false);
        draw_menu_button(ui, FB96_BTN_COUNT + 3, left_x + 2.0f * (third_w + 12.0f), fy, third_w, 40.0f,
                         "VOLTAR AO MENU", NULL, true);

        float ty = fy + 50.0f;
        fill_rect(renderer, left_x, ty, panel_w, 38.0f, COL_CARD_BG);
        stroke_rect(renderer, left_x, ty, panel_w, 38.0f, 1.0f, (SDL_Color){ 48, 96, 150, 190 });
        char m1[128], m2[128], live_txt[320];
        format_live_mask(p1_live_mask, m1, sizeof(m1));
        format_live_mask(p2_live_mask, m2, sizeof(m2));
        snprintf(live_txt, sizeof(live_txt), "TESTE AO VIVO   •   JOGADOR 1: %s     |     JOGADOR 2: %s", m1, m2);
        draw_text(ui, 0, live_txt, cx, ty + 8.0f, (p1_live_mask || p2_live_mask) ? COL_GOLD : COL_MUTED, 1);
    } else if (ui->screen == FB96_UI_UPDATER) {
        draw_text(ui, 2, "ATUALIZADOR DO APLICATIVO, ROM & DIAGNOSTICO", cx, 106.0f, COL_GOLD, 1);
        float bw = (win_w < 1050) ? 720.0f : 800.0f, bx = cx - bw * 0.5f;

        fill_rect(renderer, bx, 150.0f, bw, 142.0f, COL_CARD_BG);
        stroke_rect(renderer, bx, 150.0f, bw, 142.0f, 1.0f, (SDL_Color){ 60, 110, 170, 200 });

        Fb96UpdateStatus ust;
        fb96_updater_get_status(&ust);
        draw_text(ui, 1, ust.message, bx + 18.0f, 162.0f,
                  (ust.state == FB96_UPD_AVAILABLE) ? COL_GOLD : COL_WHITE, 0);

        char rom_line[600];
        snprintf(rom_line, sizeof(rom_line), "ROM Atual: %s",
                 settings->rom_path[0] ? settings->rom_path : "(Nenhuma ROM selecionada)");
        draw_text(ui, 0, rom_line, bx + 18.0f, 198.0f, COL_MUTED, 0);

        char log_path[512], cfg_path[512];
        fb96_log_file_path(log_path, sizeof(log_path));
        fb96_settings_file_path(cfg_path, sizeof(cfg_path));
        char p1[600], p2[600];
        snprintf(p1, sizeof(p1), "Preferencias: %s", cfg_path);
        snprintf(p2, sizeof(p2), "Log Diagnostico: %s", log_path);
        draw_text(ui, 0, p1, bx + 18.0f, 228.0f, COL_MUTED, 0);
        draw_text(ui, 0, p2, bx + 18.0f, 254.0f, COL_MUTED, 0);

        float y = 310.0f;
        const char* upd_btn = (ust.state == FB96_UPD_AVAILABLE)
            ? "BAIXAR ATUALIZACAO DISPONIVEL"
            : "VERIFICAR ATUALIZACOES DO APLICATIVO";
        draw_menu_button(ui, 0, bx, y, bw, 46.0f, upd_btn, "HTTPS / WinHTTP", false); y += 56.0f;
        draw_menu_button(ui, 1, bx, y, bw, 46.0f, "SELECIONAR ARQUIVO ROM (.SMC / .SFC)", "BYOR", false); y += 56.0f;
        draw_menu_button(ui, 2, bx, y, bw, 46.0f, "ABRIR PASTA DE LOGS PARA DIAGNOSTICO", "Explorer", false); y += 56.0f;
        draw_menu_button(ui, 3, bx, y, bw, 46.0f, "VOLTAR AO MENU PRINCIPAL", "ESC", true);
    }

    if (ui->banner_msg[0] && ui->frame_tick < ui->banner_until_tick) {
        SDL_Color bc = ui->banner_err ? COL_ERR_RED : COL_GOLD_SOFT;
        draw_text(ui, 1, ui->banner_msg, cx, (float)win_h - 68.0f, bc, 1);
    }

    fill_rect(renderer, 0, (float)win_h - 36.0f, (float)win_w, 36.0f, (SDL_Color){ 5, 12, 24, 235 });
    const char* rom_badge = settings->rom_path[0] ? "ROM: Pronta" : "ROM: Pendente (Clique em JOGAR)";
    char footer_l[256];
    snprintf(footer_l, sizeof(footer_l), "%s  |  2.025 Funcoes C17 Nativas  |  P2P Serverless 1v1", rom_badge);
    draw_text(ui, 0, footer_l, 24.0f, (float)win_h - 28.0f, COL_MUTED, 0);
    draw_text(ui, 0, "Mouse / Setas / Gamepad  •  F11 Tela Cheia  •  ESC Menu", (float)win_w - 24.0f, (float)win_h - 28.0f, COL_MUTED, 2);
}

void fb96_ui_render_netplay_hud(Fb96UiContext* ui, SDL_Renderer* renderer, int win_w,
                                const Fb96P2PStatus* p2p_st) {
    if (!ui || !renderer || !p2p_st) return;
    if (p2p_st->state != FB96_P2P_IN_MATCH && p2p_st->state != FB96_P2P_RECONNECTING) return;
    ui->renderer = renderer;

    float pill_w = 430.0f, pill_h = 28.0f;
    float px = (float)win_w - pill_w - 14.0f, py = 10.0f;
    fill_rect(renderer, px, py, pill_w, pill_h, (SDL_Color){ 6, 16, 32, 205 });
    stroke_rect(renderer, px, py, pill_w, pill_h, 1.0f,
                p2p_st->state == FB96_P2P_RECONNECTING ? COL_ERR_RED : COL_GREEN_BR);

    char txt[192];
    if (p2p_st->state == FB96_P2P_RECONNECTING) {
        snprintf(txt, sizeof(txt), "RECONECTANDO P2P...  %s", p2p_st->status_msg);
        draw_text(ui, 0, txt, px + pill_w * 0.5f, py + 4.0f, COL_ERR_RED, 1);
    } else {
        const char* p1n = p2p_st->is_host ? p2p_st->local_name : p2p_st->remote_name;
        const char* p2n = p2p_st->is_host ? p2p_st->remote_name : p2p_st->local_name;
        snprintf(txt, sizeof(txt), "P2P 1v1: %s vs %s  •  Ping %d ms  •  RB %u",
                 p1n, p2n, p2p_st->ping_ms, p2p_st->rollback_count);
        draw_text(ui, 0, txt, px + pill_w * 0.5f, py + 4.0f, COL_GREEN_LITE, 1);
    }
}

void fb96_ui_render_scanlines(SDL_Renderer* renderer, const SDL_FRect* game_rect) {
    if (!renderer || !game_rect || game_rect->h < 224.0f) return;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 44);
    float step = game_rect->h / 224.0f;
    if (step < 2.0f) return;
    for (float y = game_rect->y; y < game_rect->y + game_rect->h; y += step) {
        SDL_FRect line = { game_rect->x, floorf(y), game_rect->w, 1.0f };
        SDL_RenderFillRect(renderer, &line);
    }
}
