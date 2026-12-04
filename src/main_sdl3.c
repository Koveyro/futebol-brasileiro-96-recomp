#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "snes.h"
#include "ppu.h"
#include "input.h"
#include "fb96/recomp_runtime.h"
#include "fb96/app_log.h"
#include "fb96/app_settings.h"
#include "fb96/app_updater.h"
#include "fb96/app_ui.h"
#include "fb96/netplay_p2p.h"
#include "fb96_recomp_generated.h"

#define SNES_WIDTH  256
#define SNES_HEIGHT 224
#define AUDIO_FREQ  32040
#define SAMPLES_PER_FRAME (AUDIO_FREQ / 60)

/* Minimal 24-bit BMP writer for deterministic headless verification & UI/game regression tests */
static bool write_bmp24_snes(const char* path, const uint8_t* pixel_buf_512x480_bgrx) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    const int w = SNES_WIDTH;
    const int h = SNES_HEIGHT;
    const int row_bytes = w * 3;
    const uint32_t img_size = (uint32_t)(row_bytes * h);
    const uint32_t file_size = 54u + img_size;

    uint8_t hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    memcpy(&hdr[2], &file_size, 4);
    uint32_t data_off = 54u; memcpy(&hdr[10], &data_off, 4);
    uint32_t dib_sz = 40u;   memcpy(&hdr[14], &dib_sz, 4);
    memcpy(&hdr[18], &w, 4);
    memcpy(&hdr[22], &h, 4);
    uint16_t planes = 1;     memcpy(&hdr[26], &planes, 2);
    uint16_t bpp = 24;       memcpy(&hdr[28], &bpp, 2);
    memcpy(&hdr[34], &img_size, 4);
    fwrite(hdr, 1, 54, f);

    uint8_t row[SNES_WIDTH * 3];
    for (int y = h - 1; y >= 0; y--) {
        int src_y = (y + 8) * 2;
        for (int x = 0; x < w; x++) {
            int src_x = x * 2;
            const uint8_t* p = &pixel_buf_512x480_bgrx[(src_y * 512 + src_x) * 4];
            row[x * 3 + 0] = p[0];
            row[x * 3 + 1] = p[1];
            row[x * 3 + 2] = p[2];
        }
        fwrite(row, 1, sizeof(row), f);
    }
    fclose(f);
    return true;
}

static bool save_surface_bmp(SDL_Surface* surf, const char* path) {
    return surf ? SDL_SaveBMP(surf, path) : false;
}

/* SNES Joypad bit positions in LakeSnes snes_setButtonState:
 * 0=B, 1=Y, 2=Select, 3=Start, 4=Up, 5=Down, 6=Left, 7=Right, 8=A, 9=X, 10=L, 11=R */
static void sample_local_players_masks(const Fb96Settings* cfg, SDL_Gamepad* raw_pad1, SDL_Gamepad* raw_pad2,
                                       uint16_t* out_m1, uint16_t* out_m2) {
    int num_keys = 0;
    const bool* keys = SDL_GetKeyboardState(&num_keys);
    SDL_Gamepad* pad1 = cfg->swap_gamepads ? raw_pad2 : raw_pad1;
    SDL_Gamepad* pad2 = cfg->swap_gamepads ? raw_pad1 : raw_pad2;

    bool p1[12] = {0};
    bool p2[12] = {0};
    for (int i = 0; i < 12; i++) {
        int k1 = cfg->p1_keys[i];
        int k2 = cfg->p2_keys[i];
        if (k1 >= 0 && k1 < num_keys) p1[i] = keys[k1];
        if (k2 >= 0 && k2 < num_keys) p2[i] = keys[k2];
    }

    if (pad1) {
        p1[0]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_SOUTH);
        p1[1]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_WEST);
        p1[2]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_BACK);
        p1[3]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_START);
        p1[4]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_DPAD_UP)    || (SDL_GetGamepadAxis(pad1, SDL_GAMEPAD_AXIS_LEFTY) < -12000);
        p1[5]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_DPAD_DOWN)  || (SDL_GetGamepadAxis(pad1, SDL_GAMEPAD_AXIS_LEFTY) >  12000);
        p1[6]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_DPAD_LEFT)  || (SDL_GetGamepadAxis(pad1, SDL_GAMEPAD_AXIS_LEFTX) < -12000);
        p1[7]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || (SDL_GetGamepadAxis(pad1, SDL_GAMEPAD_AXIS_LEFTX) >  12000);
        p1[8]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_EAST);
        p1[9]  |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_NORTH);
        p1[10] |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        p1[11] |= SDL_GetGamepadButton(pad1, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    }
    if (pad2) {
        p2[0]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_SOUTH);
        p2[1]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_WEST);
        p2[2]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_BACK);
        p2[3]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_START);
        p2[4]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_DPAD_UP)    || (SDL_GetGamepadAxis(pad2, SDL_GAMEPAD_AXIS_LEFTY) < -12000);
        p2[5]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_DPAD_DOWN)  || (SDL_GetGamepadAxis(pad2, SDL_GAMEPAD_AXIS_LEFTY) >  12000);
        p2[6]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_DPAD_LEFT)  || (SDL_GetGamepadAxis(pad2, SDL_GAMEPAD_AXIS_LEFTX) < -12000);
        p2[7]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || (SDL_GetGamepadAxis(pad2, SDL_GAMEPAD_AXIS_LEFTX) >  12000);
        p2[8]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_EAST);
        p2[9]  |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_NORTH);
        p2[10] |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        p2[11] |= SDL_GetGamepadButton(pad2, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    }

    uint16_t m1 = 0, m2 = 0;
    for (int i = 0; i < 12; i++) {
        if (p1[i]) m1 |= (uint16_t)(1u << i);
        if (p2[i]) m2 |= (uint16_t)(1u << i);
    }
    if (out_m1) *out_m1 = m1;
    if (out_m2) *out_m2 = m2;
}

static void update_local_players_input(Snes* snes, const Fb96Settings* cfg, SDL_Gamepad* pad1, SDL_Gamepad* pad2) {
    uint16_t m1 = 0, m2 = 0;
    sample_local_players_masks(cfg, pad1, pad2, &m1, &m2);
    for (int i = 0; i < 12; i++) {
        snes_setButtonState(snes, 1, i, (m1 & (1u << i)) != 0);
        snes_setButtonState(snes, 2, i, (m2 & (1u << i)) != 0);
    }
}

static bool ensure_rom_loaded_gui(Snes* snes, Fb96Settings* settings, Fb96UiContext* ui,
                                  bool no_recomp, bool* io_game_loaded) {
    if (*io_game_loaded) return true;
    if (!settings->rom_path[0]) {
        fb96_pick_rom_dialog(NULL, settings->rom_path, sizeof(settings->rom_path));
    }
    if (!settings->rom_path[0]) return false;
    char err_msg[256] = {0};
    if (!fb96_runtime_init(snes, settings->rom_path, err_msg, sizeof(err_msg))) {
        fb96_ui_set_status_banner(ui, err_msg, true);
        LOG_ERROR("Erro ao abrir ROM: %s", err_msg);
        settings->rom_path[0] = '\0';
        return false;
    }
    if (!no_recomp) fb96_register_manifest(g_fb96Manifest, g_fb96ManifestCount);
    fb96_settings_save(settings);
    *io_game_loaded = true;
    return true;
}

static void refresh_gamepads(SDL_Gamepad** pad1, SDL_Gamepad** pad2) {
    if (*pad1 && !SDL_GamepadConnected(*pad1)) { SDL_CloseGamepad(*pad1); *pad1 = NULL; LOG_INFO("Gamepad 1 desconectado."); }
    if (*pad2 && !SDL_GamepadConnected(*pad2)) { SDL_CloseGamepad(*pad2); *pad2 = NULL; LOG_INFO("Gamepad 2 desconectado."); }
    int num_pads = 0;
    SDL_JoystickID* pads = SDL_GetGamepads(&num_pads);
    if (pads) {
        for (int i = 0; i < num_pads; i++) {
            SDL_JoystickID id = pads[i];
            if (*pad1 && SDL_GetGamepadID(*pad1) == id) continue;
            if (*pad2 && SDL_GetGamepadID(*pad2) == id) continue;
            if (!*pad1) {
                *pad1 = SDL_OpenGamepad(id);
                if (*pad1) LOG_INFO("Gamepad 1 conectado: %s", SDL_GetGamepadName(*pad1));
            } else if (!*pad2) {
                *pad2 = SDL_OpenGamepad(id);
                if (*pad2) LOG_INFO("Gamepad 2 conectado: %s", SDL_GetGamepadName(*pad2));
            }
        }
        SDL_free(pads);
    }
}

static SDL_FRect compute_game_viewport(int win_w, int win_h, int aspect_mode) {
    if (aspect_mode == FB96_ASPECT_STRETCH_16_9) {
        SDL_FRect r = { 0.0f, 0.0f, (float)win_w, (float)win_h };
        return r;
    }
    float target_aspect = (aspect_mode == FB96_ASPECT_PIXEL_8_7) ? (256.0f / 224.0f) : (4.0f / 3.0f);
    float avail_w = (float)win_w;
    float avail_h = (float)win_h;
    float dst_w = avail_h * target_aspect;
    float dst_h = avail_h;
    if (dst_w > avail_w) {
        dst_w = avail_w;
        dst_h = avail_w / target_aspect;
    }
    SDL_FRect r = {
        floorf((avail_w - dst_w) * 0.5f),
        floorf((avail_h - dst_h) * 0.5f),
        floorf(dst_w),
        floorf(dst_h)
    };
    return r;
}

static void apply_video_settings(SDL_Window* window, SDL_Renderer* renderer, SDL_Texture* game_tex, const Fb96Settings* s) {
    if (window) {
        SDL_SetWindowFullscreen(window, s->fullscreen);
        if (!s->fullscreen) {
            int rw = 1280, rh = 720;
            fb96_resolution_dims(s->resolution_index, &rw, &rh);
            SDL_SetWindowSize(window, rw, rh);
            SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        }
    }
    if (renderer) {
        SDL_SetRenderVSync(renderer, s->vsync ? 1 : 0);
    }
    if (game_tex) {
        SDL_SetTextureScaleMode(game_tex, s->scale_filter ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    }
}

static void apply_audio_settings(SDL_AudioStream* stream, const Fb96Settings* s) {
    if (!stream) return;
    float gain = s->muted ? 0.0f : ((float)s->master_volume / 100.0f);
    SDL_SetAudioStreamGain(stream, gain);
}

/* Offscreen snapshot helper to verify all desktop & serverless P2P UI screens deterministically */
static int dump_ui_screens_headless(const char* out_dir, const Fb96Settings* cfg) {
    SDL_Surface* surf = SDL_CreateSurface(1280, 720, SDL_PIXELFORMAT_RGBA32);
    if (!surf) return 1;
    SDL_Renderer* sw = SDL_CreateSoftwareRenderer(surf);
    if (!sw) { SDL_DestroySurface(surf); return 1; }
    Fb96UiContext* ui = fb96_ui_create(sw);
    Fb96P2PSession* p2p = fb96_p2p_create();
    if (p2p) {
        fb96_p2p_host_room(p2p, cfg->player_nickname, 0, cfg->p2p_input_delay,
                           "1ba757806c40daa996e93649e6e25f0e8b772566713771ece132620986521c7a", false);
        Fb96P2PStatus hst;
        fb96_p2p_get_status(p2p, &hst);
        fb96_ui_set_token_input(ui, hst.local_token);
    }
    const struct { Fb96UiScreen sc; bool loaded; const char* file; } list[] = {
        { FB96_UI_HOME,       false, "ui_01_home.bmp" },
        { FB96_UI_CONTROLS,   false, "ui_02_controls.bmp" },
        { FB96_UI_VIDEO,      false, "ui_03_video.bmp" },
        { FB96_UI_AUDIO,      false, "ui_04_audio.bmp" },
        { FB96_UI_UPDATER,    false, "ui_05_updater.bmp" },
        { FB96_UI_HOME,       true,  "ui_06_pause_overlay.bmp" },
        { FB96_UI_P2P_HOME,   false, "ui_07_p2p_hub.bmp" },
        { FB96_UI_P2P_HOST,   false, "ui_08_p2p_host_token.bmp" },
        { FB96_UI_P2P_JOIN,   false, "ui_09_p2p_join_token.bmp" },
        { FB96_UI_P2P_ROOMS,  false, "ui_10_p2p_rooms.bmp" },
        { FB96_UI_P2P_LOBBY,  false, "ui_11_p2p_lobby.bmp" },
        { FB96_UI_P2P_RESULT, false, "ui_12_p2p_result.bmp" }
    };
    CreateDirectoryA(out_dir, NULL);
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        SDL_SetRenderDrawColor(sw, 18, 56, 28, 255);
        SDL_RenderClear(sw);
        fb96_ui_set_screen(ui, list[i].sc);
        fb96_ui_render(ui, sw, 1280, 720, cfg, list[i].loaded, true, true, 0x0180u, 0x0009u, p2p);
        SDL_RenderPresent(sw);
        char path[512];
        snprintf(path, sizeof(path), "%s\\%s", out_dir, list[i].file);
        save_surface_bmp(surf, path);
    }
    if (p2p) fb96_p2p_destroy(p2p);
    fb96_ui_destroy(ui);
    SDL_DestroyRenderer(sw);
    SDL_DestroySurface(surf);
    return 0;
}

int main(int argc, char* argv[]) {
    const char* cli_rom_path = NULL;
    const char* dump_ui_dir = NULL;
    const char* cli_manifest_url = NULL;
    bool headless = false;
    bool direct_play = false;
    bool lockstep = false;
    bool no_recomp = false;
    int lockstep_max = 20;
    int lockstep_from = 0;
    const char* trace_out = NULL;
    int max_frames = 0;
    const char* dump_bmp = NULL;
    const char* dump_at = NULL;
    const char* script_str = NULL;
    int auto_press_start_frame = -1;
    int auto_press_start2_frame = -1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--rom") == 0 && i + 1 < argc) cli_rom_path = argv[++i];
        else if (strcmp(argv[i], "--dump-ui-screens") == 0 && i + 1 < argc) dump_ui_dir = argv[++i];
        else if (strcmp(argv[i], "--update-manifest") == 0 && i + 1 < argc) cli_manifest_url = argv[++i];
        else if (strcmp(argv[i], "--direct-play") == 0) direct_play = true;
        else if (strcmp(argv[i], "--headless") == 0) headless = true;
        else if (strcmp(argv[i], "--validate-lockstep") == 0) lockstep = true;
        else if (strcmp(argv[i], "--no-recomp") == 0) no_recomp = true;
        else if (strcmp(argv[i], "--lockstep-max") == 0 && i + 1 < argc) lockstep_max = atoi(argv[++i]);
        else if (strcmp(argv[i], "--lockstep-from") == 0 && i + 1 < argc) lockstep_from = atoi(argv[++i]);
        else if (strcmp(argv[i], "--trace-out") == 0 && i + 1 < argc) trace_out = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) max_frames = atoi(argv[++i]);
        else if (strcmp(argv[i], "--dump-bmp") == 0 && i + 1 < argc) dump_bmp = argv[++i];
        else if (strcmp(argv[i], "--dump-at") == 0 && i + 1 < argc) dump_at = argv[++i];
        else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) script_str = argv[++i];
        else if (strcmp(argv[i], "--press-start-at") == 0 && i + 1 < argc) auto_press_start_frame = atoi(argv[++i]);
        else if (strcmp(argv[i], "--press-start2-at") == 0 && i + 1 < argc) auto_press_start2_frame = atoi(argv[++i]);
    }

    /* When built as a native Windows GUI app (-mwindows), attach to parent console ONLY when
     * invoked from a terminal without redirected pipes, so Explorer double-click opens 0 terminals! */
    if (headless || lockstep || dump_ui_dir || trace_out) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!hOut || hOut == INVALID_HANDLE_VALUE) {
            if (AttachConsole(ATTACH_PARENT_PROCESS)) {
                freopen("CONOUT$", "w", stdout);
                freopen("CONOUT$", "w", stderr);
            }
        }
    }

    fb96_log_init(headless);
    Fb96Settings settings;
    fb96_settings_load(&settings);
    if (cli_rom_path && cli_rom_path[0]) {
        snprintf(settings.rom_path, sizeof(settings.rom_path), "%s", cli_rom_path);
    }
    if (cli_manifest_url && cli_manifest_url[0]) {
        snprintf(settings.update_manifest_url, sizeof(settings.update_manifest_url), "%s", cli_manifest_url);
    }
    fb96_updater_init();
    if (settings.auto_check_updates && !headless) {
        fb96_updater_check_async(settings.update_manifest_url);
    }

    if (dump_ui_dir) {
        int rc = dump_ui_screens_headless(dump_ui_dir, &settings);
        fb96_log_shutdown();
        return rc;
    }

    Snes* snes = snes_init();
    if (!snes) {
        LOG_ERROR("Falha ao inicializar camada de hardware SNES.");
        fb96_log_shutdown();
        return 1;
    }

    bool game_loaded = false;
    char err_msg[256] = {0};

    if (headless) {
        const char* rp = settings.rom_path[0] ? settings.rom_path : "Futebol Brasileiro 96.smc";
        if (!fb96_runtime_init(snes, rp, err_msg, sizeof(err_msg))) {
            fprintf(stderr, "[ERRO] %s\n", err_msg);
            snes_free(snes);
            fb96_log_shutdown();
            return 1;
        }
        game_loaded = true;
    } else if (direct_play && settings.rom_path[0]) {
        if (fb96_runtime_init(snes, settings.rom_path, err_msg, sizeof(err_msg))) {
            game_loaded = true;
            LOG_INFO("Jogo inicializado em modo direto: %s", settings.rom_path);
        } else {
            LOG_WARN("Falha ao carregar ROM inicial (%s): %s", settings.rom_path, err_msg);
        }
    }

    snes_setPixelFormat(snes, 0);
    if (!no_recomp) {
        fb96_register_manifest(g_fb96Manifest, g_fb96ManifestCount);
    }
    if (trace_out) fb96_enable_trace();
    fb96_set_lockstep_start_frame((uint64_t)lockstep_from);
    fb96_set_lockstep_validation(lockstep, (uint32_t)lockstep_max);

    static uint8_t pixel_buf[512 * 480 * 4];
    static int16_t audio_buf[SAMPLES_PER_FRAME * 2];

    SDL_Window* window = NULL;
    SDL_Renderer* renderer = NULL;
    SDL_Texture* texture = NULL;
    SDL_AudioStream* audio_stream = NULL;
    SDL_Gamepad* pad1 = NULL;
    SDL_Gamepad* pad2 = NULL;
    Fb96UiContext* ui = NULL;
    Fb96P2PSession* p2p = NULL;
    bool p2p_match_active = false;

    if (!headless) {
        p2p = fb96_p2p_create();
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
            LOG_ERROR("SDL_Init falhou: %s", SDL_GetError());
            snes_free(snes);
            fb96_log_shutdown();
            return 1;
        }

        int init_w = 1280, init_h = 720;
        fb96_resolution_dims(settings.resolution_index, &init_w, &init_h);
        SDL_WindowFlags wflags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
        if (settings.fullscreen) wflags |= SDL_WINDOW_FULLSCREEN;

        window = SDL_CreateWindow("Futebol Brasileiro '96 — Aplicativo Nativo Windows x64",
                                  init_w, init_h, wflags);
        renderer = SDL_CreateRenderer(window, NULL);
        if (!window || !renderer) {
            LOG_ERROR("Falha ao criar janela/renderer SDL3: %s", SDL_GetError());
            snes_free(snes);
            SDL_Quit();
            fb96_log_shutdown();
            return 1;
        }
        LOG_INFO("Renderer SDL3 ativo: %s (%dx%d)", SDL_GetRendererName(renderer), init_w, init_h);

        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRX32, SDL_TEXTUREACCESS_STREAMING, 512, 448);
        apply_video_settings(window, renderer, texture, &settings);

        SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, AUDIO_FREQ };
        audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (audio_stream) {
            apply_audio_settings(audio_stream, &settings);
            SDL_ResumeAudioStreamDevice(audio_stream);
            LOG_INFO("Dispositivo de audio aberto em %d Hz estereo (volume=%d%%).", AUDIO_FREQ, settings.master_volume);
        } else {
            LOG_WARN("Nao foi possivel abrir dispositivo de audio SDL3: %s", SDL_GetError());
        }

        refresh_gamepads(&pad1, &pad2);
        ui = fb96_ui_create(renderer);
        fb96_ui_set_screen(ui, (direct_play && game_loaded) ? FB96_UI_NONE : FB96_UI_HOME);
    }

    if (headless) {
        printf("[FB96 Port] %d funcoes 65816 recompiladas em C ativas | Modo=Headless | Lockstep=%s\n",
               (int)g_fb96ManifestCount, lockstep ? "ON" : "OFF");
    }

    bool running = true;
    const uint64_t perf_freq = headless ? 1 : SDL_GetPerformanceFrequency();
    const double frame_dt = 1.0 / 60.0988;

    while (running) {
        uint64_t t0 = headless ? 0 : SDL_GetPerformanceCounter();

        if (!headless) {
            bool ui_open = (fb96_ui_get_screen(ui) != FB96_UI_NONE);
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) {
                    running = false;
                } else if (ev.type == SDL_EVENT_GAMEPAD_ADDED || ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
                    refresh_gamepads(&pad1, &pad2);
                } else if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.scancode == SDL_SCANCODE_F11) {
                    settings.fullscreen = !settings.fullscreen;
                    fb96_settings_save(&settings);
                    apply_video_settings(window, renderer, texture, &settings);
                } else if (!ui_open && ev.type == SDL_EVENT_KEY_DOWN &&
                           (ev.key.scancode == SDL_SCANCODE_ESCAPE || ev.key.scancode == SDL_SCANCODE_F10)) {
                    fb96_ui_set_screen(ui, FB96_UI_HOME);
                    ui_open = true;
                } else if (!ui_open && !p2p_match_active && ev.type == SDL_EVENT_KEY_DOWN && ev.key.scancode == SDL_SCANCODE_F5) {
                    if (game_loaded) {
                        snes_reset(snes, false);
                        LOG_INFO("Console reiniciado pelo usuario (F5).");
                    }
                } else if (ui_open) {
                    Fb96UiAction act = fb96_ui_handle_event(ui, &ev, &settings, game_loaded, p2p);
                    if (act == FB96_ACT_START_OR_RESUME_GAME) {
                        if (ensure_rom_loaded_gui(snes, &settings, ui, no_recomp, &game_loaded)) {
                            fb96_ui_set_screen(ui, FB96_UI_NONE);
                            ui_open = false;
                            LOG_INFO("Partida local iniciada/retomada com ROM: %s", settings.rom_path);
                        }
                    } else if (act == FB96_ACT_P2P_HOST_CREATE) {
                        if (ensure_rom_loaded_gui(snes, &settings, ui, no_recomp, &game_loaded)) {
                            game_loaded = false; /* Keep menu in pre-match state until Lobby starts */
                            if (fb96_p2p_host_room(p2p, settings.player_nickname, (uint16_t)settings.p2p_default_port,
                                                   settings.p2p_input_delay, fb96_runtime_rom_sha256(), true)) {
                                Fb96P2PStatus pst;
                                fb96_p2p_get_status(p2p, &pst);
                                fb96_clipboard_copy_text(pst.local_token);
                                fb96_ui_set_screen(ui, FB96_UI_P2P_HOST);
                                fb96_ui_set_status_banner(ui, "Sala P2P criada e Token ja copiado! Envie ao seu amigo.", false);
                            } else {
                                Fb96P2PStatus pst;
                                fb96_p2p_get_status(p2p, &pst);
                                fb96_ui_set_status_banner(ui, pst.status_msg, true);
                            }
                        }
                    } else if (act == FB96_ACT_P2P_HOST_PUNCH_GUEST) {
                        if (fb96_p2p_host_connect_guest_token(p2p, fb96_ui_get_token_input(ui))) {
                            fb96_ui_set_screen(ui, FB96_UI_P2P_LOBBY);
                            fb96_ui_set_status_banner(ui, "Hole-Punching UDP simultaneo ativado rumo ao convidado!", false);
                        } else {
                            fb96_ui_set_status_banner(ui, "Token do convidado invalido!", true);
                        }
                    } else if (act == FB96_ACT_P2P_JOIN_CONNECT) {
                        if (ensure_rom_loaded_gui(snes, &settings, ui, no_recomp, &game_loaded)) {
                            game_loaded = false;
                            const char* tok = fb96_ui_get_token_input(ui);
                            if (fb96_p2p_join_room(p2p, settings.player_nickname, tok, 0,
                                                   settings.p2p_input_delay, fb96_runtime_rom_sha256(), true)) {
                                fb96_ui_set_screen(ui, FB96_UI_P2P_LOBBY);
                                fb96_ui_set_status_banner(ui, "Conectando diretamente ao Host P2P...", false);
                            } else {
                                Fb96P2PStatus pst;
                                fb96_p2p_get_status(p2p, &pst);
                                fb96_ui_set_status_banner(ui, pst.status_msg, true);
                            }
                        }
                    } else if (act == FB96_ACT_P2P_TOGGLE_READY) {
                        Fb96P2PStatus pst;
                        fb96_p2p_get_status(p2p, &pst);
                        fb96_p2p_set_ready(p2p, !pst.local_ready);
                    } else if (act == FB96_ACT_P2P_LEAVE) {
                        fb96_p2p_leave(p2p, NULL);
                        p2p_match_active = false;
                        game_loaded = false;
                        fb96_ui_set_screen(ui, FB96_UI_P2P_HOME);
                    } else if (act == FB96_ACT_P2P_RETURN_LOBBY) {
                        p2p_match_active = false;
                        game_loaded = false;
                        if (fb96_p2p_return_to_lobby(p2p)) {
                            fb96_ui_set_screen(ui, FB96_UI_P2P_LOBBY);
                            fb96_ui_set_status_banner(ui, "De volta a Sala de Lobby! Marque PRONTO para jogar novamente.", false);
                        } else {
                            fb96_ui_set_screen(ui, FB96_UI_P2P_HOME);
                        }
                    } else if (act == FB96_ACT_END_MATCH) {
                        if (p2p_match_active) {
                            fb96_p2p_forfeit_match(p2p);
                            p2p_match_active = false;
                            game_loaded = false;
                            if (audio_stream) SDL_ClearAudioStream(audio_stream);
                            fb96_ui_set_screen(ui, FB96_UI_P2P_RESULT);
                        } else {
                            game_loaded = false;
                            if (audio_stream) SDL_ClearAudioStream(audio_stream);
                            fb96_ui_set_screen(ui, FB96_UI_HOME);
                            fb96_ui_set_status_banner(ui, "Partida encerrada. Pronto para iniciar novo jogo!", false);
                            LOG_INFO("Partida encerrada pelo usuario (retorno a tela inicial).");
                        }
                    } else if (act == FB96_ACT_RESTART_GAME) {
                        if (game_loaded && !p2p_match_active) {
                            snes_reset(snes, false);
                            fb96_ui_set_screen(ui, FB96_UI_NONE);
                            ui_open = false;
                            LOG_INFO("Jogo reiniciado pelo menu.");
                        }
                    } else if (act == FB96_ACT_PICK_ROM) {
                        char picked[512] = {0};
                        if (fb96_pick_rom_dialog(NULL, picked, sizeof(picked))) {
                            snprintf(settings.rom_path, sizeof(settings.rom_path), "%s", picked);
                            fb96_settings_save(&settings);
                            if (fb96_runtime_init(snes, settings.rom_path, err_msg, sizeof(err_msg))) {
                                if (!no_recomp) fb96_register_manifest(g_fb96Manifest, g_fb96ManifestCount);
                                fb96_ui_set_status_banner(ui, "ROM validada e pronta!", false);
                            } else {
                                game_loaded = false;
                                fb96_ui_set_status_banner(ui, err_msg, true);
                            }
                        }
                    } else if (act == FB96_ACT_APPLY_VIDEO) {
                        apply_video_settings(window, renderer, texture, &settings);
                    } else if (act == FB96_ACT_APPLY_AUDIO) {
                        apply_audio_settings(audio_stream, &settings);
                    } else if (act == FB96_ACT_QUIT_APP) {
                        running = false;
                    }
                }
            }

            /* Tick Serverless P2P Lobby when waiting in Host / Lobby / Result screens */
            Fb96UiScreen cur_sc = fb96_ui_get_screen(ui);
            if (p2p && cur_sc == FB96_UI_P2P_RESULT) {
                /* Keep UDP hole-punch & CGNAT tunnel warm while player views the W.O. result screen! */
                (void)fb96_p2p_lobby_tick(p2p);
            } else if (p2p && (cur_sc == FB96_UI_P2P_HOST || cur_sc == FB96_UI_P2P_LOBBY)) {
                bool match_start = fb96_p2p_lobby_tick(p2p);
                Fb96P2PStatus pst;
                fb96_p2p_get_status(p2p, &pst);
                if (cur_sc == FB96_UI_P2P_HOST && pst.peer_connected) {
                    /* Automatically transition Host into the connected Lobby view when Guest arrives! */
                    fb96_ui_set_screen(ui, FB96_UI_P2P_LOBBY);
                }
                if (pst.peer_connected && pst.remote_name[0]) {
                    fb96_settings_add_recent_peer(&settings, pst.remote_name,
                                                  pst.is_host ? "" : pst.room_token);
                }
                if (match_start) {
                    fb96_settings_save(&settings);
                    if (ensure_rom_loaded_gui(snes, &settings, ui, no_recomp, &game_loaded)) {
                        if (audio_stream) SDL_ClearAudioStream(audio_stream);
                        fb96_p2p_begin_match(p2p, snes);
                        p2p_match_active = true;
                        game_loaded = true;
                        fb96_ui_set_screen(ui, FB96_UI_NONE);
                    }
                } else if (pst.state == FB96_P2P_FINISHED || pst.state == FB96_P2P_ERROR) {
                    fb96_ui_set_status_banner(ui, pst.status_msg, pst.state == FB96_P2P_ERROR);
                    fb96_ui_set_screen(ui, FB96_UI_P2P_HOME);
                }
            }

            ui_open = (fb96_ui_get_screen(ui) != FB96_UI_NONE);
            int win_w = 1280, win_h = 720;
            SDL_GetCurrentRenderOutputSize(renderer, &win_w, &win_h);

            if (p2p_match_active && game_loaded) {
                /* Only read local keyboard/gamepad when THIS window has keyboard focus!
                 * Prevents pressing keys in Window 1 / VM from controlling the unfocused window too,
                 * while keeping P2P packets flowing smoothly in the background. */
                bool has_focus = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
                uint16_t m1 = 0, m2 = 0;
                if (has_focus && !ui_open) {
                    sample_local_players_masks(&settings, pad1, pad2, &m1, &m2);
                }
                uint16_t my_mask = (has_focus && !ui_open) ? m1 : 0u;
                Fb96P2PStatus pre_st, post_st;
                fb96_p2p_get_status(p2p, &pre_st);
                if (fb96_p2p_step_match_frame(p2p, snes, my_mask)) {
                    fb96_p2p_get_status(p2p, &post_st);
                    if (post_st.match_frame > pre_st.match_frame) {
                        snes_setPixels(snes, pixel_buf);
                        snes_setSamples(snes, audio_buf, SAMPLES_PER_FRAME);
                        g_fb96Stats.frames_rendered += (post_st.match_frame - pre_st.match_frame);
                        SDL_UpdateTexture(texture, NULL, pixel_buf + (16 * 512 * 4), 512 * 4);
                        if (audio_stream && SDL_GetAudioStreamQueued(audio_stream) < SAMPLES_PER_FRAME * 4 * 6) {
                            SDL_PutAudioStreamData(audio_stream, audio_buf, sizeof(audio_buf));
                        }
                    }
                } else {
                    p2p_match_active = false;
                    game_loaded = false;
                    if (audio_stream) SDL_ClearAudioStream(audio_stream);
                    fb96_ui_set_screen(ui, FB96_UI_P2P_RESULT);
                    ui_open = true;
                }
            } else if (game_loaded && !ui_open) {
                update_local_players_input(snes, &settings, pad1, pad2);
                snes_runFrame(snes);
                snes_setPixels(snes, pixel_buf);
                snes_setSamples(snes, audio_buf, SAMPLES_PER_FRAME);
                g_fb96Stats.frames_rendered++;

                SDL_UpdateTexture(texture, NULL, pixel_buf + (16 * 512 * 4), 512 * 4);
                if (audio_stream && SDL_GetAudioStreamQueued(audio_stream) < SAMPLES_PER_FRAME * 4 * 6) {
                    SDL_PutAudioStreamData(audio_stream, audio_buf, sizeof(audio_buf));
                }
            }

            SDL_SetRenderDrawColor(renderer, 6, 10, 18, 255);
            SDL_RenderClear(renderer);

            if (game_loaded) {
                SDL_FRect dst = compute_game_viewport(win_w, win_h, settings.aspect_mode);
                SDL_RenderTexture(renderer, texture, NULL, &dst);
                if (settings.crt_scanlines) {
                    fb96_ui_render_scanlines(renderer, &dst);
                }
                if (p2p_match_active && !ui_open) {
                    Fb96P2PStatus pst;
                    fb96_p2p_get_status(p2p, &pst);
                    fb96_ui_render_netplay_hud(ui, renderer, win_w, &pst);
                }
            }

            if (ui_open) {
                uint16_t live_m1 = 0, live_m2 = 0;
                sample_local_players_masks(&settings, pad1, pad2, &live_m1, &live_m2);
                SDL_Gamepad* eff_p1 = settings.swap_gamepads ? pad2 : pad1;
                SDL_Gamepad* eff_p2 = settings.swap_gamepads ? pad1 : pad2;
                fb96_ui_render(ui, renderer, win_w, win_h, &settings, game_loaded,
                               eff_p1 != NULL, eff_p2 != NULL, live_m1, live_m2, p2p);
            }

            SDL_RenderPresent(renderer);

            /* Always enforce the 60.0988 Hz cap! Even when VSync is ON, 120Hz/144Hz/165Hz monitors
             * or unfocused Direct3D11 windows would otherwise run >2x faster than a 60Hz/VM peer! */
            uint64_t t1 = SDL_GetPerformanceCounter();
            double elapsed = (double)(t1 - t0) / (double)perf_freq;
            if (elapsed < frame_dt) {
                uint32_t sleep_ms = (uint32_t)((frame_dt - elapsed) * 1000.0);
                if (sleep_ms > 1u) SDL_Delay(sleep_ms - 1u);
                while (((double)(SDL_GetPerformanceCounter() - t0) / (double)perf_freq) < frame_dt) {
                    /* sub-ms precision spin */
                }
            }
        } else {
            /* Deterministic Headless Mode for CLI / CTest / Lockstep (supports P1 & P2 via e.g. 2200:2R,2300:2A) */
            int f = (int)g_fb96Stats.frames_rendered;
            for (int b = 0; b < 12; b++) {
                snes_setButtonState(snes, 1, b, false);
                snes_setButtonState(snes, 2, b, false);
            }
            if (auto_press_start_frame > 0 && f >= auto_press_start_frame && f < auto_press_start_frame + 6)
                snes_setButtonState(snes, 1, 3, true);
            if (auto_press_start2_frame > 0 && f >= auto_press_start2_frame && f < auto_press_start2_frame + 6)
                snes_setButtonState(snes, 1, 3, true);
            if (script_str) {
                const char* p = script_str;
                while (*p) {
                    long sf = strtol(p, (char**)&p, 10);
                    if (*p == ':') {
                        p++;
                        int port = 1;
                        if (*p == '2') { port = 2; p++; }
                        else if (*p == '1') { port = 1; p++; }
                        char btn_c = *p ? *p++ : 0;
                        int btn = -1;
                        if (btn_c == 'S') btn = 3;
                        else if (btn_c == 'B') btn = 0;
                        else if (btn_c == 'A') btn = 8;
                        else if (btn_c == 'R') btn = 7;
                        else if (btn_c == 'L') btn = 6;
                        else if (btn_c == 'D') btn = 5;
                        else if (btn_c == 'U') btn = 4;
                        else if (btn_c == 'Y') btn = 1;
                        else if (btn_c == 'X') btn = 9;
                        else if (btn_c == 'Q') btn = 10;
                        else if (btn_c == 'W') btn = 11;
                        else if (btn_c == 'E') btn = 2;
                        if (btn >= 0 && f >= sf && f < sf + 8) {
                            snes_setButtonState(snes, port, btn, true);
                        }
                    }
                    while (*p && *p != ',') p++;
                    if (*p == ',') p++;
                }
            }

            snes_runFrame(snes);
            snes_setPixels(snes, pixel_buf);
            snes_setSamples(snes, audio_buf, SAMPLES_PER_FRAME);
            g_fb96Stats.frames_rendered++;

            if (dump_at) {
                const char* q = dump_at;
                while (*q) {
                    long df = strtol(q, (char**)&q, 10);
                    if (*q == ':') {
                        q++;
                        const char* start = q;
                        while (*q && *q != ';') q++;
                        if (df == (long)g_fb96Stats.frames_rendered && q > start) {
                            char path_buf[512] = {0};
                            size_t plen = (size_t)(q - start);
                            if (plen >= sizeof(path_buf)) plen = sizeof(path_buf) - 1;
                            memcpy(path_buf, start, plen);
                            if (write_bmp24_snes(path_buf, pixel_buf)) {
                                printf("[FB96 Port] Snapshot frame %ld salvo em: %s\n", df, path_buf);
                            }
                        }
                    }
                    while (*q && *q != ';') q++;
                    if (*q == ';') q++;
                }
            }
            if (max_frames > 0 && (int)g_fb96Stats.frames_rendered >= max_frames) {
                running = false;
            }
        }
    }

    if (dump_bmp) {
        if (write_bmp24_snes(dump_bmp, pixel_buf)) {
            printf("[FB96 Port] Framebuffer salvo em: %s\n", dump_bmp);
        }
    }

    if (trace_out) fb96_write_trace(trace_out);
    if (headless || g_fb96Stats.frames_rendered > 0) {
        double nat_all = (double)g_fb96Stats.native_insns;
        double nat_idle = (double)g_fb96Stats.native_idle_insns;
        double nat_logic = nat_all - nat_idle;
        double itp = (double)g_fb96Stats.interp_insns;
        double tot_cov = (nat_all + itp) > 0.0 ? 100.0 * nat_all / (nat_all + itp) : 0.0;
        double log_cov = (nat_logic + itp) > 0.0 ? 100.0 * nat_logic / (nat_logic + itp) : 0.0;
        LOG_INFO("Sessao encerrada: Frames=%llu | C-Calls=%llu | Cobertura Total=%.2f%% | Logica=%.2f%%",
                 (unsigned long long)g_fb96Stats.frames_rendered,
                 (unsigned long long)g_fb96Stats.native_calls, tot_cov, log_cov);
        if (headless) {
            printf("[FB96 Telemetry] Frames=%llu | Native calls=%llu | Native insns=%llu (logic=%llu, idle=%llu) | Interpreted insns=%llu | Total coverage=%.2f%% | Logic coverage=%.2f%%\n",
                   (unsigned long long)g_fb96Stats.frames_rendered,
                   (unsigned long long)g_fb96Stats.native_calls,
                   (unsigned long long)g_fb96Stats.native_insns,
                   (unsigned long long)(g_fb96Stats.native_insns - g_fb96Stats.native_idle_insns),
                   (unsigned long long)g_fb96Stats.native_idle_insns,
                   (unsigned long long)g_fb96Stats.interp_insns,
                   tot_cov, log_cov);
            printf("[FB96 Lockstep] Checked=%llu Passed=%llu Failed=%llu Skipped(interrupt)=%llu\n",
                   (unsigned long long)g_fb96Stats.lockstep_checked, (unsigned long long)g_fb96Stats.lockstep_passed,
                   (unsigned long long)g_fb96Stats.lockstep_failed, (unsigned long long)g_fb96Stats.lockstep_skipped);
            fb96_dump_interp_hotspots(15);
        }
    }

    int exit_code = (lockstep && g_fb96Stats.lockstep_failed > 0) ? 2 : 0;

    if (!headless) {
        if (p2p) fb96_p2p_destroy(p2p);
        if (ui) fb96_ui_destroy(ui);
        if (pad1) SDL_CloseGamepad(pad1);
        if (pad2) SDL_CloseGamepad(pad2);
        if (audio_stream) SDL_DestroyAudioStream(audio_stream);
        if (texture) SDL_DestroyTexture(texture);
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
    }
    snes_free(snes);
    fb96_log_shutdown();
    return exit_code;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hInst; (void)hPrev; (void)lpCmd; (void)nShow;
    return main(__argc, __argv);
}
