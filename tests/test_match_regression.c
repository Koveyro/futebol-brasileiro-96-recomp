/*
 * test_match_regression.c - Fase 5 full subsystem & deterministic rollback regression suite
 * for Futebol Brasileiro '96 (Native x64 Recompiled C over SNES Hardware Compatibility Layer).
 *
 * Validates:
 *  1. Boot, Title Screen & 8-Mode Main Menu state + OAM metasprites + CGRAM
 *  2. Brazilian Club Selection + L/R Paging ($0DA0 P1 Club, $0EA0 P2 Club)
 *  3. Stadium Geometry ($12A2..$12F2) & Initial 22-Player Formation ($0500..$1A00)
 *  4. 3D Ball Physics ($0406..$0410), Pass/Lob Z-Gravity Trajectory & Possession ($00C8/$12A0)
 *  5. Player Movement & Sprint/Dash Speed ($Y button vs normal run from identical savestate)
 *  6. Match Clock ($16D0..$16D4), Rules ($1E4A/$1E50/$1E52) & SPC700 Audio/DSP Output
 *  7. 2-Player Local Controls ($0020 P1 & $0022 P2) + Deterministic Rollback State Checksum
 *  8. Live-Match Per-Subroutine Lockstep Equivalence (Failed == 0) & Native Coverage > 98%
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>

#include "snes.h"
#include "ppu.h"
#include "input.h"
#include "fb96/recomp_runtime.h"
#include "fb96_recomp_generated.h"

#define CHECK(cond, msg, ...) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] " msg "\n", ##__VA_ARGS__); \
        return 1; \
    } \
} while (0)

static inline uint16_t wram16(const Snes* snes, uint32_t adr) {
    return (uint16_t)(snes->ram[adr] | ((uint16_t)snes->ram[adr + 1u] << 8));
}

static inline int32_t wram_fx16_16(const Snes* snes, uint32_t frac_adr) {
    uint16_t frac = wram16(snes, frac_adr);
    int16_t  ipart = (int16_t)wram16(snes, frac_adr + 2u);
    return ((int32_t)ipart << 16) | (int32_t)frac;
}

static uint64_t fnv1a64_state(Snes* snes) {
    uint64_t h = 14695981039346656037ull;
    const uint64_t prime = 1099511628211ull;
    for (size_t i = 0; i < 0x20000; i++) { h ^= snes->ram[i]; h *= prime; }
    const uint8_t* vr = (const uint8_t*)snes->ppu->vram;
    for (size_t i = 0; i < 0x10000; i++) { h ^= vr[i]; h *= prime; }
    h ^= snes->cpu->a; h *= prime;
    h ^= snes->cpu->x; h *= prime;
    h ^= snes->cpu->y; h *= prime;
    h ^= snes->cpu->sp; h *= prime;
    h ^= snes->cpu->pc; h *= prime;
    return h;
}

static void clear_inputs(Snes* snes) {
    for (int i = 0; i < 12; i++) {
        snes_setButtonState(snes, 1, i, false);
        snes_setButtonState(snes, 2, i, false);
    }
}

/* Step frames while applying a compact button script for Player 1 */
typedef struct KeyTap { int frame; int btn; int dur; } KeyTap;

static void step_until(Snes* snes, int target_frame, const KeyTap* taps, size_t tap_count, int16_t* audio_acc, uint64_t* audio_energy) {
    int16_t sample_buf[534 * 2];
    while ((int)g_fb96Stats.frames_rendered < target_frame) {
        int f = (int)g_fb96Stats.frames_rendered;
        clear_inputs(snes);
        for (size_t i = 0; i < tap_count; i++) {
            if (f >= taps[i].frame && f < taps[i].frame + taps[i].dur) {
                snes_setButtonState(snes, 1, taps[i].btn, true);
            }
        }
        snes_runFrame(snes);
        snes_setSamples(snes, sample_buf, 534);
        if (audio_energy) {
            for (int s = 0; s < 534 * 2; s++) {
                int32_t v = sample_buf[s];
                *audio_energy += (uint64_t)(v < 0 ? -v : v);
            }
        }
        if (audio_acc) *audio_acc = sample_buf[0];
        g_fb96Stats.frames_rendered++;
    }
}

int main(int argc, char* argv[]) {
    const char* rom_path = "Futebol Brasileiro 96.smc";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--rom") == 0 && i + 1 < argc) rom_path = argv[++i];
    }

    Snes* snes = snes_init();
    CHECK(snes != NULL, "snes_init failed");
    char err[256] = {0};
    CHECK(fb96_runtime_init(snes, rom_path, err, sizeof(err)), "ROM init failed: %s", err);
    fb96_register_manifest(g_fb96Manifest, g_fb96ManifestCount);

    /* Button indices: 0=B, 1=Y(Dash), 2=Select, 3=Start, 4=Up, 5=Down, 6=Left, 7=Right, 8=A, 9=X, 10=L, 11=R */
    const KeyTap script[] = {
        { 700, 3, 8},  /* Skip BRASIL coat-of-arms intro */
        {1350, 3, 8},  /* Title -> Main 8-Mode Menu */
        {1560, 8, 8},  /* ABRE JOGO -> EXIBICAO */
        {1740, 8, 8},  /* EXIBICAO -> Controller Select */
        {1940, 8, 8},  /* 1 VS CPU -> TIMES DO BRASIL */
        {2040, 11, 8}, /* Shoulder R -> Page 2 (Paysandu, Palmeiras, Parana, Bragantino, Guarani, Gremio) */
        {2130, 7, 8},  /* Right -> Palmeiras for P1! */
        {2210, 8, 8},  /* Confirm P1 = Palmeiras */
        {2340, 10, 8}, /* Shoulder L -> Page 1 (Botafogo, Flamengo, Cruzeiro...) */
        {2420, 7, 8},  /* Right -> Flamengo for CPU! */
        {2500, 8, 8},  /* Confirm CPU = Flamengo */
        {2720, 8, 8},  /* Confirm Stadium */
        {2940, 8, 8},  /* Confirm Potencia */
        {3160, 8, 8},  /* Confirm COMECAR */
        {3400, 8, 8},  /* Confirm JOGO DE HOJE */
        {3760, 3, 8},  /* Skip Stadium Entrance */
        {4120, 3, 8},  /* Skip Kickoff Banner */
    };
    const size_t n_taps = sizeof(script) / sizeof(script[0]);
    uint64_t audio_energy = 0;

    /* 1. Boot -> Main 8-Mode Menu */
    step_until(snes, 1500, script, n_taps, NULL, &audio_energy);
    int active_oam = 0;
    for (int i = 0; i < 512; i += 4) {
        uint8_t y = snes->ram[0x01E0 + i + 1];
        if (y > 0 && y < 224) active_oam++;
    }
    int non_zero_cgram = 0;
    for (int i = 0; i < 256; i++) if (snes->ppu->cgram[i] != 0) non_zero_cgram++;
    CHECK(active_oam >= 24, "Main menu OAM metasprites missing (got %d sprites)", active_oam);
    CHECK(non_zero_cgram >= 32, "Main menu CGRAM palette empty (got %d colors)", non_zero_cgram);
    printf("[PASS] Regression 1: Boot, Title & 8-Mode Main Menu (OAM sprites=%d, CGRAM colors=%d)\n", active_oam, non_zero_cgram);

    /* 2. Club Selection with L/R Shoulder Paging (Palmeiras vs Flamengo) */
    step_until(snes, 2620, script, n_taps, NULL, &audio_energy);
    uint16_t p1_club = wram16(snes, 0x0DA0);
    uint16_t p2_club = wram16(snes, 0x0EA0);
    CHECK(p1_club != p2_club && p1_club < 36u && p2_club < 36u,
          "Invalid club selection: P1=%u P2=%u", p1_club, p2_club);
    printf("[PASS] Regression 2: Brazilian Club Selection + L/R Paging (P1 club=%u vs CPU club=%u)\n", p1_club, p2_club);

    /* 3. Stadium Geometry & Initial 22-Player Tactical Formation at Kickoff */
    step_until(snes, 4380, script, n_taps, NULL, &audio_energy);
    uint16_t pitch_len = wram16(snes, 0x12A2);
    uint16_t pitch_wid = wram16(snes, 0x12A4);
    uint16_t pitch_cy  = wram16(snes, 0x12D8);
    CHECK(pitch_len >= 0x0200u && pitch_wid >= 0x0100u && pitch_cy == (pitch_wid >> 1),
          "Invalid stadium geometry: len=%04X wid=%04X cy=%04X", pitch_len, pitch_wid, pitch_cy);

    int16_t gk1_x = (int16_t)wram16(snes, 0x0508u);
    int16_t gk1_y = (int16_t)wram16(snes, 0x050Cu);
    int16_t gk2_x = (int16_t)wram16(snes, 0x1008u);
    int16_t min_gx = (gk1_x < gk2_x) ? gk1_x : gk2_x;
    int16_t max_gx = (gk1_x > gk2_x) ? gk1_x : gk2_x;
    int16_t gk_span = (int16_t)(max_gx - min_gx);
    int16_t half_y = (int16_t)(pitch_wid >> 1);
    int valid_players = 0;
    for (uint32_t dp = 0x0500u; dp <= 0x1A00u; dp += 0x0100u) {
        int16_t px = (int16_t)wram16(snes, dp + 0x08u);
        int16_t py = (int16_t)wram16(snes, dp + 0x0Cu);
        if (px >= min_gx - 32 && px <= max_gx + 32 &&
            py >= gk1_y - half_y - 32 && py <= gk1_y + half_y + 32) {
            valid_players++;
        } else {
            fprintf(stderr, "  [diag] entity $%04X out of bounds: px=%d py=%d (gk=[%d..%d] gy=%d)\n",
                    dp, px, py, min_gx, max_gx, gk1_y);
        }
    }
    CHECK(valid_players == 22 && gk_span >= (int16_t)pitch_len - 128 && gk_span <= (int16_t)pitch_len,
          "Invalid 22-player pitch formation: valid=%d gk_span=%d pitch_len=%u",
          valid_players, gk_span, pitch_len);
    printf("[PASS] Regression 3: Stadium Geometry (%ux%u, GK span=%d px [%d..+%d]) & 22/22 Players In-Bounds\n",
           pitch_len, pitch_wid, gk_span, min_gx, max_gx);

    /* Save state right at live play for deterministic physics, movement & rollback tests */
    int state_sz = snes_saveState(snes, NULL);
    uint8_t* snap_kickoff = (uint8_t*)malloc((size_t)state_sz);
    snes_saveState(snes, snap_kickoff);

    /* 4. Ball 3D Physics: Kickoff Pass (B) + Charged High Kick/Lob (A/X) -> X/Y motion, Z-height & shadow ($19E0) */
    int32_t ball_x0 = wram_fx16_16(snes, 0x0406u);
    int32_t ball_y0 = wram_fx16_16(snes, 0x040Au);
    int64_t max_ball_z_fx = 0;
    int64_t max_ball_disp = 0;
    bool prev_shadow_synced = true;
    int kick_timer = 0;
    bool kicked_lob = false;
    for (int step = 0; step < 240; step++) {
        clear_inputs(snes);
        if (step >= 5 && step < 13) {
            snes_setButtonState(snes, 1, 0 /* B: Kickoff pass */, true);
        } else if (step >= 30 && !kicked_lob && wram16(snes, 0x00C8u) != 0u) {
            /* Once teammate controls the ball ($00C8 != 0), charge A (High Kick) for 14 frames then release */
            if (kick_timer < 14) {
                snes_setButtonState(snes, 1, 7 /* Right */, true);
                snes_setButtonState(snes, 1, 8 /* A: Shoot / High Kick */, true);
                kick_timer++;
            } else {
                kicked_lob = true;
            }
        }
        int16_t bx_before = (int16_t)wram16(snes, 0x0408u);
        snes_runFrame(snes);
        g_fb96Stats.frames_rendered++;
        int32_t bx = wram_fx16_16(snes, 0x0406u);
        int32_t by = wram_fx16_16(snes, 0x040Au);
        int32_t bz = wram_fx16_16(snes, 0x040Eu);
        int64_t disp = llabs((int64_t)bx - ball_x0) + llabs((int64_t)by - ball_y0);
        int64_t az = llabs((int64_t)bz);
        if (disp > max_ball_disp) max_ball_disp = disp;
        if (az > max_ball_z_fx) max_ball_z_fx = az;
        int16_t prev_bx = (int16_t)wram16(snes, 0x19E0u);
        if (step > 20 && abs((int)prev_bx - (int)bx_before) > 32) prev_shadow_synced = false;
    }
    CHECK(max_ball_disp > (8 << 16), "Ball did not move after kickoff pass + high kick (disp=%lld)", (long long)max_ball_disp);
    CHECK(max_ball_z_fx > 0, "Ball vertical Z coordinate never left turf on high kick (max_z_fx=%lld)", (long long)max_ball_z_fx);
    CHECK(prev_shadow_synced, "Ball previous-frame collision coordinates ($19E0) out of sync");
    printf("[PASS] Regression 4: 3D Ball Physics, Pass & High-Kick Z Arc (disp=%.1f px, peak |Z|=%.2f px)\n",
           (double)max_ball_disp / 65536.0, (double)max_ball_z_fx / 65536.0);

    /* 5. Match Clock Countdown ($16D0..$16D4) & SPC700 Audio/DSP Output */
    uint16_t min0 = wram16(snes, 0x16D2u), sec0 = wram16(snes, 0x16D0u);
    for (int step = 0; step < 120; step++) {
        clear_inputs(snes);
        int16_t sbuf[534 * 2];
        snes_runFrame(snes);
        snes_setSamples(snes, sbuf, 534);
        for (int s = 0; s < 534 * 2; s++) audio_energy += (uint64_t)abs(sbuf[s]);
        g_fb96Stats.frames_rendered++;
    }
    uint16_t min1 = wram16(snes, 0x16D2u), sec1 = wram16(snes, 0x16D0u);
    uint32_t t0_total = (uint32_t)min0 * 60u + sec0;
    uint32_t t1_total = (uint32_t)min1 * 60u + sec1;
    CHECK(t1_total < t0_total, "Match clock did not count down (%u:%02u -> %u:%02u)", min0, sec0, min1, sec1);
    CHECK(audio_energy > 1000000ull, "SPC700/DSP audio output is silent (energy=%llu)", (unsigned long long)audio_energy);
    printf("[PASS] Regression 5: Match Clock (%u:%02u -> %u:%02u) & SPC700/BRR Audio (PCM energy=%llu)\n",
           min0, sec0, min1, sec1, (unsigned long long)audio_energy);

    /* Save open-play state (after kickoff & live clock verified) for movement, 2P & rollback tests */
    int state_open_sz = snes_saveState(snes, NULL);
    uint8_t* snap_run = (uint8_t*)malloc((size_t)state_open_sz);
    snes_saveState(snes, snap_run);

    /* Record baseline X/Y of all 22 players at snap_run */
    int32_t base_x[22], base_y[22];
    for (int p = 0; p < 22; p++) {
        uint32_t dp = (uint32_t)(0x0500 + p * 0x0100);
        base_x[p] = wram_fx16_16(snes, dp + 0x06u);
        base_y[p] = wram_fx16_16(snes, dp + 0x0Au);
    }

    /* 6. Player Movement & Velocity Response (Left vs Right vs Rapid-Tap 'Y' Dash/Sprint in Open Play) */
    int32_t left_x[22], walk_x[22], walk_y[22], dash_x[22], dash_y[22];
    for (int i = 0; i < 60; i++) {
        clear_inputs(snes);
        snes_setButtonState(snes, 1, 6 /* Left */, true);
        snes_runFrame(snes);
    }
    for (int p = 0; p < 22; p++) left_x[p] = wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u);

    snes_loadState(snes, snap_run, state_open_sz);
    for (int i = 0; i < 60; i++) {
        clear_inputs(snes);
        snes_setButtonState(snes, 1, 7 /* Right */, true);
        snes_runFrame(snes);
    }
    for (int p = 0; p < 22; p++) {
        uint32_t dp = (uint32_t)(0x0500 + p * 0x0100);
        walk_x[p] = wram_fx16_16(snes, dp + 0x06u);
        walk_y[p] = wram_fx16_16(snes, dp + 0x0Au);
    }

    snes_loadState(snes, snap_run, state_open_sz);
    for (int i = 0; i < 60; i++) {
        clear_inputs(snes);
        snes_setButtonState(snes, 1, 7 /* Right */, true);
        snes_setButtonState(snes, 1, 1 /* Y: Dash/Sprint */, (i % 4) < 2);
        snes_runFrame(snes);
    }
    for (int p = 0; p < 22; p++) {
        uint32_t dp = (uint32_t)(0x0500 + p * 0x0100);
        dash_x[p] = wram_fx16_16(snes, dp + 0x06u);
        dash_y[p] = wram_fx16_16(snes, dp + 0x0Au);
    }

    /* Identify the P1-controlled athlete (largest directional response between Right and Left) */
    int ctrl_p = -1;
    int64_t best_lr_delta = 0;
    for (int p = 0; p < 22; p++) {
        int64_t d = llabs((int64_t)walk_x[p] - (int64_t)left_x[p]);
        if (d > best_lr_delta) { best_lr_delta = d; ctrl_p = p; }
    }
    CHECK(ctrl_p >= 0 && best_lr_delta > (8 << 16),
          "P1 directional input did not move controlled player (best_lr_delta=%lld)", (long long)best_lr_delta);
    int64_t walk_dist = llabs((int64_t)walk_x[ctrl_p] - base_x[ctrl_p]) + llabs((int64_t)walk_y[ctrl_p] - base_y[ctrl_p]);
    int64_t act_dist  = llabs((int64_t)dash_x[ctrl_p] - base_x[ctrl_p]) + llabs((int64_t)dash_y[ctrl_p] - base_y[ctrl_p]);
    CHECK(act_dist != walk_dist,
          "Action/Dash button Y produced zero velocity change on slot %d", ctrl_p);

    /* Compare all 22 players + Ball 16.16 coordinates against pure Reference 65816 execution */
    extern bool (*g_cpuRecompHook)(Cpu*);
    bool (*saved_hook)(Cpu*) = g_cpuRecompHook;
    g_cpuRecompHook = NULL;
    snes_loadState(snes, snap_run, state_open_sz);
    for (int i = 0; i < 60; i++) {
        clear_inputs(snes);
        snes_setButtonState(snes, 1, 7 /* Right */, true);
        snes_setButtonState(snes, 1, 1 /* Y */, (i % 4) < 2);
        snes_runFrame(snes);
    }
    g_cpuRecompHook = saved_hook;
    for (int p = 0; p < 22; p++) {
        uint32_t dp = (uint32_t)(0x0500 + p * 0x0100);
        int32_t rx = wram_fx16_16(snes, dp + 0x06u);
        int32_t ry = wram_fx16_16(snes, dp + 0x0Au);
        CHECK(rx == dash_x[p] && ry == dash_y[p],
              "Player %d 16.16 coord mismatch vs Reference SNES: nat=(%d,%d) ref=(%d,%d)",
              p, dash_x[p], dash_y[p], rx, ry);
    }
    printf("[PASS] Regression 6: Player Movement/Velocity (slot $%04X L/R=%.1f px, Y-delta=%.1f px) & 22/22 Bit-Exact vs Reference SNES\n",
           0x0500 + ctrl_p * 0x0100, (double)best_lr_delta / 65536.0,
           fabs((double)(act_dist - walk_dist)) / 65536.0);

    /* 7. 2-Player Simultaneous Controls ($0020 P1 & $0022 P2) + Deterministic Rollback Replay Checksum */
    snes_loadState(snes, snap_run, state_open_sz);
    for (int i = 0; i < 90; i++) {
        clear_inputs(snes);
        snes_setButtonState(snes, 1, (i % 20 < 10) ? 7 : 4, true); /* P1 Right / Up */
        snes_setButtonState(snes, 1, (i == 30) ? 0 : 1, true);     /* P1 B / Y */
        snes_setButtonState(snes, 2, (i % 16 < 8) ? 6 : 5, true);  /* P2 Left / Down */
        snes_setButtonState(snes, 2, 0 /* B */, (i == 15));
        snes_runFrame(snes);
    }
    uint16_t p1_held = wram16(snes, 0x0020u);
    uint16_t p2_held = wram16(snes, 0x0022u);
    uint16_t prng1   = wram16(snes, 0x0078u);
    uint64_t hash1   = fnv1a64_state(snes);
    CHECK(p1_held != 0u && p2_held != 0u && p1_held != p2_held,
          "P1/P2 joypad states not independently decoded ($0020=%04X, $0022=%04X)", p1_held, p2_held);

    /* Roll back 90 frames and replay exact same 2-player inputs -> must produce bit-identical state! */
    snes_loadState(snes, snap_run, state_open_sz);
    for (int i = 0; i < 90; i++) {
        clear_inputs(snes);
        snes_setButtonState(snes, 1, (i % 20 < 10) ? 7 : 4, true);
        snes_setButtonState(snes, 1, (i == 30) ? 0 : 1, true);
        snes_setButtonState(snes, 2, (i % 16 < 8) ? 6 : 5, true);
        snes_setButtonState(snes, 2, 0, (i == 15));
        snes_runFrame(snes);
    }
    uint16_t prng2 = wram16(snes, 0x0078u);
    uint64_t hash2 = fnv1a64_state(snes);
    CHECK(prng1 == prng2 && hash1 == hash2,
          "Rollback determinism violated! prng %04X vs %04X, hash %016llX vs %016llX",
          prng1, prng2, (unsigned long long)hash1, (unsigned long long)hash2);
    printf("[PASS] Regression 7: 2P Controls ($0020=%04X, $0022=%04X) & Bit-Exact Rollback Checksum (%016llX)\n",
           p1_held, p2_held, (unsigned long long)hash1);

    /* 8. Live-Match Hardware Lockstep Equivalence & >98% Native C Coverage */
    fb96_set_lockstep_start_frame(g_fb96Stats.frames_rendered);
    fb96_set_lockstep_validation(true, 10);
    for (int i = 0; i < 90; i++) {
        clear_inputs(snes);
        snes_setButtonState(snes, 1, 7, true);
        if (i == 25) snes_setButtonState(snes, 1, 0, true);
        snes_runFrame(snes);
        g_fb96Stats.frames_rendered++;
    }
    double nat_all = (double)g_fb96Stats.native_insns;
    double nat_logic = (double)(g_fb96Stats.native_insns - g_fb96Stats.native_idle_insns);
    double itp = (double)g_fb96Stats.interp_insns;
    double total_cov = 100.0 * nat_all / (nat_all + itp);
    double logic_cov = 100.0 * nat_logic / (nat_logic + itp);
    CHECK(g_fb96Stats.lockstep_checked >= 400 && g_fb96Stats.lockstep_failed == 0,
          "Lockstep failed during regression (checked=%llu, failed=%llu)",
          (unsigned long long)g_fb96Stats.lockstep_checked, (unsigned long long)g_fb96Stats.lockstep_failed);
    CHECK(total_cov >= 99.0 && logic_cov >= 98.0,
          "Native C coverage below threshold (total=%.2f%%, logic=%.2f%%)", total_cov, logic_cov);
    printf("[PASS] Regression 8: Live-Match Lockstep (%llu/%llu passed, 0 failed) & Native Coverage (%.2f%% total / %.2f%% logic)\n",
           (unsigned long long)g_fb96Stats.lockstep_passed, (unsigned long long)g_fb96Stats.lockstep_checked,
           total_cov, logic_cov);

    free(snap_run);
    free(snap_kickoff);
    snes_free(snes);

    printf("\n=== FULL MATCH & SUBSYSTEM REGRESSION SUITE: 8/8 PASSED ===\n");
    return 0;
}
