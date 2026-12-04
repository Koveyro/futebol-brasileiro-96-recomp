/*
 * test_desktop_app.c - Automated tests for Fase 6 Desktop Application modules:
 *  1. Diagnostic logger initialization & file output (%APPDATA%\FutebolBrasileiro96\logs\fb96.log)
 *  2. Preferences JSON save + reload persistence (resolution, fullscreen, aspect, audio, 1P/2P keys)
 *  3. Application Updater semantic versioning & manifest verification (up-to-date & update-available)
 */
#undef NDEBUG
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include <SDL3/SDL.h>
#include "fb96/app_log.h"
#include "fb96/app_settings.h"
#include "fb96/app_updater.h"

int main(void) {
    /* Isolate test APPDATA inside build directory so user preferences are never overwritten by CTest */
    _putenv("APPDATA=.\\test_appdata_isolated");
    CreateDirectoryA(".\\test_appdata_isolated", NULL);

    /* 1. Diagnostic Logger */
    assert(fb96_log_init(false));
    LOG_INFO("Teste automatizado de diagnostico Fase 6");
    char log_path[512] = {0};
    fb96_log_file_path(log_path, sizeof(log_path));
    FILE* lf = fopen(log_path, "rb");
    assert(lf != NULL);
    fseek(lf, 0, SEEK_END);
    long log_sz = ftell(lf);
    fclose(lf);
    assert(log_sz > 120);
    printf("[PASS] Desktop Test 1: Diagnostic log created & populated (%ld bytes at %s)\n", log_sz, log_path);

    /* 2. Preferences JSON Save & Load Round-Trip (create >=32KB dummy ROM path so file_exists_nonempty passes) */
    const char* dummy_rom = ".\\test_appdata_isolated\\mock_rom.smc";
    {
        FILE* rf = fopen(dummy_rom, "wb");
        static uint8_t z[40960];
        fwrite(z, 1, sizeof(z), rf);
        fclose(rf);
    }
    Fb96Settings s1, s2;
    fb96_settings_defaults(&s1);
    snprintf(s1.rom_path, sizeof(s1.rom_path), "%s", dummy_rom);
    s1.resolution_index = 3; /* 1920x1080 */
    s1.fullscreen = true;
    s1.aspect_mode = FB96_ASPECT_PIXEL_8_7;
    s1.scale_filter = 1;
    s1.crt_scanlines = false;
    s1.vsync = false;
    s1.master_volume = 65;
    s1.muted = true;
    s1.p1_keys[0] = SDL_SCANCODE_SPACE;
    s1.p2_keys[8] = SDL_SCANCODE_KP_1;
    assert(fb96_settings_save(&s1));

    assert(fb96_settings_load(&s2));
    assert(strcmp(s2.rom_path, dummy_rom) == 0);
    assert(s2.resolution_index == 3 && s2.fullscreen == true);
    assert(s2.aspect_mode == FB96_ASPECT_PIXEL_8_7 && s2.scale_filter == 1);
    assert(s2.crt_scanlines == false && s2.vsync == false);
    assert(s2.master_volume == 65 && s2.muted == true);
    assert(s2.p1_keys[0] == SDL_SCANCODE_SPACE && s2.p2_keys[8] == SDL_SCANCODE_KP_1);
    printf("[PASS] Desktop Test 2: Preferences JSON save/load round-trip (video, audio, 1P/2P controls)\n");

    /* 3. Application Updater SemVer + Local Manifest Parsing */
    assert(fb96_semver_compare("0.4.0", "0.4.0") == 0);
    assert(fb96_semver_compare("0.4.0", "0.5.0") < 0);
    assert(fb96_semver_compare("1.0.0", "0.9.9") > 0);

    const char* mock_manifest_cur = ".\\test_appdata_isolated\\manifest_cur.json";
    FILE* mf = fopen(mock_manifest_cur, "wb");
    fprintf(mf, "{ \"version\": \"%s\", \"notes\": \"Atual\" }\n", FB96_APP_VERSION);
    fclose(mf);

    Fb96UpdateStatus st;
    fb96_updater_init();
    assert(fb96_updater_check_sync(mock_manifest_cur, &st));
    assert(st.state == FB96_UPD_UP_TO_DATE);

    const char* mock_manifest_new = ".\\test_appdata_isolated\\manifest_new.json";
    mf = fopen(mock_manifest_new, "wb");
    fprintf(mf, "{ \"version\": \"1.2.0\", \"notes\": \"Atualizacao Futura\", \"download_url\": \"https://example.invalid/setup.exe\" }\n");
    fclose(mf);

    assert(fb96_updater_check_sync(mock_manifest_new, &st));
    assert(st.state == FB96_UPD_AVAILABLE && strcmp(st.latest_version, "1.2.0") == 0);
    printf("[PASS] Desktop Test 3: App Updater SemVer & manifest check (UP_TO_DATE + AVAILABLE v1.2.0)\n");

    fb96_log_shutdown();
    printf("\n=== DESKTOP APPLICATION SUITE: 3/3 PASSED ===\n");
    return 0;
}
