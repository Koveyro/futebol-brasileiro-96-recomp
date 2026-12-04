#!/usr/bin/env python3
"""
Extract indirect jump tables from SNES 65816 code.
Supports: JMP ($0000), JSR ($xxxx,X), JML [$xxxx]
Analyzes bank $80 starting from machine state dispatcher at $80:846C.
Uses correct LoROM mapping: bank $80 addresses $8000-$FFFF -> file offset 0x0000-0x7FFF
"""
import sys
import json
from pathlib import Path


def parse_65816_rom(rom_path: str) -> bytes:
    with open(rom_path, "rb") as f:
        return f.read()


def lorom_offset(bank: int, addr: int) -> int:
    """
    Convert LoROM bank+address to file offset.
    Bank $00-$3F and $80-$BF: 32KB per bank at $8000-$FFFF
    """
    if bank >= 0x80:
        bank = bank - 0x80
    # Each bank is 0x8000 bytes in file
    bank_base = bank * 0x8000
    # Address $8000-$FFFF maps to offset 0x0000-0x7FFF within bank
    if addr < 0x8000:
        return -1  # System area, not in ROM
    return bank_base + (addr - 0x8000)


def read_16_le(data: bytes, offset: int) -> int:
    if offset + 1 >= len(data) or offset < 0:
        return 0
    return data[offset] | (data[offset + 1] << 8)


def read_8(data: bytes, offset: int) -> int:
    if offset >= len(data) or offset < 0:
        return 0
    return data[offset]


def scan_bank80(rom: bytes) -> list:
    """Scan all of bank $80 for indirect jump instructions."""
    tables = []
    
    # Bank $80 in file: offsets 0x0000 to 0x7FFF
    for file_off in range(0x0000, 0x8000):
        if file_off >= len(rom):
            break
        opcode = rom[file_off]
        
        # JMP ($xxxx) - opcode 0x6C
        if opcode == 0x6C:
            if file_off + 2 < len(rom):
                table_ptr = read_16_le(rom, file_off + 1)
                # Table pointer is in bank $00 (direct page) or same bank
                # Read table entries
                table_entries = []
                for i in range(32):
                    entry_off = lorom_offset(0x00, table_ptr + i * 2)
                    if entry_off < 0 or entry_off + 1 >= len(rom):
                        # Try bank $80
                        entry_off = lorom_offset(0x80, table_ptr + i * 2)
                    if entry_off < 0 or entry_off + 1 >= len(rom):
                        break
                    target = read_16_le(rom, entry_off)
                    table_entries.append((table_ptr + i * 2, target))
                if len(table_entries) >= 3:
                    tables.append({
                        "type": "JMP_table",
                        "referrer": f"$80:{file_off + 0x8000:04X}",
                        "table_ptr": f"${table_ptr:04X}",
                        "entries": [f"${off:04X} -> ${tgt:04X}" for off, tgt in table_entries[:20]]
                    })
        
        # JML [$xxxx] - opcode 0x22 (long jump indirect)
        elif opcode == 0x22:
            if file_off + 3 < len(rom):
                b1 = rom[file_off + 1]
                b2 = rom[file_off + 2]
                b3 = rom[file_off + 3]
                target = b1 | (b2 << 8)
                target_bank = b3
                tables.append({
                    "type": "JML_indirect",
                    "referrer": f"$80:{file_off + 0x8000:04X}",
                    "target_bank": f"${target_bank:02X}",
                    "target_addr": f"${target:04X}"
                })
        
        # JMP ($xxxx,X) - opcode 0xBD
        elif opcode == 0xBD:
            if file_off + 2 < len(rom):
                table_ptr = read_16_le(rom, file_off + 1)
                tables.append({
                    "type": "JMP_indexed_table",
                    "referrer": f"$80:{file_off + 0x8000:04X}",
                    "table_ptr": f"${table_ptr:04X}"
                })
    
    return tables


def analyze_dispatcher(rom: bytes) -> list:
    """Analyze the state machine dispatcher at $80:844C (file offset 0x044C)."""
    results = []
    start_off = 0x044C  # $80:844C in LoROM
    max_instr = 150
    addr = start_off
    
    for _ in range(max_instr):
        if addr >= len(rom):
            break
        opcode = rom[addr]
        info = ""
        kind = "unknown"
        instr_size = 1
        
        # JMP ($xxxx) - 6C
        if opcode == 0x6C:
            if addr + 2 < len(rom):
                table_ptr = read_16_le(rom, addr + 1)
                # Read first table entry
                entry_off = lorom_offset(0x00, table_ptr)
                if entry_off < 0:
                    entry_off = lorom_offset(0x80, table_ptr)
                target = 0
                if entry_off >= 0 and entry_off + 1 < len(rom):
                    target = read_16_le(rom, entry_off)
                info = f"JMP (${table_ptr:04X}) -> ${target:04X} (dispatch table)"
                kind = "dispatch_jmp"
                instr_size = 3
        
        # JML [$xxxx] - 22
        elif opcode == 0x22:
            if addr + 3 < len(rom):
                b1 = rom[addr + 1]
                b2 = rom[addr + 2]
                b3 = rom[addr + 3]
                target = b1 | (b2 << 8)
                target_bank = b3
                info = f"JML [${target:04X}] -> ${target_bank:02X}:${target:04X}"
                kind = "jml_indirect"
                instr_size = 4
        
        # JSR ($xxxx,X) - BC
        elif opcode == 0xBC:
            if addr + 2 < len(rom):
                table_ptr = read_16_le(rom, addr + 1)
                info = f"JSR (${table_ptr:04X},X)"
                kind = "jsr_indexed"
                instr_size = 3
        
        # Regular JMP - 4C
        elif opcode == 0x4C:
            if addr + 2 < len(rom):
                target = read_16_le(rom, addr + 1)
                info = f"JMP ${target:04X}"
                kind = "jmp"
                instr_size = 3
        
        # JML long - 5C
        elif opcode == 0x5C:
            if addr + 3 < len(rom):
                target = read_16_le(rom, addr + 1)
                target_bank = rom[addr + 3]
                info = f"JML ${target_bank:02X}:${target:04X}"
                kind = "jml"
                instr_size = 4
        
        # JSR - 20
        elif opcode == 0x20:
            if addr + 2 < len(rom):
                target = read_16_le(rom, addr + 1)
                info = f"JSR ${target:04X}"
                kind = "jsr"
                instr_size = 3
        
        # RTS/RTL
        elif opcode in (0x60, 0x6B):
            info = "RTS" if opcode == 0x60 else "RTL"
            kind = "return"
            instr_size = 1
        
        if kind != "unknown":
            snes_addr = addr + 0x8000
            results.append({
                "addr": f"$80:{snes_addr:04X}",
                "opcode": f"${opcode:02X}",
                "kind": kind,
                "info": info
            })
        
        addr += instr_size
    
    return results


def read_dispatch_table(rom: bytes, table_ptr: int, max_entries: int = 64) -> list:
    """Read a dispatch table at given pointer."""
    entries = []
    # Try bank $00 first
    base_off = lorom_offset(0x00, table_ptr)
    if base_off < 0:
        base_off = lorom_offset(0x80, table_ptr)
    if base_off < 0:
        return entries
    
    for i in range(max_entries):
        off = base_off + i * 2
        if off + 1 >= len(rom):
            break
        target = read_16_le(rom, off)
        entries.append((table_ptr + i * 2, target))
        # Stop if we hit what looks like end of table (0000 or FFFF)
        if target == 0x0000 or target == 0xFFFF:
            break
    return entries


def main():
    rom_path = "../../work/futebol_brasileiro_96_working.sfc"
    
    if not Path(rom_path).exists():
        print(f"ROM not found: {rom_path}")
        sys.exit(1)
    
    print(f"Loading ROM: {rom_path}")
    rom = parse_65816_rom(rom_path)
    
    print("\n=== Analyzing Machine State Dispatcher ($80:844C) ===")
    dispatch_results = analyze_dispatcher(rom)
    
    print(f"Instructions from dispatcher:")
    for r in dispatch_results:
        print(f"  {r['addr']}: {r['opcode']} - {r['kind']} - {r['info']}")
    
    # If we found a dispatch table pointer, read it
    for r in dispatch_results:
        if r['kind'] == 'dispatch_jmp':
            # Extract table pointer from info
            import re
            m = re.search(r'\$([0-9A-F]{4})', r['info'])
            if m:
                table_ptr = int(m.group(1), 16)
                print(f"\n=== Reading Dispatch Table at ${table_ptr:04X} ===")
                table = read_dispatch_table(rom, table_ptr, 64)
                for off, target in table:
                    print(f"  ${off:04X} -> ${target:04X}")
    
    print("\n=== Scanning for all indirect jump tables in bank $80 ===")
    all_tables = scan_bank80(rom)
    
    print(f"\nFound {len(all_tables)} indirect jump structures:")
    for i, tbl in enumerate(all_tables[:30]):
        print(f"\n{i+1}. {tbl['type']}:")
        print(f"   Referrer: {tbl['referrer']}")
        if "table_ptr" in tbl:
            print(f"   Table at: {tbl['table_ptr']}")
        if "entries" in tbl:
            print("   Entries:")
            for entry in tbl["entries"][:15]:
                print(f"     {entry}")
        if "target_addr" in tbl:
            print(f"   Target: {tbl['target_bank']}:{tbl['target_addr']}")
    
    print("\n=== Saving results ===")
    output_file = Path(__file__).parent / "jump_tables_extracted.json"
    
    output_data = {
        "rom_path": rom_path,
        "bank": "$80",
        "tables": all_tables,
        "dispatcher_analysis": dispatch_results
    }
    
    with open(output_file, "w") as f:
        json.dump(output_data, f, indent=2)
    
    print(f"Saved to: {output_file}")
    print(f"\nTotal tables found: {len(all_tables)}")


if __name__ == "__main__":
    main()