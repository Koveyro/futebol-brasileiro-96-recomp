#!/usr/bin/env python3
"""
fb96_recomp.py - Static 65816 -> C17 recompiler for Futebol Brasileiro '96 (Etapa 2)

* Full 256-opcode 65816 decoder/emitter.
* Automatic function discovery: roots (NMI, IRQ, seeds, traced call/jump targets)
  + every direct JSR/JSL/JML target reachable from them.
* Abstract interpretation of the M/X flags (+ PHP/PLP stack). Unknown widths are
  resolved at run time from cpu->mf / cpu->xf; only immediates need a static width.
* Exact call/tail-jump/unwind semantics:
  - JSR/JSL pass (ret_k, ret_pc, ret_sp) to fb96_call_sub, which completes the
    subroutine even across indirect tail jumps, Konami $80:B3FA coroutines, and
    TCS OAM stack relocation ($01E0..$03FF).
  - Indirect/cross-bank tail jumps use fb96_tail_jump without corrupting caller frames.
"""
import argparse, hashlib, os, struct, sys, threading
from collections import deque, Counter

EXPECTED_SHA256 = "1ba757806c40daa996e93649e6e25f0e8b772566713771ece132620986521c7a"
NUM_PARTS = 16

# ----------------------------------------------------------------- opcode table
OPS = {}
def _add(op, mn, mode):
    assert op not in OPS, hex(op)
    OPS[op] = (mn, mode)

_alu = [('ORA',0x00),('AND',0x20),('EOR',0x40),('ADC',0x60),('STA',0x80),('LDA',0xA0),('CMP',0xC0),('SBC',0xE0)]
_alu_modes = {0x01:'indx',0x03:'sr',0x05:'dp',0x07:'indl',0x09:'immM',0x0D:'abs',0x0F:'long',
              0x11:'indy',0x12:'ind',0x13:'sry',0x15:'dpx',0x17:'indly',0x19:'absy',0x1D:'absx',0x1F:'longx'}
for _mn, _b in _alu:
    for _o, _m in _alu_modes.items():
        if _mn == 'STA' and _m == 'immM':
            continue
        _add(_b + _o, _mn, _m)
for _mn, _b in [('ASL',0x00),('ROL',0x20),('LSR',0x40),('ROR',0x60)]:
    _add(_b+0x06,_mn,'dp'); _add(_b+0x0A,_mn,'acc'); _add(_b+0x0E,_mn,'abs')
    _add(_b+0x16,_mn,'dpx'); _add(_b+0x1E,_mn,'absx')
_add(0xE6,'INC','dp'); _add(0xEE,'INC','abs'); _add(0xF6,'INC','dpx'); _add(0xFE,'INC','absx'); _add(0x1A,'INC','acc')
_add(0xC6,'DEC','dp'); _add(0xCE,'DEC','abs'); _add(0xD6,'DEC','dpx'); _add(0xDE,'DEC','absx'); _add(0x3A,'DEC','acc')
_add(0xA2,'LDX','immX'); _add(0xA6,'LDX','dp'); _add(0xAE,'LDX','abs'); _add(0xB6,'LDX','dpy'); _add(0xBE,'LDX','absy')
_add(0xA0,'LDY','immX'); _add(0xA4,'LDY','dp'); _add(0xAC,'LDY','abs'); _add(0xB4,'LDY','dpx'); _add(0xBC,'LDY','absx')
_add(0x86,'STX','dp'); _add(0x8E,'STX','abs'); _add(0x96,'STX','dpy')
_add(0x84,'STY','dp'); _add(0x8C,'STY','abs'); _add(0x94,'STY','dpx')
_add(0x64,'STZ','dp'); _add(0x74,'STZ','dpx'); _add(0x9C,'STZ','abs'); _add(0x9E,'STZ','absx')
_add(0xE0,'CPX','immX'); _add(0xE4,'CPX','dp'); _add(0xEC,'CPX','abs')
_add(0xC0,'CPY','immX'); _add(0xC4,'CPY','dp'); _add(0xCC,'CPY','abs')
_add(0x24,'BIT','dp'); _add(0x2C,'BIT','abs'); _add(0x34,'BIT','dpx'); _add(0x3C,'BIT','absx'); _add(0x89,'BIT','immM')
_add(0x04,'TSB','dp'); _add(0x0C,'TSB','abs'); _add(0x14,'TRB','dp'); _add(0x1C,'TRB','abs')
for _o, _mn in [(0x10,'BPL'),(0x30,'BMI'),(0x50,'BVC'),(0x70,'BVS'),(0x90,'BCC'),(0xB0,'BCS'),(0xD0,'BNE'),(0xF0,'BEQ'),(0x80,'BRA')]:
    _add(_o,_mn,'rel8')
_add(0x82,'BRL','rel16'); _add(0x62,'PER','rel16')
for _o, _mn in [(0x18,'CLC'),(0x38,'SEC'),(0x58,'CLI'),(0x78,'SEI'),(0xB8,'CLV'),(0xD8,'CLD'),(0xF8,'SED'),
                (0x1B,'TCS'),(0x3B,'TSC'),(0x5B,'TCD'),(0x7B,'TDC'),(0x9B,'TXY'),(0xBB,'TYX'),(0xAA,'TAX'),(0xA8,'TAY'),
                (0x8A,'TXA'),(0x98,'TYA'),(0x9A,'TXS'),(0xBA,'TSX'),(0xCA,'DEX'),(0x88,'DEY'),(0xE8,'INX'),(0xC8,'INY'),
                (0xEA,'NOP'),(0xEB,'XBA'),(0xFB,'XCE'),(0x48,'PHA'),(0x68,'PLA'),(0xDA,'PHX'),(0xFA,'PLX'),(0x5A,'PHY'),
                (0x7A,'PLY'),(0x08,'PHP'),(0x28,'PLP'),(0x0B,'PHD'),(0x2B,'PLD'),(0x4B,'PHK'),(0x8B,'PHB'),(0xAB,'PLB'),
                (0x60,'RTS'),(0x6B,'RTL'),(0x40,'RTI'),(0xCB,'WAI'),(0xDB,'STP')]:
    _add(_o,_mn,'imp')
_add(0xF4,'PEA','abs'); _add(0xD4,'PEI','dp')
_add(0x20,'JSR','abs'); _add(0xFC,'JSR','absxind'); _add(0x22,'JSL','long')
_add(0x4C,'JMP','abs'); _add(0x6C,'JMP','absind'); _add(0x7C,'JMP','absxind'); _add(0x5C,'JML','long'); _add(0xDC,'JML','abslind')
_add(0x54,'MVN','blk'); _add(0x44,'MVP','blk')
_add(0xC2,'REP','imm8'); _add(0xE2,'SEP','imm8'); _add(0x00,'BRK','imm8'); _add(0x02,'COP','imm8'); _add(0x42,'WDM','imm8')
assert len(OPS) == 256, len(OPS)

SIZE = {'imp':1,'acc':1,'imm8':2,'dp':2,'dpx':2,'dpy':2,'ind':2,'indx':2,'indy':2,'indl':2,'indly':2,'sr':2,'sry':2,
        'abs':3,'absx':3,'absy':3,'absind':3,'absxind':3,'abslind':3,'long':4,'longx':4,'rel8':2,'rel16':3,'blk':3}
B0_MODES = ('dp', 'dpx', 'dpy', 'sr')

class FuncFail(Exception):
    pass

def lorom_pc(bank, addr):
    return ((bank & 0x3F) * 0x8000) + (addr - 0x8000)

def norm_bank(b):
    return (b | 0x80) if b < 0x40 else b

def is_rom(bank, addr):
    return addr >= 0x8000 and (bank <= 0x3F or 0x80 <= bank <= 0xBF)

def decode(rom, bank, addr, m, x):
    try:
        pc = lorom_pc(bank, addr)
        op = rom[pc]
        mn, mode = OPS[op]
        if mode == 'immM':
            if m is None:
                raise FuncFail("immediate operand with unknown M flag at %02X:%04X" % (bank, addr))
            size = 2 if m == 1 else 3
        elif mode == 'immX':
            if x is None:
                raise FuncFail("immediate operand with unknown X flag at %02X:%04X" % (bank, addr))
            size = 2 if x == 1 else 3
        else:
            size = SIZE[mode]
        if mode in ('immM', 'immX'):
            val = rom[pc+1] if size == 2 else rom[pc+1] | (rom[pc+2] << 8)
        elif mode == 'rel8':
            rel = struct.unpack('b', bytes([rom[pc+1]]))[0]
            val = (addr + 2 + rel) & 0xFFFF
        elif mode == 'rel16':
            rel = struct.unpack('<h', bytes(rom[pc+1:pc+3]))[0]
            val = (addr + 3 + rel) & 0xFFFF
        elif mode == 'blk':
            val = (rom[pc+1], rom[pc+2])
        elif size == 1:
            val = None
        elif size == 2:
            val = rom[pc+1]
        elif size == 3:
            val = rom[pc+1] | (rom[pc+2] << 8)
        else:
            val = rom[pc+1] | (rom[pc+2] << 8) | (rom[pc+3] << 16)
        return mn, mode, size, val
    except IndexError:
        raise FuncFail("decode past end of ROM at %02X:%04X" % (bank, addr))

# ---------------------------------------------------------------- analysis
def mpair(a, b):
    return (a[0] if a[0] == b[0] else None, a[1] if a[1] == b[1] else None)

def merge_state(s1, s2, where):
    m1, x1, p1 = s1
    m2, x2, p2 = s2
    mm, xx = mpair((m1, x1), (m2, x2))
    if p1 == p2:
        p = p1
    elif len(p1) == len(p2):
        p = tuple(mpair(a, b) for a, b in zip(p1, p2))
    else:
        raise FuncFail("PHP/PLP stack depth mismatch at %04X" % where)
    return (mm, xx, p)

class Func:
    def __init__(self, key):
        self.key = key
        self.ok = False
        self.reason = ''
        self.insns = {}
        self.labels = set()
        self.exit = None
        self.exit_assumed = False
        self.noreturn = False

class Ctx:
    def __init__(self, rom):
        self.rom = rom
        self.funcs = {}
        self.busy = set()

def get_func(ctx, bank, addr, m, x):
    key = (bank, addr, m, x)
    if key in ctx.funcs:
        return ctx.funcs[key]
    if key in ctx.busy:
        return None
    ctx.busy.add(key)
    try:
        try:
            f = do_analyze(ctx, key, assume_unknown_calls=False)
        except FuncFail as e1:
            if 'immediate operand with unknown' in str(e1):
                f = do_analyze(ctx, key, assume_unknown_calls=True)
            else:
                raise
    except FuncFail as e:
        f = Func(key)
        f.reason = str(e)
    ctx.busy.discard(key)
    ctx.funcs[key] = f
    return f

def pick_variant(ctx, bank, addr, m, x):
    bank = norm_bank(bank)
    fa = get_func(ctx, bank, addr, None, None)
    if fa is not None and fa.ok:
        return fa
    fe = get_func(ctx, bank, addr, m, x)
    if fe is not None and fe.ok:
        return fe
    return None

def _fill_unknown_exit(em, ex, asm, m, x):
    if em is None and m is not None:
        em = m
        asm = True
    if ex is None and x is not None:
        ex = x
        asm = True
    return em, ex, asm

def exit_info(ctx, bank, addr, m, x, assume_unknown=True):
    """(m, x, assumed) state after returning from callee entered with (m, x)."""
    bank = norm_bank(bank)
    fa = get_func(ctx, bank, addr, None, None)
    cand = None
    if fa is not None and fa.ok and fa.exit is not None:
        cand = fa
        if fa.exit[0] is not None and fa.exit[1] is not None:
            if not fa.exit_assumed or assume_unknown:
                return fa.exit[0], fa.exit[1], fa.exit_assumed
            return None, None, False
    fe = get_func(ctx, bank, addr, m, x)
    if fe is not None and fe.ok and fe.exit is not None:
        if not assume_unknown:
            if fe.exit_assumed:
                return None, None, False
            return fe.exit[0], fe.exit[1], False
        return _fill_unknown_exit(fe.exit[0], fe.exit[1], fe.exit_assumed, m, x)
    if cand is not None:
        if not assume_unknown:
            if cand.exit_assumed:
                return None, None, False
            return cand.exit[0], cand.exit[1], False
        return _fill_unknown_exit(cand.exit[0], cand.exit[1], cand.exit_assumed, m, x)
    if not assume_unknown:
        return None, None, False
    return m, x, True

BRANCHES = ('BPL','BMI','BVC','BVS','BCC','BCS','BNE','BEQ','BRA')

def do_analyze(ctx, key, assume_unknown_calls=True):
    bank, entry, m0, x0 = key
    f = Func(key)
    states = {entry: (m0, x0, ())}
    work = deque([entry])
    exits = []
    assumed_exit = [False]
    f.labels.add(entry)

    def push(addr, st):
        if not (0x8000 <= addr <= 0xFFFF):
            raise FuncFail("control flow leaves ROM window (%04X)" % addr)
        old = states.get(addr)
        if old is None:
            states[addr] = st
            work.append(addr)
            return
        new = merge_state(old, st, addr)
        if new != old:
            states[addr] = new
            work.append(addr)

    guard = 0
    while work:
        guard += 1
        if guard > 400000:
            raise FuncFail("analysis did not converge")
        addr = work.popleft()
        m, x, ps = states[addr]
        mn, mode, size, val = decode(ctx.rom, bank, addr, m, x)
        ins = {'mn': mn, 'mode': mode, 'size': size, 'val': val, 'm': m, 'x': x,
               'assumed': False, 'callee': None}
        f.insns[addr] = ins
        nm, nx, nps = m, x, ps
        nxt = addr + size
        if mn == 'REP' or mn == 'SEP':
            setv = 1 if mn == 'SEP' else 0
            if val & 0x20: nm = setv
            if val & 0x10: nx = setv
        elif mn == 'PHP':
            nps = ps + ((m, x),)
        elif mn == 'PLP':
            if ps:
                nm, nx = ps[-1]
                nps = ps[:-1]
            else:
                nm, nx = None, None
        elif mn in ('PHA', 'PHX', 'PHY', 'PHB', 'PHK', 'PHD', 'PEA', 'PEI', 'PER',
                    'PLA', 'PLX', 'PLY', 'PLB', 'PLD', 'TCS', 'TXS'):
            # Any intervening stack write/read or stack-pointer change invalidates PHP->PLP pairing
            if ps:
                nps = ()
        elif mn in ('XCE', 'BRK', 'COP', 'WAI', 'STP'):
            raise FuncFail("unsupported instruction %s at %02X:%04X" % (mn, bank, addr))
        fall = True
        if mn in BRANCHES:
            f.labels.add(val)
            push(val, (nm, nx, nps))
            if mn == 'BRA':
                fall = False
        elif mn == 'BRL':
            f.labels.add(val)
            push(val, (nm, nx, nps))
            fall = False
        elif mn == 'JMP' and mode == 'abs':
            if val < 0x8000:
                raise FuncFail("JMP into RAM at %02X:%04X" % (bank, addr))
            f.labels.add(val)
            push(val, (nm, nx, nps))
            fall = False
        elif (mn == 'JMP' and mode in ('absind', 'absxind')) or (mn == 'JML' and mode == 'abslind'):
            exits.append((nm, nx))
            assumed_exit[0] = True
            fall = False
        elif mn == 'JML' and mode == 'long':
            tb, ta = (val >> 16) & 0xFF, val & 0xFFFF
            if is_rom(tb, ta) and norm_bank(tb) == bank:
                f.labels.add(ta)
                push(ta, (nm, nx, nps))
            elif is_rom(tb, ta):
                ins['callee'] = (norm_bank(tb), ta)
                em, ex, asm = exit_info(ctx, tb, ta, nm, nx, assume_unknown=assume_unknown_calls)
                exits.append((em, ex))
                if asm or em is None or ex is None: assumed_exit[0] = True
            else:
                exits.append((nm, nx)); assumed_exit[0] = True
            fall = False
        elif mn == 'JSR' or mn == 'JSL':
            if assume_unknown_calls:
                em, ex, asm = nm, nx, True
            else:
                em, ex, asm = None, None, False
            if mn == 'JSR' and mode == 'abs' and is_rom(bank, val):
                ins['callee'] = (bank, val)
                em, ex, asm = exit_info(ctx, bank, val, nm, nx, assume_unknown=assume_unknown_calls)
            elif mn == 'JSL':
                tb, ta = (val >> 16) & 0xFF, val & 0xFFFF
                if is_rom(tb, ta):
                    ins['callee'] = (norm_bank(tb), ta)
                    em, ex, asm = exit_info(ctx, tb, ta, nm, nx, assume_unknown=assume_unknown_calls)
            ins['assumed'] = asm
            ins['post'] = (em, ex)
            if nxt > 0xFFFF:
                raise FuncFail("call at end of bank at %02X:%04X" % (bank, addr))
            push(nxt, (em, ex, nps))
            fall = False
        elif mn in ('RTS', 'RTL', 'RTI'):
            exits.append((nm, nx))
            fall = False
        if fall:
            if nxt > 0xFFFF:
                raise FuncFail("falls off end of bank at %02X:%04X" % (bank, addr))
            push(nxt, (nm, nx, nps))

    if exits:
        em, ex = exits[0]
        for e in exits[1:]:
            em, ex = mpair((em, ex), e)
        f.exit = (em, ex)
    else:
        f.noreturn = True
    f.exit_assumed = assumed_exit[0]
    f.ok = True
    return f

# ---------------------------------------------------------------- emission
EA = {'dp':'fb96_ea_dp(cpu,0x%02X)','dpx':'fb96_ea_dpx(cpu,0x%02X)','dpy':'fb96_ea_dpy(cpu,0x%02X)',
      'ind':'fb96_ea_ind(cpu,0x%02X)','indx':'fb96_ea_indx(cpu,0x%02X)','indy':'fb96_ea_indy(cpu,0x%02X)',
      'indl':'fb96_ea_indl(cpu,0x%02X)','indly':'fb96_ea_indly(cpu,0x%02X)','sr':'fb96_ea_sr(cpu,0x%02X)',
      'sry':'fb96_ea_sry(cpu,0x%02X)','abs':'fb96_ea_abs(cpu,0x%04X)','absx':'fb96_ea_absx(cpu,0x%04X)',
      'absy':'fb96_ea_absy(cpu,0x%04X)','long':'0x%06Xu','longx':'fb96_ea_longx(cpu,0x%06X)'}
SIMPLE = {'CLC':'cpu->c=false;','SEC':'cpu->c=true;','CLI':'cpu->i=false;','SEI':'cpu->i=true;',
          'CLV':'cpu->v=false;','CLD':'cpu->d=false;','SED':'cpu->d=true;'}
COND = {'BPL':'!cpu->n','BMI':'cpu->n','BVC':'!cpu->v','BVS':'cpu->v','BCC':'!cpu->c','BCS':'cpu->c',
        'BNE':'!cpu->z','BEQ':'cpu->z'}
RMW = {'ASL':'FB96_ASL','LSR':'FB96_LSR','ROL':'FB96_ROL','ROR':'FB96_ROR','INC':'FB96_INC','DEC':'FB96_DEC',
       'TSB':'FB96_TSB','TRB':'FB96_TRB'}
XFER_X = {'TAX':'fb96_tax','TAY':'fb96_tay','TXY':'fb96_txy','TYX':'fb96_tyx','TSX':'fb96_tsx',
          'INX':'fb96_inx','INY':'fb96_iny','DEX':'fb96_dex','DEY':'fb96_dey','PHX':'fb96_phx','PLX':'fb96_plx',
          'PHY':'fb96_phy','PLY':'fb96_ply'}
XFER_M = {'TXA':'fb96_txa','TYA':'fb96_tya','PHA':'fb96_pha','PLA':'fb96_pla'}
NOARG = {'TCD':'fb96_tcd','TDC':'fb96_tdc','TCS':'fb96_tcs','TSC':'fb96_tsc','TXS':'fb96_txs','PHP':'fb96_php',
         'PLP':'fb96_plp','PHD':'fb96_phd','PLD':'fb96_pld','PHK':'fb96_phk','PHB':'fb96_phb','PLB':'fb96_plb',
         'XBA':'fb96_xba'}

def wexpr(v, reg):
    if v == 1: return 'true'
    if v == 0: return 'false'
    return 'cpu->mf' if reg == 'm' else 'cpu->xf'

def mxtag(m, x):
    t = lambda v: 'A' if v is None else ('8' if v == 1 else '16')
    return 'm%sx%s' % (t(m), t(x))

def sym(key):
    b, a, m, x = key
    return 'fb96_fn_%02X%04X_%s' % (b, a, mxtag(m, x))

def mx_check(m, x):
    conds = []
    if m is not None: conds.append('cpu->mf != %d' % m)
    if x is not None: conds.append('cpu->xf != %d' % x)
    if not conds: return None
    return 'if (%s) return;' % ' || '.join(conds)

def emit_func(ctx, f, needed):
    bank, entry, m0, x0 = f.key
    NO_FALL = ('BRA', 'BRL', 'JMP', 'JML', 'RTS', 'RTL', 'RTI')
    addrs = sorted(f.insns)
    explicit_next = set()
    for idx, addr in enumerate(addrs):
        ins = f.insns[addr]
        if ins['mn'] not in NO_FALL:
            nxt = (addr + ins['size']) & 0xFFFF
            next_emitted = addrs[idx + 1] if idx + 1 < len(addrs) else None
            if nxt != next_emitted:
                f.labels.add(nxt)
                explicit_next.add(addr)
    out = []
    out.append('/* %02X:%04X entry M=%s X=%s : %d insns */' % (bank, entry, m0, x0, len(f.insns)))
    out.append('void %s(Cpu* cpu) {' % sym(f.key))
    out.append('    g_fb96Stats.native_calls++;')
    if f.noreturn:
        out.append('    bool vbl0_ = fb96_in_vblank(); uint32_t frm0_ = fb96_frame_no();')
    first_addr = addrs[0]
    if first_addr != entry:
        out.append('    goto L_%04X;' % entry)
    for addr in addrs:
        ins = f.insns[addr]
        mn, mode, size, val, m, x = ins['mn'], ins['mode'], ins['size'], ins['val'], ins['m'], ins['x']
        nxt = (addr + size) & 0xFFFF
        mw, xw = wexpr(m, 'm'), wexpr(x, 'x')
        rd_fn = 'fb96_rd_b0' if mode in B0_MODES else 'fb96_rd'
        wr_fn = 'fb96_wr_b0' if mode in B0_MODES else 'fb96_wr'
        rmw_fn = 'fb96_rmw_b0' if mode in B0_MODES else 'fb96_rmw'
        L = []
        if addr in f.labels:
            out.append('L_%04X:;' % addr)
        if f.noreturn and addr >= 0x80D4 and bank == 0x80 and addr < 0x80E0:
            L.append('FB96_I_MAIN(cpu,vbl0_,frm0_,0x%04Xu,%d);' % (addr, size))
        else:
            L.append('FB96_I(cpu,0x%04Xu,%d);' % (addr, size))
        if bank == 0x80 and 0x80D4 <= addr < 0x80E0:
            L.append('g_fb96Stats.native_idle_insns++;')
        def operand(width):
            if mode in ('immM', 'immX'):
                return '0x%Xu' % val
            return '%s(cpu,%s,%s)' % (rd_fn, width, EA[mode] % val)
        def back(target):
            if target <= addr:
                if f.noreturn:
                    return 'if (fb96_yield_main_loop(cpu,vbl0_,frm0_,0x%04Xu)) return; FB96_BACK(cpu,0x%04Xu);' % (target, target)
                return 'FB96_BACK(cpu,0x%04Xu);' % target
            return ''
        if mn in ('ORA','AND','EOR','ADC','SBC','LDA'):
            L.append('fb96_%s(cpu,%s,%s);' % (mn.lower(), mw, operand(mw)))
        elif mn == 'CMP':
            L.append('fb96_cmp(cpu,%s,cpu->a,%s);' % (mw, operand(mw)))
        elif mn == 'CPX':
            L.append('fb96_cmp(cpu,%s,cpu->x,%s);' % (xw, operand(xw)))
        elif mn == 'CPY':
            L.append('fb96_cmp(cpu,%s,cpu->y,%s);' % (xw, operand(xw)))
        elif mn == 'LDX':
            L.append('fb96_ldx(cpu,%s,%s);' % (xw, operand(xw)))
        elif mn == 'LDY':
            L.append('fb96_ldy(cpu,%s,%s);' % (xw, operand(xw)))
        elif mn == 'STA':
            L.append('%s(cpu,%s,%s,cpu->a);' % (wr_fn, mw, EA[mode] % val))
        elif mn == 'STX':
            L.append('%s(cpu,%s,%s,cpu->x);' % (wr_fn, xw, EA[mode] % val))
        elif mn == 'STY':
            L.append('%s(cpu,%s,%s,cpu->y);' % (wr_fn, xw, EA[mode] % val))
        elif mn == 'STZ':
            L.append('%s(cpu,%s,%s,0);' % (wr_fn, mw, EA[mode] % val))
        elif mn == 'BIT':
            if mode == 'immM':
                L.append('fb96_bit_imm(cpu,%s,0x%Xu);' % (mw, val))
            else:
                L.append('fb96_bit(cpu,%s,%s);' % (mw, operand(mw)))
        elif mn in RMW:
            if mode == 'acc':
                L.append('fb96_acc_op(cpu,%s,%s);' % (mw, RMW[mn]))
            else:
                L.append('%s(cpu,%s,%s,%s);' % (rmw_fn, mw, EA[mode] % val, RMW[mn]))
        elif mn in SIMPLE:
            L.append(SIMPLE[mn] + ' fb96_idle(cpu);')
        elif mn in XFER_X:
            L.append('%s(cpu,%s);' % (XFER_X[mn], xw))
        elif mn in XFER_M:
            L.append('%s(cpu,%s);' % (XFER_M[mn], mw))
        elif mn in NOARG:
            L.append('%s(cpu);' % NOARG[mn])
        elif mn in ('NOP', 'WDM'):
            L.append('fb96_idle(cpu);')
        elif mn == 'REP':
            L.append('fb96_rep(cpu,0x%02X);' % val)
        elif mn == 'SEP':
            L.append('fb96_sep(cpu,0x%02X);' % val)
        elif mn == 'PEA':
            L.append('fb96_push16(cpu,0x%04X);' % val)
        elif mn == 'PEI':
            L.append('fb96_push16(cpu,fb96_rd16_b0(cpu,%s));' % (EA['dp'] % val))
        elif mn == 'PER':
            L.append('fb96_push16(cpu,0x%04X);' % val)
        elif mn == 'MVN':
            L.append('fb96_mvn(cpu,0x%02X,0x%02X,0x%04Xu);' % (val[0], val[1], addr))
        elif mn == 'MVP':
            L.append('fb96_mvp(cpu,0x%02X,0x%02X,0x%04Xu);' % (val[0], val[1], addr))
        elif mn in COND:
            L.append('if (%s) { fb96_idle(cpu); %s goto L_%04X; }' % (COND[mn], back(val), val))
        elif mn == 'BRA' or mn == 'BRL' or (mn == 'JMP' and mode == 'abs'):
            L.append('%s goto L_%04X;' % (back(val), val))
        elif mn == 'JMP' and mode == 'absind':
            L.append('cpu->pc=fb96_rd16_b0(cpu,0x%04Xu); fb96_tail_jump(cpu,NULL); return;' % val)
        elif mn == 'JMP' and mode == 'absxind':
            L.append('cpu->pc=fb96_rd16_bank(cpu,cpu->k,(uint16_t)(0x%04Xu+cpu->x)); fb96_tail_jump(cpu,NULL); return;' % val)
        elif mn == 'JML' and mode == 'abslind':
            L.append('{ uint16_t p_=fb96_rd16_b0(cpu,0x%04Xu); cpu->k=fb96_rd8(cpu,(uint16_t)(0x%04Xu+2u)); cpu->pc=p_; fb96_tail_jump(cpu,NULL); return; }' % (val, val))
        elif mn == 'JML' and mode == 'long':
            tb, ta = (val >> 16) & 0xFF, val & 0xFFFF
            if is_rom(tb, ta) and norm_bank(tb) == bank and ta in f.insns:
                L.append('cpu->k=0x%02Xu; %s goto L_%04X;' % (tb, back(ta), ta))
            else:
                callee = ins['callee'] and pick_variant(ctx, ins['callee'][0], ins['callee'][1], m, x)
                L.append('cpu->k=0x%02Xu; cpu->pc=0x%04Xu;' % (tb, ta))
                if callee:
                    needed.add(callee.key)
                    L.append('fb96_tail_jump(cpu,%s); return;' % sym(callee.key))
                else:
                    L.append('fb96_tail_jump(cpu,NULL); return;')
        elif mn == 'JSR' or mn == 'JSL':
            callee = None
            if ins['callee']:
                callee = pick_variant(ctx, ins['callee'][0], ins['callee'][1], m, x)
            L.append('{ uint8_t rk_=cpu->k; uint16_t rsp_=cpu->sp;')
            if mn == 'JSR':
                if mode == 'abs':
                    L.append('fb96_push16(cpu,0x%04Xu); cpu->pc=0x%04Xu;' % ((addr + 2) & 0xFFFF, val))
                else:
                    L.append('fb96_push16(cpu,0x%04Xu); cpu->pc=fb96_rd16_bank(cpu,rk_,(uint16_t)(0x%04Xu+cpu->x));' % ((addr + 2) & 0xFFFF, val))
            else:
                L.append('fb96_push8(cpu,rk_); fb96_push16(cpu,0x%04Xu); cpu->k=0x%02Xu; cpu->pc=0x%04Xu;' %
                         ((addr + 3) & 0xFFFF, (val >> 16) & 0xFF, val & 0xFFFF))
            if callee:
                needed.add(callee.key)
                L.append('fb96_call_sub(cpu,rk_,0x%04Xu,rsp_,%s);' % (nxt, sym(callee.key)))
            else:
                L.append('fb96_call_sub(cpu,rk_,0x%04Xu,rsp_,NULL);' % nxt)
            L.append('if (cpu->pc != 0x%04Xu || cpu->k != rk_) return;' % nxt)
            if ins['assumed']:
                pm, px = ins.get('post', (m, x))
                chk = mx_check(pm, px)
                if chk: L.append(chk)
            L.append('}')
        elif mn == 'RTS':
            L.append('fb96_rts(cpu); return;')
        elif mn == 'RTL':
            L.append('fb96_rtl(cpu); return;')
        elif mn == 'RTI':
            L.append('fb96_rti(cpu); return;')
        else:
            raise RuntimeError("no emitter for %s/%s" % (mn, mode))
        if addr in explicit_next:
            L.append('goto L_%04X;' % nxt)
        out.append('    /* %04X %s */ %s' % (addr, mn, ' '.join(L)))
    out.append('}')
    return '\n'.join(out)

def load_targets(path):
    res = []
    if path and os.path.exists(path):
        for line in open(path):
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            a, m, x = line.split()
            bank, addr = a.split(':')
            res.append((int(bank, 16), int(addr, 16), int(m), int(x)))
    return res

SEEDS = [  # (bank, addr, m, x): hardware vectors, boot/idle loop, main state table, and hot kernel routines
    (0x80,0xFF9B,None,None), (0x80,0xFF97,None,None), (0x80,0x8002,1,1), (0x80,0x80D4,0,0),
    (0x80,0x80E0,None,None), (0x80,0x81A4,None,None),
    (0x80,0x81B3,0,0), (0x80,0x8232,0,0), (0x80,0x82AC,0,0), (0x80,0x82C7,0,0), (0x80,0x8319,0,0),
    (0x80,0x8604,None,None), (0x80,0x8A2B,0,0), (0x80,0x8D5E,0,0), (0x80,0x8EB3,0,0), (0x80,0x9FEE,0,0),
    (0x80,0xBE95,None,None), (0x80,0x844C,0,0), (0x80,0x957B,0,0), (0x80,0xA3B1,0,0),
    # All 10 primary game-state handlers from $80:846C jump table:
    (0x80,0x8480,0,0), (0x80,0x84B1,0,0), (0x80,0x84D8,0,0), (0x80,0x84D9,0,0), (0x80,0x8567,0,0),
    (0x80,0x856F,0,0), (0x80,0x857A,0,0), (0x80,0x8584,0,0), (0x80,0x858B,0,0), (0x80,0x858C,0,0),
]

def run(args):
    raw = open(args.rom, 'rb').read()
    if len(raw) % 1024 == 512:
        raw = raw[512:]
    sha = hashlib.sha256(raw).hexdigest()
    print('[fb96_recomp] ROM %d bytes SHA-256 %s' % (len(raw), sha))
    if sha != EXPECTED_SHA256:
        print('[fb96_recomp] WARNING: SHA-256 differs from the reference dump')
    ctx = Ctx(raw)
    roots = [(norm_bank(b), a, m, x) for b, a, m, x in SEEDS]
    roots += [(norm_bank(b), a, m, x) for b, a, m, x in load_targets(args.targets)]
    needed = set()
    failed_roots = []
    for b, a, m, x in roots:
        f = pick_variant(ctx, b, a, m, x)
        if f: needed.add(f.key)
        else: failed_roots.append((b, a))
    # emit with transitive closure over direct callees
    emitted = {}
    queue = deque(sorted(needed, key=lambda k: (k[0], k[1], k[2] if k[2] is not None else -1, k[3] if k[3] is not None else -1)))
    seen = set(queue)
    while queue:
        key = queue.popleft()
        f = ctx.funcs[key]
        more = set()
        text = emit_func(ctx, f, more)
        emitted[key] = text
        for k in more:
            if k not in seen:
                seen.add(k); queue.append(k)
    os.makedirs(args.out_dir, exist_ok=True)
    keys = sorted(emitted, key=lambda k: (k[0], k[1], k[2] if k[2] is not None else -1, k[3] if k[3] is not None else -1))
    parts = [[] for _ in range(NUM_PARTS)]
    sizes = [0] * NUM_PARTS
    for k in sorted(keys, key=lambda k: (k[0], k[1], k[2] if k[2] is not None else -1, k[3] if k[3] is not None else -1)):
        i = sizes.index(min(sizes))
        parts[i].append(k); sizes[i] += len(emitted[k])
    hdr = ['/* AUTO-GENERATED by fb96_recomp.py - do not edit, do not commit */',
           '#ifndef FB96_RECOMP_GENERATED_H', '#define FB96_RECOMP_GENERATED_H',
           '#include "fb96/recomp_runtime.h"', '']
    for k in keys:
        hdr.append('void %s(Cpu* cpu);' % sym(k))
    hdr += ['', 'extern const Fb96RecompEntry g_fb96Manifest[];', 'extern const size_t g_fb96ManifestCount;', '#endif', '']
    open(os.path.join(args.out_dir, 'fb96_recomp_generated.h'), 'w').write('\n'.join(hdr))
    for i in range(NUM_PARTS):
        body = ['/* AUTO-GENERATED part %d */' % i, '#include "fb96_recomp_generated.h"', '']
        for k in sorted(parts[i], key=lambda k: (k[0], k[1], k[2] if k[2] is not None else -1, k[3] if k[3] is not None else -1)):
            body.append(emitted[k]); body.append('')
        open(os.path.join(args.out_dir, 'fb96_gen_part_%02d.c' % i), 'w').write('\n'.join(body))
    enc = lambda v: 2 if v is None else v
    man = ['#include "fb96_recomp_generated.h"', '', 'const Fb96RecompEntry g_fb96Manifest[] = {']
    for k in keys:
        nr = 1 if ctx.funcs[k].noreturn else 0
        man.append('    { 0x%02X, 0x%04X, %d, %d, %d, %s, "%s" },' % (k[0], k[1], enc(k[2]), enc(k[3]), nr, sym(k), sym(k)))
    man += ['};', 'const size_t g_fb96ManifestCount = %d;' % len(keys), '']
    open(os.path.join(args.out_dir, 'fb96_gen_manifest.c'), 'w').write('\n'.join(man))

    total_ins = sum(len(ctx.funcs[k].insns) for k in keys)
    ok = [f for f in ctx.funcs.values() if f.ok]
    bad = [f for f in ctx.funcs.values() if not f.ok]
    reasons = Counter(f.reason.split(' at ')[0].split(' (')[0] for f in bad)
    rep = ['# fb96_recomp report', '', 'emitted functions: %d' % len(keys), 'emitted 65816 instructions: %d' % total_ins,
           'analysed variants ok: %d failed: %d' % (len(ok), len(bad)), 'failed roots: %d' % len(failed_roots), '',
           '## failure reasons']
    for r, c in reasons.most_common():
        rep.append('- %s: %d' % (r, c))
    rep += ['', '## failed functions (first 300)']
    for f in sorted(bad, key=lambda f: f.key[:2])[:300]:
        rep.append('- %02X:%04X (M=%s X=%s): %s' % (f.key[0], f.key[1], f.key[2], f.key[3], f.reason))
    open(os.path.join(args.out_dir, 'recomp_report.md'), 'w', encoding='utf-8').write('\n'.join(rep))
    print('[fb96_recomp] %d functions / %d instructions emitted; %d variants failed (%s)' %
          (len(keys), total_ins, len(bad), dict(reasons.most_common(5))))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom', required=True)
    ap.add_argument('--out-dir', required=True)
    ap.add_argument('--targets', default=None)
    args = ap.parse_args()
    sys.setrecursionlimit(1000000)
    for mb in (128, 64, 32, 16):
        try:
            threading.stack_size(mb * 1024 * 1024)
            break
        except ValueError:
            continue
    t = threading.Thread(target=run, args=(args,))
    t.start(); t.join()

if __name__ == '__main__':
    main()
