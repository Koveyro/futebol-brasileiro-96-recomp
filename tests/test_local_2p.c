/*
 * test_local_2p.c - Fase 7 dedicated automated test suite for 2-Player Local Multiplayer (1P vs 2P).
 *
 * Proves:
 *  1. [1 VS 2] Mode Selection on Controller Screen ($11E6 != 1-player CPU mode)
 *  2. Independent Club Selection: Player 1 (Port 1) picks P1 club ($0DA0) & Player 2 (Port 2) picks P2 club ($0EA0)
 *  3. Simultaneous Independent Match Controls:
 *     - Varying Port 1 D-Pad moves a Team 1 athlete ($0500..$0F00)
 *     - Varying Port 2 D-Pad moves a Team 2 athlete ($1000..$1A00)
 *  4. Match Pause & Resume: Port 2 Start freezes all 22 athletes & match clock; Resume unfreezes play
 *  5. Live 1P-vs-2P Hardware Lockstep Equivalence (Failed == 0)
 */
#undef NDEBUG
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

static void clear_both_ports(Snes* snes) {
    for (int b = 0; b < 12; b++) {
        snes_setButtonState(snes, 1, b, false);
        snes_setButtonState(snes, 2, b, false);
    }
}

typedef struct Tap2P { int frame; int port; int btn; int dur; } Tap2P;

static void step_script_2p(Snes* snes, int until_frame, const Tap2P* taps, size_t count) {
    while ((int)g_fb96Stats.frames_rendered < until_frame) {
        int f = (int)g_fb96Stats.frames_rendered;
        clear_both_ports(snes);
        for (size_t i = 0; i < count; i++) {
            if (f >= taps[i].frame && f < taps[i].frame + taps[i].dur) {
                snes_setButtonState(snes, taps[i].port, taps[i].btn, true);
            }
        }
        snes_runFrame(snes);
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

    /* Buttons: 0=B, 1=Y, 2=Select, 3=Start, 4=Up, 5=Down, 6=Left, 7=Right, 8=A, 9=X, 10=L, 11=R */
    const Tap2P flow[] = {
        { 700, 1, 3, 8},  /* P1 Start: skip intro */
        {1350, 1, 3, 8},  /* P1 Start: Title -> Main Menu */
        {1560, 1, 8, 8},  /* P1 A: ABRE JOGO -> EXIBICAO */
        {1740, 1, 8, 8},  /* P1 A: EXIBICAO -> Controller Screen */
        {1860, 1, 7, 8},  /* P1 Right: move cursor to [1 VS 2] */
        {1950, 1, 8, 8},  /* P1 A: confirm [1 VS 2] */

        /* P1 selects FLAMENGO (Right -> club 1) */
        {2080, 1, 7, 8},
        {2160, 1, 8, 8},

        /* P2 (Controller Port 2!) pages R-shoulder to Page 2 and selects PALMEIRAS */
        {2300, 2, 11, 8},
        {2400, 2,  7, 8},
        {2480, 2,  8, 8},

        /* Stadium, Potencia (P1 + P2 confirm), Tactical COMECAR (P1 + P2 confirm), JOGO DE HOJE, Entrance */
        {2700, 1, 8, 8},
        {2920, 1, 8, 8},
        {3020, 2, 8, 8},
        {3240, 1, 8, 8},
        {3340, 2, 8, 8},
        {3580, 1, 8, 8},
        {3940, 1, 3, 8},

        /* Interactive 1-VS-2 Jumbotron Coin Toss:
         *  - 1P calls coin toss (4320:A)
         *  - Toss winner (either 1P or 2P depending on $0078 PRNG) picks kickoff/ball (5080:A + 5090:2A)
         *  - Other player picks pitch side (5260:A + 5270:2A)
         *  - Skip kickoff banner (5560:Start + 5570:2Start) + Kickoff pass (5850:B + 5870:2B) */
        {4320, 1, 8, 8},
        {5080, 1, 8, 8},
        {5090, 2, 8, 8},
        {5260, 1, 8, 8},
        {5270, 2, 8, 8},
        {5560, 1, 3, 8},
        {5570, 2, 3, 8},
        {5850, 1, 0, 8},
        {5870, 2, 0, 8},
    };
    const size_t n_flow = sizeof(flow) / sizeof(flow[0]);

    /* 1. Verify [1 VS 2] Mode Selection */
    step_script_2p(snes, 2030, flow, n_flow);
    uint16_t ctrl_mode = wram16(snes, 0x11E6u);
    CHECK(ctrl_mode != 0u, "Expected 2-player controller mode in $11E6, got %u", ctrl_mode);
    printf("[PASS] Local 2P Test 1: [1 VS 2] Controller Mode Selected ($11E6 = 0x%04X)\n", ctrl_mode);

    /* 2. Verify Independent Club Selection by Port 1 (1P) and Port 2 (2P) */
    step_script_2p(snes, 2600, flow, n_flow);
    uint16_t p1_club = wram16(snes, 0x0DA0u);
    uint16_t p2_club = wram16(snes, 0x0EA0u);
    CHECK(p1_club != p2_club && p1_club < 64u && p2_club < 64u,
          "Independent 1P/2P club selection failed: P1=%u P2=%u", p1_club, p2_club);
    printf("[PASS] Local 2P Test 2: Independent Club Selection (1P club=%u via Port 1, 2P club=%u via Port 2)\n",
           p1_club, p2_club);

    /* Advance into live open play after coin toss & kickoff pass */
    step_script_2p(snes, 6100, flow, n_flow);
    int snap_sz = snes_saveState(snes, NULL);
    uint8_t* snap_2p = (uint8_t*)malloc((size_t)snap_sz);
    snes_saveState(snes, snap_2p);

    /* 3. Prove Port 1 controls a Team 1 athlete ($0500..$0F00) and Port 2 controls a Team 2 athlete ($1000..$1A00) */
    int32_t p1_left[22], p1_right[22], p2_left[22], p2_right[22];

    /* Vary Port 1 (Left vs Right) while Port 2 is neutral */
    snes_loadState(snes, snap_2p, snap_sz);
    for (int i = 0; i < 50; i++) { clear_both_ports(snes); snes_setButtonState(snes, 1, 6 /* Left */, true); snes_runFrame(snes); }
    for (int p = 0; p < 22; p++) p1_left[p] = wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u);

    snes_loadState(snes, snap_2p, snap_sz);
    for (int i = 0; i < 50; i++) { clear_both_ports(snes); snes_setButtonState(snes, 1, 7 /* Right */, true); snes_runFrame(snes); }
    for (int p = 0; p < 22; p++) p1_right[p] = wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u);

    /* Vary Port 2 (Left vs Right) while Port 1 is neutral */
    snes_loadState(snes, snap_2p, snap_sz);
    for (int i = 0; i < 50; i++) { clear_both_ports(snes); snes_setButtonState(snes, 2, 6 /* Left */, true); snes_runFrame(snes); }
    for (int p = 0; p < 22; p++) p2_left[p] = wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u);

    snes_loadState(snes, snap_2p, snap_sz);
    for (int i = 0; i < 50; i++) { clear_both_ports(snes); snes_setButtonState(snes, 2, 7 /* Right */, true); snes_runFrame(snes); }
    for (int p = 0; p < 22; p++) p2_right[p] = wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u);

    int best_p1_slot = -1, best_p2_slot = -1;
    int64_t best_p1_delta = 0, best_p2_delta = 0;
    for (int p = 0; p < 22; p++) {
        int64_t d1 = llabs((int64_t)p1_right[p] - (int64_t)p1_left[p]);
        int64_t d2 = llabs((int64_t)p2_right[p] - (int64_t)p2_left[p]);
        if (d1 > best_p1_delta) { best_p1_delta = d1; best_p1_slot = p; }
        if (d2 > best_p2_delta) { best_p2_delta = d2; best_p2_slot = p; }
    }
    CHECK(best_p1_slot >= 0 && best_p1_slot < 11 && best_p1_delta > (10 << 16),
          "Port 1 did not control a Team 1 athlete (slot=%d delta=%lld)", best_p1_slot, (long long)best_p1_delta);
    CHECK(best_p2_slot >= 11 && best_p2_slot < 22 && best_p2_delta > (10 << 16),
          "Port 2 did not control a Team 2 athlete (slot=%d delta=%lld)", best_p2_slot, (long long)best_p2_delta);
    printf("[PASS] Local 2P Test 3: Independent Athletes Controlled (1P -> $%04X %.1f px, 2P -> $%04X %.1f px)\n",
           0x0500 + best_p1_slot * 0x0100, (double)best_p1_delta / 65536.0,
           0x0500 + best_p2_slot * 0x0100, (double)best_p2_delta / 65536.0);

    /* 4. Pause & Resume Verification (Player 2 presses Start -> Match freezes -> Player 2 unpauses -> Match resumes) */
    snes_loadState(snes, snap_2p, snap_sz);
    for (int i = 0; i < 12; i++) {
        clear_both_ports(snes);
        if (i < 6) snes_setButtonState(snes, 2, 3 /* P2 Start: Pause */, true);
        snes_runFrame(snes);
    }
    int32_t paused_x0[22];
    for (int p = 0; p < 22; p++) paused_x0[p] = wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u);
    uint16_t clk_paused_0 = wram16(snes, 0x16D0u);

    /* Step 35 frames while paused (even holding directions!) -> players & clock must remain frozen */
    for (int i = 0; i < 35; i++) {
        clear_both_ports(snes);
        snes_setButtonState(snes, 1, 7, true);
        snes_setButtonState(snes, 2, 6, true);
        snes_runFrame(snes);
    }
    for (int p = 0; p < 22; p++) {
        int32_t px = wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u);
        CHECK(px == paused_x0[p], "Player %d moved while match was paused!", p);
    }
    CHECK(wram16(snes, 0x16D0u) == clk_paused_0, "Match clock ticked while match was paused!");

    /* Unpause (P2 presses A on RESUME) and verify players move again */
    for (int i = 0; i < 40; i++) {
        clear_both_ports(snes);
        if (i < 6) snes_setButtonState(snes, 2, 8 /* P2 A: Resume */, true);
        else {
            snes_setButtonState(snes, 1, 7, true);
            snes_setButtonState(snes, 2, 6, true);
        }
        snes_runFrame(snes);
    }
    int moved_after_resume = 0;
    for (int p = 0; p < 22; p++) {
        if (wram_fx16_16(snes, (uint32_t)(0x0500 + p * 0x0100) + 0x06u) != paused_x0[p]) moved_after_resume++;
    }
    CHECK(moved_after_resume >= 2, "Match did not resume movement after unpausing (moved=%d)", moved_after_resume);
    printf("[PASS] Local 2P Test 4: Pause Freeze & Resume Verified (22/22 frozen on pause, %d active on resume)\n",
           moved_after_resume);

    /* 5. Live 1P-vs-2P Per-Subroutine Hardware Lockstep Validation */
    fb96_set_lockstep_start_frame(g_fb96Stats.frames_rendered);
    fb96_set_lockstep_validation(true, 10);
    for (int i = 0; i < 75; i++) {
        clear_both_ports(snes);
        snes_setButtonState(snes, 1, (i % 10 < 5) ? 7 : 4, true);
        snes_setButtonState(snes, 2, (i % 10 < 5) ? 6 : 5, true);
        if (i == 20) snes_setButtonState(snes, 1, 0, true);
        if (i == 45) snes_setButtonState(snes, 2, 1, true);
        snes_runFrame(snes);
        g_fb96Stats.frames_rendered++;
    }
    CHECK(g_fb96Stats.lockstep_checked >= 300 && g_fb96Stats.lockstep_failed == 0,
          "2P Lockstep mismatch (checked=%llu failed=%llu)",
          (unsigned long long)g_fb96Stats.lockstep_checked, (unsigned long long)g_fb96Stats.lockstep_failed);
    printf("[PASS] Local 2P Test 5: Live 1P-vs-2P Lockstep (%llu/%llu passed, Failed=0)\n",
           (unsigned long long)g_fb96Stats.lockstep_passed, (unsigned long long)g_fb96Stats.lockstep_checked);

    free(snap_2p);
    snes_free(snes);
    printf("\n=== LOCAL 2-PLAYER MULTIPLAYER SUITE: 5/5 PASSED ===\n");
    return 0;
}
