#include "fb96/recomp_runtime.h"
#include "cart.h"
#include "ppu.h"
#include "dma.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern bool (*g_cpuRecompHook)(Cpu*);

Fb96Stats g_fb96Stats = {0};

static Snes* s_snes = NULL;
static char s_romSha256[65] = {0};
static const Fb96RecompEntry* s_manifest = NULL;
static size_t s_manifestCount = 0;
static uint32_t* s_head = NULL;      /* [64][0x8000] -> first entry index + 1 */
static uint32_t* s_next = NULL;      /* chain per entry */

static bool s_lockstepEnabled = false;
static uint32_t s_maxChecks = 20;
static uint64_t s_lockstepStartFrame = 0;
static bool s_rangeFilter = false;
static uint16_t* s_checks = NULL;    /* per-function lockstep counters */
static bool s_refRun = false;
static bool s_lockstepActive = false;
static bool s_lockstepInterrupted = false;
static int s_depth = 0;

static bool s_trace = false;
static bool s_prevTargetOp = false;
static uint8_t s_prevOp = 0;
static uint8_t* s_traceSeen = NULL;  /* [64][0x8000][4] */
static uint64_t* s_interpHits = NULL; /* optional per-PC fallback profiler */

#define INTERP_GUARD 400000000ull
/* In Futebol Brasileiro '96, CPU hardware stack starts at $01AF downward ($0100..$01DE),
 * while WRAM $01E0..$03FF is Konami's OAM + High-OAM shadow buffer accessed via TCS. */
#define FB96_IS_CPU_STACK(sp) ((sp) >= 0x0100u && (sp) < 0x01DFu)

static inline bool rom_pc(uint8_t b, uint16_t pc) {
    return pc >= 0x8000u && (b <= 0x3Fu || (b >= 0x80u && b <= 0xBFu));
}

/* ------------------------------------------------------------ SHA-256 */
static const uint32_t K256[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};
#define ROR32(x,n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_compute(const uint8_t* data, size_t len, char hex_out[65]) {
    uint32_t h[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    size_t bitlen = len * 8u;
    size_t padded = ((len + 9u + 63u) / 64u) * 64u;
    uint8_t* buf = (uint8_t*)calloc(padded, 1);
    memcpy(buf, data, len);
    buf[len] = 0x80u;
    for (int i = 0; i < 8; i++) buf[padded - 1 - i] = (uint8_t)((bitlen >> (i * 8)) & 0xFFu);
    for (size_t off = 0; off < padded; off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)buf[off+i*4] << 24) | ((uint32_t)buf[off+i*4+1] << 16) | ((uint32_t)buf[off+i*4+2] << 8) | buf[off+i*4+3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ROR32(w[i-15], 7) ^ ROR32(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = ROR32(w[i-2], 17) ^ ROR32(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ROR32(e,6) ^ ROR32(e,11) ^ ROR32(e,25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + K256[i] + w[i];
            uint32_t S0 = ROR32(a,2) ^ ROR32(a,13) ^ ROR32(a,22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    free(buf);
    for (int i = 0; i < 8; i++) sprintf(hex_out + i * 8, "%08x", h[i]);
    hex_out[64] = '\0';
}

/* ---------------------------------------------------------------- ALU (exact 65816 binary + BCD) */
void fb96_adc(Cpu* cpu, bool w8, uint16_t val) {
    if (w8) {
        uint8_t value = (uint8_t)val;
        int result = 0;
        if (cpu->d) {
            result = (cpu->a & 0x0F) + (value & 0x0F) + (cpu->c ? 1 : 0);
            if (result > 0x09) result = ((result + 0x06) & 0x0F) + 0x10;
            result = (cpu->a & 0xF0) + (value & 0xF0) + result;
        } else {
            result = (cpu->a & 0xFF) + value + (cpu->c ? 1 : 0);
        }
        cpu->v = ((cpu->a & 0x80) == (value & 0x80)) && ((value & 0x80) != (result & 0x80));
        if (cpu->d && result > 0x9F) result += 0x60;
        cpu->c = result > 0xFF;
        cpu->a = (uint16_t)((cpu->a & 0xFF00u) | (result & 0xFF));
        fb96_nz(cpu, true, cpu->a);
    } else {
        uint16_t value = val;
        int result = 0;
        if (cpu->d) {
            result = (cpu->a & 0x000F) + (value & 0x000F) + (cpu->c ? 1 : 0);
            if (result > 0x0009) result = ((result + 0x0006) & 0x000F) + 0x0010;
            result = (cpu->a & 0x00F0) + (value & 0x00F0) + result;
            if (result > 0x009F) result = ((result + 0x0060) & 0x00FF) + 0x0100;
            result = (cpu->a & 0x0F00) + (value & 0x0F00) + result;
            if (result > 0x09FF) result = ((result + 0x0600) & 0x0FFF) + 0x1000;
            result = (cpu->a & 0xF000) + (value & 0xF000) + result;
        } else {
            result = cpu->a + value + (cpu->c ? 1 : 0);
        }
        cpu->v = ((cpu->a & 0x8000) == (value & 0x8000)) && ((value & 0x8000) != (result & 0x8000));
        if (cpu->d && result > 0x9FFF) result += 0x6000;
        cpu->c = result > 0xFFFF;
        cpu->a = (uint16_t)result;
        fb96_nz(cpu, false, cpu->a);
    }
}

void fb96_sbc(Cpu* cpu, bool w8, uint16_t val) {
    if (w8) {
        uint8_t value = (uint8_t)(val ^ 0xFFu);
        int result = 0;
        if (cpu->d) {
            result = (cpu->a & 0x0F) + (value & 0x0F) + (cpu->c ? 1 : 0);
            if (result < 0x10) result = (result - 0x06) & ((result - 0x06 < 0) ? 0x0F : 0x1F);
            result = (cpu->a & 0xF0) + (value & 0xF0) + result;
        } else {
            result = (cpu->a & 0xFF) + value + (cpu->c ? 1 : 0);
        }
        cpu->v = ((cpu->a & 0x80) == (value & 0x80)) && ((value & 0x80) != (result & 0x80));
        if (cpu->d && result < 0x100) result -= 0x60;
        cpu->c = result > 0xFF;
        cpu->a = (uint16_t)((cpu->a & 0xFF00u) | (result & 0xFF));
        fb96_nz(cpu, true, cpu->a);
    } else {
        uint16_t value = (uint16_t)(val ^ 0xFFFFu);
        int result = 0;
        if (cpu->d) {
            result = (cpu->a & 0x000F) + (value & 0x000F) + (cpu->c ? 1 : 0);
            if (result < 0x0010) result = (result - 0x0006) & ((result - 0x0006 < 0) ? 0x000F : 0x001F);
            result = (cpu->a & 0x00F0) + (value & 0x00F0) + result;
            if (result < 0x0100) result = (result - 0x0060) & ((result - 0x0060 < 0) ? 0x00FF : 0x01FF);
            result = (cpu->a & 0x0F00) + (value & 0x0F00) + result;
            if (result < 0x1000) result = (result - 0x0600) & ((result - 0x0600 < 0) ? 0x0FFF : 0x1FFF);
            result = (cpu->a & 0xF000) + (value & 0xF000) + result;
        } else {
            result = cpu->a + value + (cpu->c ? 1 : 0);
        }
        cpu->v = ((cpu->a & 0x8000) == (value & 0x8000)) && ((value & 0x8000) != (result & 0x8000));
        if (cpu->d && result < 0x10000) result -= 0x6000;
        cpu->c = result > 0xFFFF;
        cpu->a = (uint16_t)result;
        fb96_nz(cpu, false, cpu->a);
    }
}

/* ----------------------------------------------------------- dispatch */
static const Fb96RecompEntry* fb96_find_entry(uint8_t bank, uint16_t addr, bool mf, bool xf) {
    if (!s_head || !rom_pc(bank, addr)) return NULL;
    uint32_t idx = s_head[((uint32_t)(bank & 0x3Fu) << 15) | (addr - 0x8000u)];
    while (idx) {
        const Fb96RecompEntry* e = &s_manifest[idx - 1];
        if ((e->m == 2 || e->m == (uint8_t)mf) && (e->x == 2 || e->x == (uint8_t)xf)) return e;
        idx = s_next[idx - 1];
    }
    return NULL;
}

Fb96RecompFn fb96_find_fn(uint8_t bank, uint16_t addr, bool mf, bool xf) {
    const Fb96RecompEntry* e = fb96_find_entry(bank, addr, mf, xf);
    return e ? e->fn : NULL;
}

static void interp_fail(const char* what, Cpu* cpu) {
    fprintf(stderr, "[FB96] interpreter fallback did not terminate (%s) at %02X:%04X sp=%04X\n", what, cpu->k, cpu->pc, cpu->sp);
    exit(3);
}

static inline bool call_frame_popped(const Cpu* cpu, uint8_t ret_k, uint16_t ret_pc, uint16_t ret_sp) {
    if (FB96_IS_CPU_STACK(ret_sp)) {
        return FB96_IS_CPU_STACK(cpu->sp) && cpu->sp >= ret_sp;
    }
    return cpu->pc == ret_pc && cpu->k == ret_k && cpu->sp == ret_sp;
}

static void finish_sub_interp(Cpu* cpu, uint8_t ret_k, uint16_t ret_pc, uint16_t ret_sp) {
    uint64_t n = 0;
    while (!call_frame_popped(cpu, ret_k, ret_pc, ret_sp)) {
        cpu_runOpcode(cpu);
        if (++n > INTERP_GUARD) interp_fail("subroutine", cpu);
    }
}

static void run_interp_until(Cpu* cpu, uint8_t k, uint16_t pc, uint16_t sp) {
    uint64_t n = 0;
    do {
        cpu_runOpcode(cpu);
        if (++n > INTERP_GUARD) interp_fail("interrupt", cpu);
    } while (!(cpu->pc == pc && cpu->k == k && cpu->sp == sp));
}

static void lockstep_sub(Cpu* cpu, uint8_t ret_k, uint16_t ret_pc, uint16_t ret_sp, Fb96RecompFn fn);
static void lockstep_hook(Cpu* cpu, uint16_t entry_sp, Fb96RecompFn fn);

void fb96_call_sub(Cpu* cpu, uint8_t ret_k, uint16_t ret_pc, uint16_t ret_sp, Fb96RecompFn static_fn) {
    if (!s_snes) {
        /* Pure unit-test mode (MockBus, no SNES interpreter attached) */
        if (static_fn) static_fn(cpu);
        return;
    }
    Fb96RecompFn fn = (!s_rangeFilter && static_fn) ? static_fn : fb96_find_fn(cpu->k, cpu->pc, cpu->mf, cpu->xf);
    if (fn && s_lockstepEnabled && g_fb96Stats.frames_rendered >= s_lockstepStartFrame &&
        !s_lockstepActive && !s_refRun && rom_pc(cpu->k, cpu->pc) &&
        !((cpu->k & 0x3Fu) == 0 && cpu->pc == 0x80E0u)) {
        uint32_t slot = ((uint32_t)(cpu->k & 0x3Fu) << 15) | (cpu->pc - 0x8000u);
        if (s_checks[slot] < s_maxChecks) {
            s_checks[slot]++;
            lockstep_sub(cpu, ret_k, ret_pc, ret_sp, fn);
            return;
        }
    }
    if (fn) {
        s_depth++;
        fn(cpu);
        s_depth--;
    }
    if (!call_frame_popped(cpu, ret_k, ret_pc, ret_sp)) {
        finish_sub_interp(cpu, ret_k, ret_pc, ret_sp);
    }
}

void fb96_tail_jump(Cpu* cpu, Fb96RecompFn static_fn) {
    if (!s_snes) {
        if (static_fn) static_fn(cpu);
        return;
    }
    if (s_depth > 64) return;
    Fb96RecompFn fn = (!s_rangeFilter && static_fn) ? static_fn : fb96_find_fn(cpu->k, cpu->pc, cpu->mf, cpu->xf);
    if (fn) {
        s_depth++;
        fn(cpu);
        s_depth--;
    }
}

void fb96_fetch_cycles(Cpu* cpu, int bytes) {
    if (!s_snes) return;
    int cyc = (s_snes->fastMem && cpu->k >= 0x80u) ? 6 : 8;
    for (int i = 0; i < bytes; i++) {
        dma_handleDma(s_snes->dma, cyc);
        snes_runCycles(s_snes, cyc);
    }
}

bool fb96_in_vblank(void) {
    return s_snes ? s_snes->inVblank : false;
}

uint32_t fb96_frame_no(void) {
    return s_snes ? s_snes->frames : 0u;
}

bool fb96_yield_main_loop(Cpu* cpu, bool vbl0, uint32_t frm0, uint16_t resume_pc) {
    if (!s_snes || s_depth > 1) return false;
    bool pending = FB96_PENDING(cpu);
    if (pending || s_snes->inVblank != vbl0 || s_snes->frames != frm0) {
        cpu->intWanted = pending;
        cpu->pc = resume_pc;
        return true;
    }
    return false;
}

void fb96_service_interrupt(Cpu* cpu, uint8_t bank, uint16_t resume) {
    bool nmi = cpu->nmiWanted;
    if (!nmi && !(cpu->irqWanted && !cpu->i)) return;
    if (s_lockstepActive) s_lockstepInterrupted = true;
    uint16_t sp0 = cpu->sp;
    cpu->k = bank;
    cpu->pc = resume;
    fb96_push8(cpu, cpu->k);
    fb96_push16(cpu, cpu->pc);
    fb96_push8(cpu, fb96_get_p(cpu));
    cpu->i = true;
    cpu->d = false;
    cpu->k = 0;
    cpu->intWanted = false;
    if (nmi) { cpu->nmiWanted = false; cpu->pc = fb96_rd16_b0(cpu, 0xFFEAu); }
    else     { cpu->pc = fb96_rd16_b0(cpu, 0xFFEEu); }
    run_interp_until(cpu, bank, resume, sp0);
}

/* -------------------------------------------------------------- trace */
static bool fb96_cpu_hook(Cpu* cpu);

void fb96_enable_trace(void) {
    s_trace = true;
    if (!s_traceSeen) s_traceSeen = (uint8_t*)calloc((size_t)64 * 0x8000 * 4, 1);
    g_cpuRecompHook = fb96_cpu_hook;
}

static void trace_mark(uint8_t b, uint16_t pc, bool mf, bool xf) {
    size_t i = ((((size_t)(b & 0x3Fu) << 15) | (pc - 0x8000u)) << 2) | (mf ? 2u : 0u) | (xf ? 1u : 0u);
    s_traceSeen[i] = 1;
}

void fb96_write_trace(const char* path) {
    if (!s_traceSeen) return;
    FILE* f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# call & jump targets observed at run time: bank:addr M X (1=8-bit)\n");
    size_t n = 0;
    for (size_t b = 0; b < 64; b++)
        for (size_t a = 0; a < 0x8000; a++)
            for (int v = 0; v < 4; v++)
                if (s_traceSeen[((((b << 15) | a)) << 2) | (size_t)v]) {
                    fprintf(f, "%02X:%04X %d %d\n", (unsigned)(0x80 | b), (unsigned)(0x8000 + a), (v >> 1) & 1, v & 1);
                    n++;
                }
    fclose(f);
    printf("[FB96 Trace] %zu call/jump targets written to %s\n", n, path);
}

/* ---------------------------------------------------------------- hook & lockstep */
static bool fb96_cpu_hook(Cpu* cpu) {
    if (s_refRun) return false;
    uint8_t b = cpu->k;
    uint16_t pc = cpu->pc;
    bool rom = rom_pc(b, pc);
    if (s_trace) {
        if (s_prevTargetOp && rom) {
            bool record = true;
            if (s_prevOp == 0x60u) {
                /* Only record RTS if destination was NOT preceded by JSR abs (0x20) or JSR (abs,X) (0xFC) */
                if (pc >= 0x8003u) {
                    uint8_t c0 = cart_read(s_snes->cart, b, (uint16_t)(pc - 3u));
                    if (c0 == 0x20u || c0 == 0xFCu) record = false;
                }
            } else if (s_prevOp == 0x6Bu) {
                /* Only record RTL if destination was NOT preceded by JSL long (0x22) */
                if (pc >= 0x8004u && cart_read(s_snes->cart, b, (uint16_t)(pc - 4u)) == 0x22u) record = false;
            }
            if (record) trace_mark(b, pc, cpu->mf, cpu->xf);
        }
        s_prevTargetOp = false;
        s_prevOp = 0;
        if (rom) {
            uint8_t op = cart_read(s_snes->cart, b, pc);
            if (op == 0x20u || op == 0x22u || op == 0x60u || op == 0x6Bu ||
                op == 0x6Cu || op == 0x7Cu || op == 0xDCu || op == 0xFCu) {
                s_prevTargetOp = true;
                s_prevOp = op;
            } else if (op == 0x5Cu) {
                uint8_t tb = cart_read(s_snes->cart, b, (uint16_t)(pc + 3u));
                if ((tb & 0x3Fu) != (b & 0x3Fu)) { s_prevTargetOp = true; s_prevOp = op; }
            }
        }
    }
    if (!rom || cpu->e || !s_manifestCount) { g_fb96Stats.interp_insns++; return false; }
    const Fb96RecompEntry* entry = fb96_find_entry(b, pc, cpu->mf, cpu->xf);
    if (!entry) {
        g_fb96Stats.interp_insns++;
        if (s_interpHits) s_interpHits[((size_t)(b & 0x3Fu) << 15) | (pc - 0x8000u)]++;
        return false;
    }

    if (!entry->noreturn && s_lockstepEnabled && g_fb96Stats.frames_rendered >= s_lockstepStartFrame && !s_lockstepActive) {
        uint32_t slot = ((uint32_t)(b & 0x3Fu) << 15) | (pc - 0x8000u);
        if (s_checks[slot] < s_maxChecks) {
            s_checks[slot]++;
            lockstep_hook(cpu, cpu->sp, entry->fn);
            return true;
        }
    }
    s_depth++;
    entry->fn(cpu);
    s_depth--;
    return true;
}

void fb96_dump_interp_hotspots(size_t top_n) {
    if (!s_interpHits) return;
    printf("[FB96 Interp Hotspots] Top %zu uncompiled ROM PCs:\n", top_n);
    for (size_t k = 0; k < top_n; k++) {
        size_t best_i = 0;
        uint64_t best_c = 0;
        for (size_t i = 0; i < (size_t)64 * 0x8000; i++) {
            if (s_interpHits[i] > best_c) { best_c = s_interpHits[i]; best_i = i; }
        }
        if (!best_c) break;
        printf("  #%zu  $%02X:%04X : %llu insns\n", k + 1,
               (unsigned)(0x80u | (best_i >> 15)), (unsigned)(0x8000u + (best_i & 0x7FFFu)),
               (unsigned long long)best_c);
        s_interpHits[best_i] = 0;
    }
}

static void lockstep_compare_against_ref(Cpu* cpu, uint8_t b, uint16_t pc, uint8_t* saved, int state_sz) {
    Cpu nat = *cpu;
    uint8_t* nat_wram = (uint8_t*)malloc(0x20000);
    uint16_t* nat_vram = (uint16_t*)malloc(0x10000);
    uint16_t* nat_cgram = (uint16_t*)malloc(0x200);
    uint16_t* nat_oam = (uint16_t*)malloc(0x200);
    uint8_t* nat_hioam = (uint8_t*)malloc(0x20);
    memcpy(nat_wram, s_snes->ram, 0x20000);
    memcpy(nat_vram, s_snes->ppu->vram, 0x10000);
    memcpy(nat_cgram, s_snes->ppu->cgram, 0x200);
    memcpy(nat_oam, s_snes->ppu->oam, 0x200);
    memcpy(nat_hioam, s_snes->ppu->highOam, 0x20);

    snes_loadState(s_snes, saved, state_sz);
    s_refRun = true;
    bool aborted = false;
    uint64_t guard = 0;
    while (guard++ < 20000000ull) {
        if (cpu->intWanted || cpu->nmiWanted) { aborted = true; break; }
        cpu_runOpcode(cpu);
        if (cpu->pc == nat.pc && cpu->k == nat.k && cpu->sp == nat.sp) break;
    }
    s_refRun = false;

    if (aborted || guard >= 20000000ull) {
        g_fb96Stats.lockstep_skipped++;
        /* Restore exact post-native state so game execution continues undisturbed */
        *cpu = nat;
        memcpy(s_snes->ram, nat_wram, 0x20000);
        memcpy(s_snes->ppu->vram, nat_vram, 0x10000);
        memcpy(s_snes->ppu->cgram, nat_cgram, 0x200);
        memcpy(s_snes->ppu->oam, nat_oam, 0x200);
        memcpy(s_snes->ppu->highOam, nat_hioam, 0x20);
    } else {
        g_fb96Stats.lockstep_checked++;
        bool reg_ok = cpu->a == nat.a && cpu->x == nat.x && cpu->y == nat.y && cpu->sp == nat.sp &&
                      cpu->dp == nat.dp && cpu->db == nat.db && fb96_get_p(cpu) == fb96_get_p(&nat);
        bool wram_ok = memcmp(s_snes->ram, nat_wram, 0x20000) == 0;
        bool vram_ok = memcmp(s_snes->ppu->vram, nat_vram, 0x10000) == 0;
        bool cgram_ok = memcmp(s_snes->ppu->cgram, nat_cgram, 0x200) == 0;
        bool oam_ok = memcmp(s_snes->ppu->oam, nat_oam, 0x200) == 0 && memcmp(s_snes->ppu->highOam, nat_hioam, 0x20) == 0;
        if (reg_ok && wram_ok && vram_ok && cgram_ok && oam_ok) {
            g_fb96Stats.lockstep_passed++;
        } else {
            g_fb96Stats.lockstep_failed++;
            fprintf(stderr, "[LOCKSTEP MISMATCH] fn at $%02X:%04X reg=%d wram=%d vram=%d cgram=%d oam=%d | "
                    "nat A=%04X X=%04X Y=%04X SP=%04X DP=%04X DB=%02X P=%02X PC=%02X:%04X | "
                    "ref A=%04X X=%04X Y=%04X SP=%04X DP=%04X DB=%02X P=%02X PC=%02X:%04X\n",
                    b, pc, reg_ok, wram_ok, vram_ok, cgram_ok, oam_ok,
                    nat.a, nat.x, nat.y, nat.sp, nat.dp, nat.db, fb96_get_p(&nat), nat.k, nat.pc,
                    cpu->a, cpu->x, cpu->y, cpu->sp, cpu->dp, cpu->db, fb96_get_p(cpu), cpu->k, cpu->pc);
            if (!wram_ok) {
                int shown = 0;
                for (int i = 0; i < 0x20000 && shown < 6; i++)
                    if (s_snes->ram[i] != nat_wram[i]) { fprintf(stderr, "   WRAM[%05X] nat=%02X ref=%02X\n", i, nat_wram[i], s_snes->ram[i]); shown++; }
            }
        }
    }
    free(nat_hioam); free(nat_oam); free(nat_cgram); free(nat_vram); free(nat_wram);
}

static void lockstep_sub(Cpu* cpu, uint8_t ret_k, uint16_t ret_pc, uint16_t ret_sp, Fb96RecompFn fn) {
    uint8_t b = cpu->k;
    uint16_t pc = cpu->pc;
    int state_sz = snes_saveState(s_snes, NULL);
    uint8_t* saved = (uint8_t*)malloc((size_t)state_sz);
    snes_saveState(s_snes, saved);

    s_lockstepInterrupted = false;
    s_lockstepActive = true;
    s_depth++;
    fn(cpu);
    s_depth--;
    if (!call_frame_popped(cpu, ret_k, ret_pc, ret_sp)) {
        finish_sub_interp(cpu, ret_k, ret_pc, ret_sp);
    }
    s_lockstepActive = false;

    if (s_lockstepInterrupted) {
        g_fb96Stats.lockstep_skipped++;
        free(saved);
        return;
    }
    lockstep_compare_against_ref(cpu, b, pc, saved, state_sz);
    free(saved);
}

static void lockstep_hook(Cpu* cpu, uint16_t entry_sp, Fb96RecompFn fn) {
    uint8_t b = cpu->k;
    uint16_t pc = cpu->pc;
    int state_sz = snes_saveState(s_snes, NULL);
    uint8_t* saved = (uint8_t*)malloc((size_t)state_sz);
    snes_saveState(s_snes, saved);

    s_lockstepInterrupted = false;
    s_lockstepActive = true;
    s_depth++;
    fn(cpu);
    s_depth--;
    s_lockstepActive = false;

    /* Only compare hook-dispatched functions that popped a stack frame (RTS/RTL/RTI),
     * ensuring (nat.k, nat.pc, nat.sp) could not have been visited earlier in the routine. */
    bool popped = FB96_IS_CPU_STACK(entry_sp) && FB96_IS_CPU_STACK(cpu->sp) && cpu->sp > entry_sp;
    if (s_lockstepInterrupted || !popped) {
        g_fb96Stats.lockstep_skipped++;
        free(saved);
        return;
    }
    lockstep_compare_against_ref(cpu, b, pc, saved, state_sz);
    free(saved);
}

void fb96_register_manifest(const Fb96RecompEntry* entries, size_t count) {
    if (!s_head) s_head = (uint32_t*)calloc((size_t)64 * 0x8000, sizeof(uint32_t));
    else memset(s_head, 0, (size_t)64 * 0x8000 * sizeof(uint32_t));
    if (!s_checks) s_checks = (uint16_t*)calloc((size_t)64 * 0x8000, sizeof(uint16_t));
    free(s_next);
    s_next = (uint32_t*)calloc(count ? count : 1, sizeof(uint32_t));
    s_manifest = entries;
    s_manifestCount = count;
    const char* env_lo = getenv("FB96_FN_LO");
    const char* env_hi = getenv("FB96_FN_HI");
    s_rangeFilter = (env_lo != NULL || env_hi != NULL);
    size_t lo = env_lo ? (size_t)strtoul(env_lo, NULL, 10) : 0;
    size_t hi = env_hi ? (size_t)strtoul(env_hi, NULL, 10) : count;
    for (size_t i = 0; i < count; i++) {
        if (i < lo || i >= hi) continue;
        if (entries[i].addr < 0x8000u) continue;
        uint32_t slot = ((uint32_t)(entries[i].bank & 0x3Fu) << 15) | (entries[i].addr - 0x8000u);
        s_next[i] = s_head[slot];
        s_head[slot] = (uint32_t)(i + 1);
    }
    if (getenv("FB96_PROFILE_INTERP") && !s_interpHits) {
        s_interpHits = (uint64_t*)calloc((size_t)64 * 0x8000, sizeof(uint64_t));
    }
    g_cpuRecompHook = fb96_cpu_hook;
}

void fb96_set_lockstep_validation(bool enabled, uint32_t max_checks_per_func) {
    s_lockstepEnabled = enabled;
    s_maxChecks = max_checks_per_func;
    if (!s_checks) s_checks = (uint16_t*)calloc((size_t)64 * 0x8000, sizeof(uint16_t));
}

void fb96_set_lockstep_start_frame(uint64_t start_frame) {
    s_lockstepStartFrame = start_frame;
}

const char* fb96_runtime_rom_sha256(void) {
    return s_romSha256;
}

bool fb96_runtime_init(Snes* snes, const char* rom_path, char* err_buf, size_t err_cap) {
    s_snes = snes;
    FILE* f = fopen(rom_path, "rb");
    if (!f) { snprintf(err_buf, err_cap, "Nao foi possivel abrir a ROM: %s", rom_path); return false; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0x8000) { fclose(f); snprintf(err_buf, err_cap, "Arquivo ROM invalido (%ld bytes)", sz); return false; }
    uint8_t* raw = (uint8_t*)malloc((size_t)sz);
    if (fread(raw, 1, (size_t)sz, f) != (size_t)sz) { free(raw); fclose(f); snprintf(err_buf, err_cap, "Erro de leitura da ROM"); return false; }
    fclose(f);
    const uint8_t* img = raw;
    size_t len = (size_t)sz;
    if ((len % 1024u) == 512u) { img += 512; len -= 512; }
    sha256_compute(img, len, s_romSha256);
    printf("[FB96 Runtime] ROM carregada (%zu bytes) | SHA-256: %s\n", len, s_romSha256);
    /* Explicit FastROM LoROM, 0 SRAM, NTSC: the TEG header is zeroed/patched, generic parsers misread it. */
    cart_load(snes->cart, 1, (uint8_t*)img, (int)len, 0);
    snes_reset(snes, true);
    snes->palTiming = false;
    free(raw);
    return true;
}
