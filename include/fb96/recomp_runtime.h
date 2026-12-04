#ifndef FB96_RECOMP_RUNTIME_H
#define FB96_RECOMP_RUNTIME_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "cpu.h"
#include "snes.h"

typedef void (*Fb96RecompFn)(Cpu* cpu);

/* m / x: 0 = entered with 16-bit, 1 = 8-bit, 2 = valid for any width */
typedef struct Fb96RecompEntry {
    uint8_t      bank;
    uint16_t     addr;
    uint8_t      m, x;
    uint8_t      noreturn;
    Fb96RecompFn fn;
    const char*  name;
} Fb96RecompEntry;

typedef struct Fb96Stats {
    uint64_t native_calls;
    uint64_t native_insns;
    uint64_t native_idle_insns;
    uint64_t interp_insns;
    uint64_t lockstep_checked;
    uint64_t lockstep_passed;
    uint64_t lockstep_failed;
    uint64_t lockstep_skipped;
    uint64_t frames_rendered;
} Fb96Stats;

extern Fb96Stats g_fb96Stats;

bool fb96_runtime_init(Snes* snes, const char* rom_path, char* err_buf, size_t err_cap);
const char* fb96_runtime_rom_sha256(void);
void fb96_register_manifest(const Fb96RecompEntry* entries, size_t count);
void fb96_set_lockstep_validation(bool enabled, uint32_t max_checks_per_func);
void fb96_set_lockstep_start_frame(uint64_t start_frame);
void fb96_enable_trace(void);
void fb96_write_trace(const char* path);
void fb96_dump_interp_hotspots(size_t top_n);
Fb96RecompFn fb96_find_fn(uint8_t bank, uint16_t addr, bool mf, bool xf);

/* run-time services used by generated code */
void fb96_call_sub(Cpu* cpu, uint8_t ret_k, uint16_t ret_pc, uint16_t ret_sp, Fb96RecompFn static_fn);
void fb96_tail_jump(Cpu* cpu, Fb96RecompFn static_fn);
void fb96_service_interrupt(Cpu* cpu, uint8_t bank, uint16_t resume);
void fb96_fetch_cycles(Cpu* cpu, int bytes);
bool fb96_in_vblank(void);
uint32_t fb96_frame_no(void);
bool fb96_yield_main_loop(Cpu* cpu, bool vbl0, uint32_t frm0, uint16_t resume_pc);
void fb96_adc(Cpu* cpu, bool w8, uint16_t v);
void fb96_sbc(Cpu* cpu, bool w8, uint16_t v);

#define FB96_PENDING(c) ((c)->nmiWanted || ((c)->irqWanted && !(c)->i))
#define FB96_I(c, pc, sz) do { \
    if (FB96_PENDING(c)) fb96_service_interrupt((c), (c)->k, (pc)); \
    g_fb96Stats.native_insns++; \
    fb96_fetch_cycles((c), (sz)); \
} while (0)
#define FB96_I_MAIN(c, vbl0, frm0, pc, sz) do { \
    if (fb96_yield_main_loop((c), (vbl0), (frm0), (pc))) return; \
    g_fb96Stats.native_insns++; \
    fb96_fetch_cycles((c), (sz)); \
} while (0)
#define FB96_BACK(c, target) ((void)0)

/* ---------------------------------------------------------------- bus */
static inline void fb96_idle(Cpu* cpu) { if (cpu->idle) cpu->idle(cpu->mem, false); }

static inline uint8_t fb96_rd8(Cpu* cpu, uint32_t adr) { return cpu->read(cpu->mem, adr & 0xFFFFFFu); }
static inline uint16_t fb96_rd16(Cpu* cpu, uint32_t adr) {
    uint8_t lo = cpu->read(cpu->mem, adr & 0xFFFFFFu);
    uint8_t hi = cpu->read(cpu->mem, (adr + 1u) & 0xFFFFFFu);
    return (uint16_t)(lo | ((uint16_t)hi << 8));
}
static inline uint16_t fb96_rd16_b0(Cpu* cpu, uint16_t adr) {
    uint8_t lo = cpu->read(cpu->mem, (uint32_t)adr);
    uint8_t hi = cpu->read(cpu->mem, (uint32_t)(uint16_t)(adr + 1u));
    return (uint16_t)(lo | ((uint16_t)hi << 8));
}
static inline uint16_t fb96_rd16_bank(Cpu* cpu, uint8_t bank, uint16_t adr) {
    uint32_t base = (uint32_t)bank << 16;
    uint8_t lo = cpu->read(cpu->mem, base | adr);
    uint8_t hi = cpu->read(cpu->mem, base | (uint16_t)(adr + 1u));
    return (uint16_t)(lo | ((uint16_t)hi << 8));
}
static inline uint16_t fb96_rd(Cpu* cpu, bool w8, uint32_t adr) { return w8 ? fb96_rd8(cpu, adr) : fb96_rd16(cpu, adr); }
static inline uint16_t fb96_rd_b0(Cpu* cpu, bool w8, uint16_t adr) { return w8 ? fb96_rd8(cpu, adr) : fb96_rd16_b0(cpu, adr); }

static inline void fb96_wr8(Cpu* cpu, uint32_t adr, uint8_t val) {
    uint32_t a24 = adr & 0xFFFFFFu;
    cpu->write(cpu->mem, a24, val);
    /* Writing MDMAEN ($420B) halts the real CPU until GPDMA finishes. The hardware
     * backend arms a 2-step state machine that normally advances on opcode fetches. */
    if ((a24 & 0xFFFFu) == 0x420Bu && val != 0u) {
        uint8_t bank = (uint8_t)(a24 >> 16);
        if ((bank <= 0x3Fu || (bank >= 0x80u && bank <= 0xBFu)) && cpu->idle) {
            cpu->idle(cpu->mem, false);
            cpu->idle(cpu->mem, false);
        }
    }
}
static inline void fb96_wr16(Cpu* cpu, uint32_t adr, uint16_t val) {
    fb96_wr8(cpu, adr, (uint8_t)(val & 0xFFu));
    fb96_wr8(cpu, adr + 1u, (uint8_t)(val >> 8));
}
static inline void fb96_wr16_b0(Cpu* cpu, uint16_t adr, uint16_t val) {
    fb96_wr8(cpu, adr, (uint8_t)(val & 0xFFu));
    fb96_wr8(cpu, (uint16_t)(adr + 1u), (uint8_t)(val >> 8));
}
static inline void fb96_wr(Cpu* cpu, bool w8, uint32_t adr, uint16_t v) {
    if (w8) fb96_wr8(cpu, adr, (uint8_t)v); else fb96_wr16(cpu, adr, v);
}
static inline void fb96_wr_b0(Cpu* cpu, bool w8, uint16_t adr, uint16_t v) {
    if (w8) fb96_wr8(cpu, adr, (uint8_t)v); else fb96_wr16_b0(cpu, adr, v);
}

/* ------------------------------------------------- effective addresses */
static inline uint16_t fb96_ea_dp(Cpu* c, uint8_t o) { if (c->dp & 0xFFu) fb96_idle(c); return (uint16_t)(c->dp + o); }
static inline uint16_t fb96_ea_dpx(Cpu* c, uint8_t o) { if (c->dp & 0xFFu) fb96_idle(c); fb96_idle(c); return (uint16_t)(c->dp + o + c->x); }
static inline uint16_t fb96_ea_dpy(Cpu* c, uint8_t o) { if (c->dp & 0xFFu) fb96_idle(c); fb96_idle(c); return (uint16_t)(c->dp + o + c->y); }
static inline uint32_t fb96_ea_ind(Cpu* c, uint8_t o) {
    uint16_t p = fb96_rd16_b0(c, fb96_ea_dp(c, o));
    return (((uint32_t)c->db << 16) + p) & 0xFFFFFFu;
}
static inline uint32_t fb96_ea_indx(Cpu* c, uint8_t o) {
    uint16_t p = fb96_rd16_b0(c, fb96_ea_dpx(c, o));
    return (((uint32_t)c->db << 16) + p) & 0xFFFFFFu;
}
static inline uint32_t fb96_ea_indy(Cpu* c, uint8_t o) {
    uint16_t p = fb96_rd16_b0(c, fb96_ea_dp(c, o));
    return (((uint32_t)c->db << 16) + p + c->y) & 0xFFFFFFu;
}
static inline uint32_t fb96_ea_indl(Cpu* c, uint8_t o) {
    uint16_t a = fb96_ea_dp(c, o);
    uint32_t lo = fb96_rd16_b0(c, a);
    uint32_t hi = fb96_rd8(c, (uint16_t)(a + 2u));
    return lo | (hi << 16);
}
static inline uint32_t fb96_ea_indly(Cpu* c, uint8_t o) { return (fb96_ea_indl(c, o) + c->y) & 0xFFFFFFu; }
static inline uint16_t fb96_ea_sr(Cpu* c, uint8_t o) { fb96_idle(c); return (uint16_t)(c->sp + o); }
static inline uint32_t fb96_ea_sry(Cpu* c, uint8_t o) {
    uint16_t p = fb96_rd16_b0(c, fb96_ea_sr(c, o));
    fb96_idle(c);
    return (((uint32_t)c->db << 16) + p + c->y) & 0xFFFFFFu;
}
static inline uint32_t fb96_ea_abs(Cpu* c, uint16_t a) { return ((uint32_t)c->db << 16) | a; }
static inline uint32_t fb96_ea_absx(Cpu* c, uint16_t a) { return (((uint32_t)c->db << 16) + a + c->x) & 0xFFFFFFu; }
static inline uint32_t fb96_ea_absy(Cpu* c, uint16_t a) { return (((uint32_t)c->db << 16) + a + c->y) & 0xFFFFFFu; }
static inline uint32_t fb96_ea_longx(Cpu* c, uint32_t a) { return (a + c->x) & 0xFFFFFFu; }

/* ------------------------------------------------------------ flags */
static inline void fb96_nz(Cpu* c, bool w8, uint16_t v) {
    if (w8) { c->z = (v & 0xFFu) == 0u; c->n = (v & 0x80u) != 0u; }
    else    { c->z = v == 0u;           c->n = (v & 0x8000u) != 0u; }
}
static inline uint8_t fb96_get_p(const Cpu* cpu) {
    return (uint8_t)((cpu->n ? 0x80u : 0u) | (cpu->v ? 0x40u : 0u) | (cpu->mf ? 0x20u : 0u) | (cpu->xf ? 0x10u : 0u) |
                     (cpu->d ? 0x08u : 0u) | (cpu->i ? 0x04u : 0u) | (cpu->z ? 0x02u : 0u) | (cpu->c ? 0x01u : 0u));
}
static inline void fb96_set_p(Cpu* cpu, uint8_t val) {
    cpu->n = (val & 0x80u) != 0u; cpu->v = (val & 0x40u) != 0u; cpu->mf = (val & 0x20u) != 0u; cpu->xf = (val & 0x10u) != 0u;
    cpu->d = (val & 0x08u) != 0u; cpu->i = (val & 0x04u) != 0u; cpu->z = (val & 0x02u) != 0u; cpu->c = (val & 0x01u) != 0u;
    if (cpu->e) { cpu->mf = true; cpu->xf = true; cpu->sp = (cpu->sp & 0xFFu) | 0x0100u; }
    if (cpu->xf) { cpu->x &= 0xFFu; cpu->y &= 0xFFu; }
}
static inline void fb96_rep(Cpu* c, uint8_t mask) { fb96_set_p(c, (uint8_t)(fb96_get_p(c) & ~mask)); fb96_idle(c); }
static inline void fb96_sep(Cpu* c, uint8_t mask) { fb96_set_p(c, (uint8_t)(fb96_get_p(c) | mask)); fb96_idle(c); }

/* ------------------------------------------------------------ stack */
static inline void fb96_push8(Cpu* c, uint8_t v) {
    fb96_wr8(c, c->sp, v);
    c->sp--;
    if (c->e) c->sp = (c->sp & 0xFFu) | 0x0100u;
}
static inline uint8_t fb96_pull8(Cpu* c) {
    c->sp++;
    if (c->e) c->sp = (c->sp & 0xFFu) | 0x0100u;
    return fb96_rd8(c, c->sp);
}
static inline void fb96_push16(Cpu* c, uint16_t v) { fb96_push8(c, (uint8_t)(v >> 8)); fb96_push8(c, (uint8_t)v); }
static inline uint16_t fb96_pull16(Cpu* c) { uint8_t lo = fb96_pull8(c); uint8_t hi = fb96_pull8(c); return (uint16_t)(lo | ((uint16_t)hi << 8)); }
static inline void fb96_rts(Cpu* c) { fb96_idle(c); fb96_idle(c); uint16_t r = fb96_pull16(c); fb96_idle(c); c->pc = (uint16_t)(r + 1u); }
static inline void fb96_rtl(Cpu* c) { fb96_idle(c); fb96_idle(c); uint16_t r = fb96_pull16(c); c->k = fb96_pull8(c); c->pc = (uint16_t)(r + 1u); }
static inline void fb96_rti(Cpu* c) { fb96_idle(c); fb96_idle(c); fb96_set_p(c, fb96_pull8(c)); c->pc = fb96_pull16(c); c->k = fb96_pull8(c); }

static inline void fb96_pha(Cpu* c, bool w8) { fb96_idle(c); if (w8) fb96_push8(c, (uint8_t)c->a); else fb96_push16(c, c->a); }
static inline void fb96_pla(Cpu* c, bool w8) {
    fb96_idle(c); fb96_idle(c);
    if (w8) { c->a = (uint16_t)((c->a & 0xFF00u) | fb96_pull8(c)); } else { c->a = fb96_pull16(c); }
    fb96_nz(c, w8, c->a);
}
static inline void fb96_phx(Cpu* c, bool w8) { fb96_idle(c); if (w8) fb96_push8(c, (uint8_t)c->x); else fb96_push16(c, c->x); }
static inline void fb96_phy(Cpu* c, bool w8) { fb96_idle(c); if (w8) fb96_push8(c, (uint8_t)c->y); else fb96_push16(c, c->y); }
static inline void fb96_plx(Cpu* c, bool w8) { fb96_idle(c); fb96_idle(c); c->x = w8 ? fb96_pull8(c) : fb96_pull16(c); fb96_nz(c, w8, c->x); }
static inline void fb96_ply(Cpu* c, bool w8) { fb96_idle(c); fb96_idle(c); c->y = w8 ? fb96_pull8(c) : fb96_pull16(c); fb96_nz(c, w8, c->y); }
static inline void fb96_php(Cpu* c) { fb96_idle(c); fb96_push8(c, fb96_get_p(c)); }
static inline void fb96_plp(Cpu* c) { fb96_idle(c); fb96_idle(c); fb96_set_p(c, fb96_pull8(c)); }
static inline void fb96_phd(Cpu* c) { fb96_idle(c); fb96_push16(c, c->dp); }
static inline void fb96_pld(Cpu* c) { fb96_idle(c); fb96_idle(c); c->dp = fb96_pull16(c); fb96_nz(c, false, c->dp); }
static inline void fb96_phk(Cpu* c) { fb96_idle(c); fb96_push8(c, c->k); }
static inline void fb96_phb(Cpu* c) { fb96_idle(c); fb96_push8(c, c->db); }
static inline void fb96_plb(Cpu* c) { fb96_idle(c); fb96_idle(c); c->db = fb96_pull8(c); fb96_nz(c, true, c->db); }

/* -------------------------------------------------------- transfers */
static inline void fb96_tax(Cpu* c, bool x8) { c->x = x8 ? (c->a & 0xFFu) : c->a; fb96_nz(c, x8, c->x); fb96_idle(c); }
static inline void fb96_tay(Cpu* c, bool x8) { c->y = x8 ? (c->a & 0xFFu) : c->a; fb96_nz(c, x8, c->y); fb96_idle(c); }
static inline void fb96_txa(Cpu* c, bool m8) { if (m8) c->a = (uint16_t)((c->a & 0xFF00u) | (c->x & 0xFFu)); else c->a = c->x; fb96_nz(c, m8, c->a); fb96_idle(c); }
static inline void fb96_tya(Cpu* c, bool m8) { if (m8) c->a = (uint16_t)((c->a & 0xFF00u) | (c->y & 0xFFu)); else c->a = c->y; fb96_nz(c, m8, c->a); fb96_idle(c); }
static inline void fb96_txy(Cpu* c, bool x8) { c->y = c->x; fb96_nz(c, x8, c->y); fb96_idle(c); }
static inline void fb96_tyx(Cpu* c, bool x8) { c->x = c->y; fb96_nz(c, x8, c->x); fb96_idle(c); }
static inline void fb96_tcd(Cpu* c) { c->dp = c->a; fb96_nz(c, false, c->dp); fb96_idle(c); }
static inline void fb96_tdc(Cpu* c) { c->a = c->dp; fb96_nz(c, false, c->a); fb96_idle(c); }
static inline void fb96_tcs(Cpu* c) { c->sp = c->e ? (uint16_t)((c->a & 0xFFu) | 0x0100u) : c->a; fb96_idle(c); }
static inline void fb96_tsc(Cpu* c) { c->a = c->sp; fb96_nz(c, false, c->a); fb96_idle(c); }
static inline void fb96_txs(Cpu* c) { c->sp = c->e ? (uint16_t)((c->x & 0xFFu) | 0x0100u) : c->x; fb96_idle(c); }
static inline void fb96_tsx(Cpu* c, bool x8) { c->x = x8 ? (c->sp & 0xFFu) : c->sp; fb96_nz(c, x8, c->x); fb96_idle(c); }
static inline void fb96_inx(Cpu* c, bool x8) { c->x = (uint16_t)(c->x + 1u); if (x8) c->x &= 0xFFu; fb96_nz(c, x8, c->x); fb96_idle(c); }
static inline void fb96_iny(Cpu* c, bool x8) { c->y = (uint16_t)(c->y + 1u); if (x8) c->y &= 0xFFu; fb96_nz(c, x8, c->y); fb96_idle(c); }
static inline void fb96_dex(Cpu* c, bool x8) { c->x = (uint16_t)(c->x - 1u); if (x8) c->x &= 0xFFu; fb96_nz(c, x8, c->x); fb96_idle(c); }
static inline void fb96_dey(Cpu* c, bool x8) { c->y = (uint16_t)(c->y - 1u); if (x8) c->y &= 0xFFu; fb96_nz(c, x8, c->y); fb96_idle(c); }
static inline void fb96_xba(Cpu* c) { c->a = (uint16_t)((c->a << 8) | (c->a >> 8)); fb96_nz(c, true, c->a); fb96_idle(c); fb96_idle(c); }

/* -------------------------------------------------------------- ALU */
static inline void fb96_lda(Cpu* c, bool w8, uint16_t v) { if (w8) c->a = (uint16_t)((c->a & 0xFF00u) | (v & 0xFFu)); else c->a = v; fb96_nz(c, w8, c->a); }
static inline void fb96_ldx(Cpu* c, bool w8, uint16_t v) { c->x = w8 ? (v & 0xFFu) : v; fb96_nz(c, w8, c->x); }
static inline void fb96_ldy(Cpu* c, bool w8, uint16_t v) { c->y = w8 ? (v & 0xFFu) : v; fb96_nz(c, w8, c->y); }
static inline void fb96_ora(Cpu* c, bool w8, uint16_t v) { if (w8) c->a = (uint16_t)((c->a & 0xFF00u) | ((c->a | v) & 0xFFu)); else c->a |= v; fb96_nz(c, w8, c->a); }
static inline void fb96_and(Cpu* c, bool w8, uint16_t v) { if (w8) c->a = (uint16_t)((c->a & 0xFF00u) | ((c->a & v) & 0xFFu)); else c->a &= v; fb96_nz(c, w8, c->a); }
static inline void fb96_eor(Cpu* c, bool w8, uint16_t v) { if (w8) c->a = (uint16_t)((c->a & 0xFF00u) | ((c->a ^ v) & 0xFFu)); else c->a ^= v; fb96_nz(c, w8, c->a); }
static inline void fb96_cmp(Cpu* c, bool w8, uint16_t reg, uint16_t v) {
    if (w8) { uint8_t r = (uint8_t)reg, q = (uint8_t)v; c->c = r >= q; fb96_nz(c, true, (uint8_t)(r - q)); }
    else    { c->c = reg >= v; fb96_nz(c, false, (uint16_t)(reg - v)); }
}
static inline void fb96_bit(Cpu* c, bool w8, uint16_t v) {
    if (w8) { c->z = ((c->a & v) & 0xFFu) == 0u; c->n = (v & 0x80u) != 0u; c->v = (v & 0x40u) != 0u; }
    else    { c->z = (c->a & v) == 0u; c->n = (v & 0x8000u) != 0u; c->v = (v & 0x4000u) != 0u; }
}
static inline void fb96_bit_imm(Cpu* c, bool w8, uint16_t v) { c->z = w8 ? (((c->a & v) & 0xFFu) == 0u) : ((c->a & v) == 0u); }

enum { FB96_ASL, FB96_LSR, FB96_ROL, FB96_ROR, FB96_INC, FB96_DEC, FB96_TSB, FB96_TRB };
static inline uint16_t fb96_shift(Cpu* c, bool w8, int op, uint16_t v) {
    uint16_t top = w8 ? 0x80u : 0x8000u;
    uint16_t mask = w8 ? 0xFFu : 0xFFFFu;
    uint16_t r = v;
    switch (op) {
    case FB96_ASL: c->c = (v & top) != 0u; r = (uint16_t)(v << 1); break;
    case FB96_LSR: c->c = (v & 1u) != 0u; r = (uint16_t)(v >> 1); break;
    case FB96_ROL: { bool nc = (v & top) != 0u; r = (uint16_t)((v << 1) | (c->c ? 1u : 0u)); c->c = nc; break; }
    case FB96_ROR: { bool nc = (v & 1u) != 0u; r = (uint16_t)((v >> 1) | (c->c ? top : 0u)); c->c = nc; break; }
    case FB96_INC: r = (uint16_t)(v + 1u); break;
    case FB96_DEC: r = (uint16_t)(v - 1u); break;
    default: break;
    }
    r &= mask;
    fb96_nz(c, w8, r);
    return r;
}
static inline void fb96_acc_op(Cpu* c, bool w8, int op) {
    uint16_t r = fb96_shift(c, w8, op, w8 ? (c->a & 0xFFu) : c->a);
    if (w8) c->a = (uint16_t)((c->a & 0xFF00u) | r); else c->a = r;
    fb96_idle(c);
}
static inline void fb96_rmw(Cpu* c, bool w8, uint32_t adr, int op) {
    uint16_t v = fb96_rd(c, w8, adr);
    fb96_idle(c);
    uint16_t r;
    if (op == FB96_TSB || op == FB96_TRB) {
        uint16_t mask = w8 ? 0xFFu : 0xFFFFu;
        c->z = ((c->a & v) & mask) == 0u;
        r = (op == FB96_TSB) ? (uint16_t)((v | c->a) & mask) : (uint16_t)(v & ~c->a & mask);
    } else {
        r = fb96_shift(c, w8, op, v);
    }
    if (w8) fb96_wr8(c, adr, (uint8_t)r);
    else { fb96_wr8(c, adr + 1u, (uint8_t)(r >> 8)); fb96_wr8(c, adr, (uint8_t)r); }
}
static inline void fb96_rmw_b0(Cpu* c, bool w8, uint16_t adr, int op) {
    uint16_t v = fb96_rd_b0(c, w8, adr);
    fb96_idle(c);
    uint16_t r;
    if (op == FB96_TSB || op == FB96_TRB) {
        uint16_t mask = w8 ? 0xFFu : 0xFFFFu;
        c->z = ((c->a & v) & mask) == 0u;
        r = (op == FB96_TSB) ? (uint16_t)((v | c->a) & mask) : (uint16_t)(v & ~c->a & mask);
    } else {
        r = fb96_shift(c, w8, op, v);
    }
    if (w8) fb96_wr8(c, adr, (uint8_t)r);
    else { fb96_wr8(c, (uint16_t)(adr + 1u), (uint8_t)(r >> 8)); fb96_wr8(c, adr, (uint8_t)r); }
}

static inline void fb96_mvn(Cpu* c, uint8_t dst, uint8_t src, uint16_t insn_pc) {
    for (;;) {
        c->db = dst;
        uint8_t b = fb96_rd8(c, ((uint32_t)src << 16) | c->x);
        fb96_wr8(c, ((uint32_t)dst << 16) | c->y, b);
        c->x = (uint16_t)(c->x + 1u); c->y = (uint16_t)(c->y + 1u);
        if (c->xf) { c->x &= 0xFFu; c->y &= 0xFFu; }
        fb96_idle(c); fb96_idle(c);
        c->a = (uint16_t)(c->a - 1u);
        if (c->a == 0xFFFFu) break;
        if (FB96_PENDING(c)) fb96_service_interrupt(c, c->k, insn_pc);
    }
}
static inline void fb96_mvp(Cpu* c, uint8_t dst, uint8_t src, uint16_t insn_pc) {
    for (;;) {
        c->db = dst;
        uint8_t b = fb96_rd8(c, ((uint32_t)src << 16) | c->x);
        fb96_wr8(c, ((uint32_t)dst << 16) | c->y, b);
        c->x = (uint16_t)(c->x - 1u); c->y = (uint16_t)(c->y - 1u);
        if (c->xf) { c->x &= 0xFFu; c->y &= 0xFFu; }
        fb96_idle(c); fb96_idle(c);
        c->a = (uint16_t)(c->a - 1u);
        if (c->a == 0xFFFFu) break;
        if (FB96_PENDING(c)) fb96_service_interrupt(c, c->k, insn_pc);
    }
}

#endif /* FB96_RECOMP_RUNTIME_H */
