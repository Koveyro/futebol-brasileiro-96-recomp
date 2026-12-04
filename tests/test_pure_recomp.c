/*
 * test_pure_recomp.c - unit tests that run the generated native C against an isolated
 * flat mock bus (no 65816 interpreter, no SNES hardware).
 */
#undef NDEBUG
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "fb96/recomp_runtime.h"
#include "fb96_recomp_generated.h"

typedef struct MockBus {
    uint8_t wram[0x20000];
    uint8_t ppu_regs[0x40];
    uint8_t apu_ports[4];
    uint8_t hvbjoy;
    uint32_t vram_writes;
    uint16_t last_vram_addr;
} MockBus;

static uint8_t mock_read(void* ctx, uint32_t adr) {
    MockBus* b = (MockBus*)ctx;
    uint8_t bank = (uint8_t)((adr >> 16) & 0xFFu);
    uint16_t off = (uint16_t)(adr & 0xFFFFu);
    if (bank == 0x7Eu || bank == 0x7Fu) return b->wram[((uint32_t)(bank - 0x7Eu) << 16) | off];
    if (bank <= 0x3Fu || (bank >= 0x80u && bank <= 0xBFu)) {
        if (off < 0x2000u) return b->wram[off];
        if (off == 0x4212u) return b->hvbjoy;
        if (off >= 0x2140u && off <= 0x2143u) return b->apu_ports[off - 0x2140u];
    }
    return 0u;
}

static void mock_write(void* ctx, uint32_t adr, uint8_t val) {
    MockBus* b = (MockBus*)ctx;
    uint8_t bank = (uint8_t)((adr >> 16) & 0xFFu);
    uint16_t off = (uint16_t)(adr & 0xFFFFu);
    if (bank == 0x7Eu || bank == 0x7Fu) { b->wram[((uint32_t)(bank - 0x7Eu) << 16) | off] = val; return; }
    if (bank <= 0x3Fu || (bank >= 0x80u && bank <= 0xBFu)) {
        if (off < 0x2000u) b->wram[off] = val;
        else if (off >= 0x2100u && off < 0x2140u) {
            b->ppu_regs[off - 0x2100u] = val;
            if (off == 0x2116u) b->last_vram_addr = (uint16_t)((b->last_vram_addr & 0xFF00u) | val);
            if (off == 0x2117u) b->last_vram_addr = (uint16_t)((b->last_vram_addr & 0x00FFu) | ((uint16_t)val << 8));
            if (off == 0x2118u || off == 0x2119u) b->vram_writes++;
        } else if (off >= 0x2140u && off <= 0x2143u) b->apu_ports[off - 0x2140u] = val;
    }
}

static void mock_idle(void* ctx, bool waiting) { (void)ctx; (void)waiting; }

static void init_pure_cpu(Cpu* cpu, MockBus* bus) {
    memset(cpu, 0, sizeof(*cpu));
    memset(bus, 0, sizeof(*bus));
    cpu->mem = bus; cpu->read = mock_read; cpu->write = mock_write; cpu->idle = mock_idle;
    cpu->sp = 0x01AFu; cpu->db = 0x81u; cpu->k = 0x80u;
}

static void wr16_wram(MockBus* b, uint32_t off, uint16_t v) {
    b->wram[off] = (uint8_t)(v & 0xFFu);
    b->wram[off + 1u] = (uint8_t)(v >> 8);
}

static uint16_t rd16_wram(const MockBus* b, uint32_t off) {
    return (uint16_t)(b->wram[off] | ((uint16_t)b->wram[off + 1u] << 8));
}

static Fb96RecompFn fb96_find_fn_manifest(uint8_t bank, uint16_t addr, bool mf, bool xf) {
    for (size_t i = 0; i < g_fb96ManifestCount; i++) {
        const Fb96RecompEntry* e = &g_fb96Manifest[i];
        if (e->bank == bank && e->addr == addr && (e->m == 2 || e->m == (uint8_t)mf) && (e->x == 2 || e->x == (uint8_t)xf))
            return e->fn;
    }
    return NULL;
}

#define FIND(bank, addr, mf, xf) ({ Fb96RecompFn f_ = fb96_find_fn_manifest((bank), (addr), (mf), (xf)); assert(f_ != NULL); f_; })

int main(void) {
    Cpu cpu; MockBus bus; int passed = 0;

    /* 1: $80:8604 4-player joypad decoder */
    init_pure_cpu(&cpu, &bus);
    bus.wram[0x20] = 0x00; bus.wram[0x21] = 0x80;
    bus.wram[0x10] = 0x00; bus.wram[0x11] = 0x90;
    bus.wram[0x12] = 0x80; bus.wram[0x13] = 0x00;
    bus.wram[0x14] = 0x81; bus.wram[0x15] = 0x00;
    fb96_push8(&cpu, 0x80u); fb96_push16(&cpu, 0x8169u);
    cpu.mf = false; cpu.xf = false;
    FIND(0x80, 0x8604, false, false)(&cpu);
    assert(rd16_wram(&bus, 0x20) == 0x9000u && rd16_wram(&bus, 0x28) == 0x1000u);
    assert(rd16_wram(&bus, 0x2A) == 0x0080u && rd16_wram(&bus, 0x24) == 0x0000u);
    assert(rd16_wram(&bus, 0xF8) == 0x1080u && cpu.pc == 0x816Au);
    printf("[PASS] Test 1: $80:8604 joypad decoder (1P-4P + signature filter)\n"); passed++;

    /* 2: $80:8232 PPU shadow sync via DP=$2100 */
    init_pure_cpu(&cpu, &bus);
    bus.wram[0x1EA4] = 0x09u; bus.wram[0x1EA6] = 0x03u; bus.wram[0x1EBE] = 0x17u;
    fb96_push16(&cpu, 0x8150u);
    FIND(0x80, 0x8232, false, false)(&cpu);
    assert(bus.ppu_regs[0x05] == 0x09u && bus.ppu_regs[0x01] == 0x03u && bus.ppu_regs[0x2C] == 0x17u);
    assert(cpu.dp == 0x0000u && cpu.pc == 0x8151u);
    printf("[PASS] Test 2: $80:8232 PPU shadow sync\n"); passed++;

    /* 3: $80:8319 weather sub-pixel scroll */
    init_pure_cpu(&cpu, &bus);
    bus.wram[0x1E66] = 0x01u;
    bus.wram[0x13BE] = 0x00u; bus.wram[0x13BF] = 0x80u;
    bus.wram[0x13C0] = 0x10u; bus.wram[0x13C1] = 0x00u;
    fb96_push16(&cpu, 0x82AEu);
    FIND(0x80, 0x8319, false, false)(&cpu);
    assert(rd16_wram(&bus, 0x13C0) == 0x0011u && cpu.pc == 0x82AFu);
    printf("[PASS] Test 3: $80:8319 BG2 weather scroll carry\n"); passed++;

    /* 4: $80:BE95 APU command queue pump */
    init_pure_cpu(&cpu, &bus);
    bus.wram[0x004C] = 0x00u; bus.wram[0x004E] = 0x02u; bus.wram[0x004F] = 0x03u; bus.wram[0xE682] = 0x3Au;
    fb96_push8(&cpu, 0x80u); fb96_push16(&cpu, 0x8173u);
    FIND(0x80, 0xBE95, false, false)(&cpu);
    assert(bus.apu_ports[0] == 0x3Au && bus.wram[0x004E] == 0x03u && bus.wram[0x004C] == 0x3Au);
    printf("[PASS] Test 4: $80:BE95 SPC700 command queue\n"); passed++;

    /* 5: $80:9FEE VRAM clear */
    init_pure_cpu(&cpu, &bus);
    cpu.x = 0x2000u; cpu.y = 0x000Fu;
    fb96_push8(&cpu, 0x80u); fb96_push16(&cpu, 0x805Du);
    FIND(0x80, 0x9FEE, false, false)(&cpu);
    assert(bus.last_vram_addr == 0x2000u && bus.vram_writes == 32u);
    printf("[PASS] Test 5: $80:9FEE VRAM clear\n"); passed++;

    /* 6: generic ALU/flags: ADC/SBC/CMP/shift helpers vs known 65816 results */
    init_pure_cpu(&cpu, &bus);
    cpu.a = 0x00F0u; cpu.c = false; cpu.d = false;
    fb96_adc(&cpu, true, 0x20u);
    assert((cpu.a & 0xFFu) == 0x10u && cpu.c && !cpu.z && !cpu.n);
    cpu.a = 0x0050u; cpu.c = true;
    fb96_sbc(&cpu, true, 0x60u);
    assert((cpu.a & 0xFFu) == 0xF0u && !cpu.c && cpu.n);
    cpu.a = 0x8001u; cpu.c = false;
    fb96_acc_op(&cpu, false, FB96_ROL);
    assert(cpu.a == 0x0002u && cpu.c);
    cpu.d = true; cpu.a = 0x0019u; cpu.c = false;
    fb96_adc(&cpu, true, 0x01u);
    assert((cpu.a & 0xFFu) == 0x20u);
    printf("[PASS] Test 6: ALU helpers (binary/BCD ADC, SBC, ROL)\n"); passed++;

    /* 7: $80:DCA9 Isometric Pitch Projection (ScreenY = CamY+WorldY, ScreenX = CamX+WorldX-ScreenY) */
    init_pure_cpu(&cpu, &bus);
    wr16_wram(&bus, 0x0098, 0x0120u); /* CamX */
    wr16_wram(&bus, 0x009A, 0x0040u); /* CamY */
    cpu.dp = 0x0400u;                 /* Ball entity DP */
    wr16_wram(&bus, 0x0408, 0x0210u); /* Ball World X */
    wr16_wram(&bus, 0x040C, 0x0050u); /* Ball World Y */
    fb96_push8(&cpu, 0x83u); fb96_push16(&cpu, 0x877Au);
    FIND(0x80, 0xDCA9, false, false)(&cpu);
    assert(rd16_wram(&bus, 0x042C) == 0x0090u); /* 0x0040 + 0x0050 */
    assert(rd16_wram(&bus, 0x042A) == 0x02A0u); /* 0x0120 + 0x0210 - 0x0090 */
    assert(cpu.k == 0x83u && cpu.pc == 0x877Bu);
    printf("[PASS] Test 7: $80:DCA9 isometric pitch camera projection\n"); passed++;

    /* 8: $80:947E Overlapping-Instruction OAM Metasprite Unpacker ($94E7 CMP long over $94E8 STZ) */
    init_pure_cpu(&cpu, &bus);
    cpu.a = 0x0000u;
    cpu.y = 0x1000u;                  /* Destination metasprite slot $7E:1000 */
    bus.wram[0xC000] = 0x01u;         /* 1 metasprite header byte */
    wr16_wram(&bus, 0xC001, 0x0002u); /* Stride = 2 sub-sprites */
    bus.wram[0xC003] = 0x02u;         /* Metasprite 0 has 2 sub-sprites (must NOT be zeroed by $94E8!) */
    bus.wram[0xC004] = 0x00u;         /* End marker */
    bus.wram[0xC006] = 0x14u;         /* X offset */
    bus.wram[0xC008] = 0x28u;         /* Y offset */
    bus.wram[0xC00A] = 0x10u;         /* Attr byte */
    fb96_push8(&cpu, 0x80u); fb96_push16(&cpu, 0x9000u);
    FIND(0x80, 0x947E, false, false)(&cpu);
    assert(bus.wram[0x1000] == 0x02u); /* Proves $94E7 jumped to $94EB instead of executing $94E8 STZ! */
    assert(cpu.pc == 0x9001u);
    printf("[PASS] Test 8: $80:947E OAM metasprite unpacker (byte-skip overlap guard)\n"); passed++;

    /* 9: $80:9B04 Y-Depth Entity Painter's Sorter ($0400 Ball + $0500..$1A00 22 Players -> $1D40/$1DA0) */
    init_pure_cpu(&cpu, &bus);
    /* Hide all entities by default (+0x1E = 1, +0xBE = 1), then expose Ball ($0400), P1 GK ($0500), P2 FW ($1A00) */
    for (uint32_t p = 0x0400u; p <= 0x1A00u; p += 0x0100u) {
        wr16_wram(&bus, p + 0x1Eu, 1u);
        wr16_wram(&bus, p + 0xBEu, 1u);
    }
    wr16_wram(&bus, 0x041E, 0u); wr16_wram(&bus, 0x0412, 0x0140u); /* Ball visible, depth 0x0140 */
    wr16_wram(&bus, 0x051E, 0u); wr16_wram(&bus, 0x0512, 0x0090u); /* P1 GK visible, depth 0x0090 */
    wr16_wram(&bus, 0x1A1E, 0u); wr16_wram(&bus, 0x1A12, 0x0220u); /* P2 #11 visible, depth 0x0220 */
    fb96_push16(&cpu, 0x95A6u);
    FIND(0x80, 0x9B04, false, false)(&cpu);
    /* Verify the 3 visible entities are sorted by $80:9B04 in descending Y-depth ($1A00, $0400, $0500, 0) */
    uint16_t e0 = rd16_wram(&bus, 0x1D40), e1 = rd16_wram(&bus, 0x1D42), e2 = rd16_wram(&bus, 0x1D44), e3 = rd16_wram(&bus, 0x1D46);
    assert(e0 == 0x1A00u && e1 == 0x0400u && e2 == 0x0500u && e3 == 0x0000u);
    assert(cpu.dp == 0x0000u && cpu.pc == 0x95A7u);
    printf("[PASS] Test 9: $80:9B04 Y-depth entity sorter ($%04X -> $%04X -> $%04X)\n", e0, e1, e2); passed++;

    printf("\n=== PURE RECOMPILED C SUITE: %d/9 TESTS PASSED (0 INTERPRETER CYCLES) ===\n", passed);
    return 0;
}
