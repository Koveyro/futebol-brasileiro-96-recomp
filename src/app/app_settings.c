#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <SDL3/SDL.h>

#include "fb96/app_settings.h"
#include "fb96/app_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* SNES button indices: 0=B, 1=Y, 2=Select, 3=Start, 4=Up, 5=Down, 6=Left, 7=Right, 8=A, 9=X, 10=L, 11=R */
static const char* kBtnLabels[FB96_BTN_COUNT] = {
    "B (Passe / Rasteiro)",
    "Y (Pique / Carrinho)",
    "SELECT (Tatica)",
    "START (Pausa / Confirma)",
    "CIMA",
    "BAIXO",
    "ESQUERDA",
    "DIREITA",
    "A (Chute / Cruzamento)",
    "X (Lancamento / Balao)",
    "L (Troca Pagina Esq.)",
    "R (Troca Pagina Dir.)"
};

const char* fb96_snes_button_label(int btn_idx) {
    if (btn_idx < 0 || btn_idx >= FB96_BTN_COUNT) return "?";
    return kBtnLabels[btn_idx];
}

void fb96_resolution_dims(int index, int* out_w, int* out_h) {
    static const int dims[4][2] = {
        { 960,  720 },
        { 1280, 720 },
        { 1600, 900 },
        { 1920, 1080 }
    };
    if (index < 0 || index > 3) index = 1;
    if (out_w) *out_w = dims[index][0];
    if (out_h) *out_h = dims[index][1];
}

void fb96_settings_reset_controls(Fb96Settings* s) {
    s->p1_keys[0]  = SDL_SCANCODE_Z;
    s->p1_keys[1]  = SDL_SCANCODE_A;
    s->p1_keys[2]  = SDL_SCANCODE_RSHIFT;
    s->p1_keys[3]  = SDL_SCANCODE_RETURN;
    s->p1_keys[4]  = SDL_SCANCODE_UP;
    s->p1_keys[5]  = SDL_SCANCODE_DOWN;
    s->p1_keys[6]  = SDL_SCANCODE_LEFT;
    s->p1_keys[7]  = SDL_SCANCODE_RIGHT;
    s->p1_keys[8]  = SDL_SCANCODE_X;
    s->p1_keys[9]  = SDL_SCANCODE_S;
    s->p1_keys[10] = SDL_SCANCODE_Q;
    s->p1_keys[11] = SDL_SCANCODE_W;

    s->p2_keys[0]  = SDL_SCANCODE_B;
    s->p2_keys[1]  = SDL_SCANCODE_G;
    s->p2_keys[2]  = SDL_SCANCODE_TAB;
    s->p2_keys[3]  = SDL_SCANCODE_BACKSPACE;
    s->p2_keys[4]  = SDL_SCANCODE_I;
    s->p2_keys[5]  = SDL_SCANCODE_K;
    s->p2_keys[6]  = SDL_SCANCODE_J;
    s->p2_keys[7]  = SDL_SCANCODE_L;
    s->p2_keys[8]  = SDL_SCANCODE_N;
    s->p2_keys[9]  = SDL_SCANCODE_H;
    s->p2_keys[10] = SDL_SCANCODE_T;
    s->p2_keys[11] = SDL_SCANCODE_Y;
}

static bool file_exists_nonempty(const char* path) {
    if (!path || !path[0]) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) return false;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    return fad.nFileSizeLow >= 0x8000u || fad.nFileSizeHigh > 0u;
}

static void auto_discover_rom(Fb96Settings* s) {
    if (file_exists_nonempty(s->rom_path)) return;

    const char* candidates[] = {
        "Futebol Brasileiro 96.smc",
        "..\\Futebol Brasileiro 96.smc",
        "Futebol Brasileiro 96.sfc",
        "..\\Futebol Brasileiro 96.sfc"
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (file_exists_nonempty(candidates[i])) {
            GetFullPathNameA(candidates[i], (DWORD)sizeof(s->rom_path), s->rom_path, NULL);
            LOG_INFO("ROM detectada automaticamente em: %s", s->rom_path);
            return;
        }
    }

    /* Also check relative to executable directory */
    char exe_path[512] = {0};
    if (GetModuleFileNameA(NULL, exe_path, sizeof(exe_path))) {
        char* slash = strrchr(exe_path, '\\');
        if (slash) {
            *slash = '\0';
            char probe[512];
            snprintf(probe, sizeof(probe), "%s\\Futebol Brasileiro 96.smc", exe_path);
            if (file_exists_nonempty(probe)) {
                snprintf(s->rom_path, sizeof(s->rom_path), "%s", probe);
                LOG_INFO("ROM detectada ao lado do executavel: %s", s->rom_path);
                return;
            }
            snprintf(probe, sizeof(probe), "%s\\..\\Futebol Brasileiro 96.smc", exe_path);
            if (file_exists_nonempty(probe)) {
                GetFullPathNameA(probe, (DWORD)sizeof(s->rom_path), s->rom_path, NULL);
                LOG_INFO("ROM detectada na pasta pai do executavel: %s", s->rom_path);
                return;
            }
        }
    }
}

void fb96_settings_defaults(Fb96Settings* s) {
    memset(s, 0, sizeof(*s));
    snprintf(s->update_manifest_url, sizeof(s->update_manifest_url),
             "https://releases.fb96recomp.invalid/latest.json");
    DWORD ulen = (DWORD)sizeof(s->player_nickname);
    if (!GetUserNameA(s->player_nickname, &ulen) || !s->player_nickname[0]) {
        snprintf(s->player_nickname, sizeof(s->player_nickname), "Craque96");
    }
    s->p2p_default_port = 27960;
    s->p2p_input_delay = 1;
    s->resolution_index = 1; /* 1280x720 */
    s->fullscreen = false;
    s->aspect_mode = FB96_ASPECT_4_3;
    s->scale_filter = 0;     /* Nearest crisp pixels */
    s->crt_scanlines = true;
    s->vsync = true;
    s->master_volume = 85;
    s->muted = false;
    s->auto_check_updates = false;
    fb96_settings_reset_controls(s);
    auto_discover_rom(s);
}

void fb96_settings_add_recent_peer(Fb96Settings* s, const char* name, const char* token) {
    if (!s || !name || !name[0]) return;
    int existing = -1;
    for (int i = 0; i < s->recent_peer_count; i++) {
        if (_stricmp(s->recent_peers[i].name, name) == 0) { existing = i; break; }
    }
    if (existing >= 0) {
        Fb96SavedPeer tmp = s->recent_peers[existing];
        if (token && token[0]) snprintf(tmp.last_token, sizeof(tmp.last_token), "%s", token);
        for (int i = existing; i > 0; i--) s->recent_peers[i] = s->recent_peers[i - 1];
        s->recent_peers[0] = tmp;
        return;
    }
    int max_move = (s->recent_peer_count < FB96_MAX_RECENT_PEERS) ? s->recent_peer_count : (FB96_MAX_RECENT_PEERS - 1);
    for (int i = max_move; i > 0; i--) s->recent_peers[i] = s->recent_peers[i - 1];
    memset(&s->recent_peers[0], 0, sizeof(s->recent_peers[0]));
    snprintf(s->recent_peers[0].name, sizeof(s->recent_peers[0].name), "%s", name);
    if (token && token[0]) snprintf(s->recent_peers[0].last_token, sizeof(s->recent_peers[0].last_token), "%s", token);
    if (s->recent_peer_count < FB96_MAX_RECENT_PEERS) s->recent_peer_count++;
}

void fb96_settings_file_path(char* out, size_t cap) {
    char dir[512];
    fb96_app_data_dir(dir, sizeof(dir));
    snprintf(out, cap, "%s\\settings.json", dir);
}

static void json_escape(const char* src, char* dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 2 < cap; i++) {
        if (src[i] == '\\' || src[i] == '"') {
            dst[j++] = '\\';
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

static bool json_find_string(const char* buf, const char* key, char* out, size_t cap) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(buf, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '"') return false;
    p++;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        out[j++] = *p++;
    }
    out[j] = '\0';
    return true;
}

static bool json_find_int(const char* buf, const char* key, int* out) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(buf, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '-' || isdigit((unsigned char)*p)) {
        *out = (int)strtol(p, NULL, 10);
        return true;
    }
    if (strncmp(p, "true", 4) == 0)  { *out = 1; return true; }
    if (strncmp(p, "false", 5) == 0) { *out = 0; return true; }
    return false;
}

static void json_find_int_array(const char* buf, const char* key, int* arr, int count) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(buf, pat);
    if (!p) return;
    p = strchr(p + strlen(pat), '[');
    if (!p) return;
    p++;
    for (int i = 0; i < count && *p; i++) {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (*p == ']' || !*p) break;
        char* endp = NULL;
        long v = strtol(p, &endp, 10);
        if (endp == p) break;
        if (v >= 0 && v < 512) arr[i] = (int)v;
        p = endp;
    }
}

bool fb96_settings_load(Fb96Settings* s) {
    fb96_settings_defaults(s);
    char path[512];
    fb96_settings_file_path(path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) {
        LOG_INFO("Preferencias ainda nao existem (%s); usando padrao.", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 65536) { fclose(f); return false; }
    char* buf = (char*)calloc((size_t)sz + 1u, 1);
    fread(buf, 1, (size_t)sz, f);
    fclose(f);

    json_find_string(buf, "rom_path", s->rom_path, sizeof(s->rom_path));
    json_find_string(buf, "update_manifest_url", s->update_manifest_url, sizeof(s->update_manifest_url));
    json_find_string(buf, "player_nickname", s->player_nickname, sizeof(s->player_nickname));
    int v = 0;
    if (json_find_int(buf, "p2p_default_port", &v) && v >= 1024 && v <= 65535) s->p2p_default_port = v;
    if (json_find_int(buf, "p2p_input_delay", &v) && v >= 0 && v <= 4) s->p2p_input_delay = v;
    if (json_find_int(buf, "resolution_index", &v) && v >= 0 && v <= 3) s->resolution_index = v;
    if (json_find_int(buf, "fullscreen", &v)) s->fullscreen = (v != 0);
    if (json_find_int(buf, "aspect_mode", &v) && v >= 0 && v <= 2) s->aspect_mode = v;
    if (json_find_int(buf, "scale_filter", &v) && v >= 0 && v <= 1) s->scale_filter = v;
    if (json_find_int(buf, "crt_scanlines", &v)) s->crt_scanlines = (v != 0);
    if (json_find_int(buf, "vsync", &v)) s->vsync = (v != 0);
    if (json_find_int(buf, "master_volume", &v) && v >= 0 && v <= 100) s->master_volume = v;
    if (json_find_int(buf, "muted", &v)) s->muted = (v != 0);
    if (json_find_int(buf, "swap_gamepads", &v)) s->swap_gamepads = (v != 0);
    if (json_find_int(buf, "auto_check_updates", &v)) s->auto_check_updates = (v != 0);
    json_find_int_array(buf, "p1_keys", s->p1_keys, FB96_BTN_COUNT);
    json_find_int_array(buf, "p2_keys", s->p2_keys, FB96_BTN_COUNT);
    if (json_find_int(buf, "recent_peer_count", &v) && v >= 0 && v <= FB96_MAX_RECENT_PEERS) {
        s->recent_peer_count = v;
        for (int i = 0; i < s->recent_peer_count; i++) {
            char kn[32], kt[32];
            snprintf(kn, sizeof(kn), "peer_%d_name", i);
            snprintf(kt, sizeof(kt), "peer_%d_token", i);
            json_find_string(buf, kn, s->recent_peers[i].name, sizeof(s->recent_peers[i].name));
            json_find_string(buf, kt, s->recent_peers[i].last_token, sizeof(s->recent_peers[i].last_token));
        }
    }

    free(buf);
    auto_discover_rom(s);
    LOG_INFO("Preferencias carregadas de: %s (res=%d fullscreen=%d vol=%d%%)",
             path, s->resolution_index, s->fullscreen, s->master_volume);
    return true;
}

bool fb96_settings_save(const Fb96Settings* s) {
    char path[512], tmp_path[520];
    fb96_settings_file_path(path, sizeof(path));
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    FILE* f = fopen(tmp_path, "wb");
    if (!f) {
        LOG_ERROR("Falha ao gravar preferencias em: %s", tmp_path);
        return false;
    }

    char rom_esc[1024], url_esc[1024], nick_esc[128];
    json_escape(s->rom_path, rom_esc, sizeof(rom_esc));
    json_escape(s->update_manifest_url, url_esc, sizeof(url_esc));
    json_escape(s->player_nickname, nick_esc, sizeof(nick_esc));

    fprintf(f, "{\n");
    fprintf(f, "  \"rom_path\": \"%s\",\n", rom_esc);
    fprintf(f, "  \"update_manifest_url\": \"%s\",\n", url_esc);
    fprintf(f, "  \"player_nickname\": \"%s\",\n", nick_esc);
    fprintf(f, "  \"p2p_default_port\": %d,\n", s->p2p_default_port);
    fprintf(f, "  \"p2p_input_delay\": %d,\n", s->p2p_input_delay);
    fprintf(f, "  \"resolution_index\": %d,\n", s->resolution_index);
    fprintf(f, "  \"fullscreen\": %s,\n", s->fullscreen ? "true" : "false");
    fprintf(f, "  \"aspect_mode\": %d,\n", s->aspect_mode);
    fprintf(f, "  \"scale_filter\": %d,\n", s->scale_filter);
    fprintf(f, "  \"crt_scanlines\": %s,\n", s->crt_scanlines ? "true" : "false");
    fprintf(f, "  \"vsync\": %s,\n", s->vsync ? "true" : "false");
    fprintf(f, "  \"master_volume\": %d,\n", s->master_volume);
    fprintf(f, "  \"muted\": %s,\n", s->muted ? "true" : "false");
    fprintf(f, "  \"swap_gamepads\": %s,\n", s->swap_gamepads ? "true" : "false");
    fprintf(f, "  \"auto_check_updates\": %s,\n", s->auto_check_updates ? "true" : "false");

    fprintf(f, "  \"p1_keys\": [");
    for (int i = 0; i < FB96_BTN_COUNT; i++) fprintf(f, "%d%s", s->p1_keys[i], (i + 1 < FB96_BTN_COUNT) ? ", " : "");
    fprintf(f, "],\n");

    fprintf(f, "  \"p2_keys\": [");
    for (int i = 0; i < FB96_BTN_COUNT; i++) fprintf(f, "%d%s", s->p2_keys[i], (i + 1 < FB96_BTN_COUNT) ? ", " : "");
    fprintf(f, "],\n");

    fprintf(f, "  \"recent_peer_count\": %d%s\n", s->recent_peer_count, s->recent_peer_count > 0 ? "," : "");
    for (int i = 0; i < s->recent_peer_count; i++) {
        char pn[128], pt[384];
        json_escape(s->recent_peers[i].name, pn, sizeof(pn));
        json_escape(s->recent_peers[i].last_token, pt, sizeof(pt));
        fprintf(f, "  \"peer_%d_name\": \"%s\",\n", i, pn);
        fprintf(f, "  \"peer_%d_token\": \"%s\"%s\n", i, pt, (i + 1 < s->recent_peer_count) ? "," : "");
    }
    fprintf(f, "}\n");
    fclose(f);

    if (!MoveFileExA(tmp_path, path, MOVEFILE_REPLACE_EXISTING)) {
        LOG_ERROR("Falha ao substituir arquivo de preferencias: %s", path);
        return false;
    }
    LOG_INFO("Preferencias salvas em: %s", path);
    return true;
}

bool fb96_pick_rom_dialog(void* hwnd_opt, char* out_path, size_t cap) {
    char file_buf[512] = {0};
    OPENFILENAMEA ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = (HWND)hwnd_opt;
    ofn.lpstrFilter = "ROM Super Nintendo (*.smc;*.sfc)\0*.smc;*.sfc\0Todos os arquivos (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = (DWORD)sizeof(file_buf);
    ofn.lpstrTitle = "Selecione a ROM original: Futebol Brasileiro 96.smc";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        snprintf(out_path, cap, "%s", file_buf);
        LOG_INFO("ROM selecionada pelo usuario: %s", out_path);
        return true;
    }
    return false;
}
