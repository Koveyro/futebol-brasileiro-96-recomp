#!/usr/bin/env python3
"""
Convert extracted jump tables to targets file for fb96_recomp.py
"""
import json
import sys
from pathlib import Path


def main():
    tables_file = Path("jump_tables_extracted.json")
    if not tables_file.exists():
        print("jump_tables_extracted.json not found. Run extract_jump_tables.py first.")
        sys.exit(1)
    
    with open(tables_file) as f:
        data = json.load(f)
    
    targets = set()
    
    # Main dispatch table at $8084
    for tbl in data["tables"]:
        if tbl["type"] == "JMP_table" and tbl["table_ptr"] == "$8084":
            for entry in tbl["entries"]:
                # Format: "$8084 -> $80BE"
                parts = entry.split(" -> ")
                if len(parts) == 2:
                    target = parts[1].split()[0]  # Remove any trailing comment
                    addr = int(target[1:], 16)
                    if addr >= 0x8000:
                        targets.add((0x80, addr))
    
    # Other JMP tables
    for tbl in data["tables"]:
        if tbl["type"] == "JMP_table":
            for entry in tbl["entries"]:
                parts = entry.split(" -> ")
                if len(parts) == 2:
                    target = parts[1].split()[0]  # Remove any trailing comment
                    addr = int(target[1:], 16)
                    if addr >= 0x8000:
                        targets.add((0x80, addr))
    
    # JML indirect targets from dispatcher
    for r in data["dispatcher_analysis"]:
        if r["kind"] in ("jml_indirect", "jsr_indexed", "dispatch_jmp"):
            info = r["info"]
            if "->" in info:
                # Parse target from "JML [$xxxx] -> $yy:$zzzz"
                parts = info.split("->")
                if len(parts) == 2:
                    target_part = parts[1].strip()
                    # Remove trailing comments like " (dispatch table)"
                    target_part = target_part.split()[0]
                    if ":" in target_part:
                        bank_str, addr_str = target_part.split(":")
                        bank = int(bank_str[1:], 16)
                        addr = int(addr_str[1:], 16)
                        if addr >= 0x8000:
                            targets.add((bank, addr))
                    else:
                        # Same bank
                        addr = int(target_part[1:], 16)
                        if addr >= 0x8000:
                            targets.add((0x80, addr))
    
    # JML indirect targets from scan
    for tbl in data["tables"]:
        if tbl["type"] == "JML_indirect":
            bank = int(tbl["target_bank"][1:], 16)
            addr = int(tbl["target_addr"][1:], 16)
            if addr >= 0x8000:
                targets.add((bank, addr))
    
    # Filter to banks of interest: $80 (kernel), $83 (menus), $81,$82,$84-$86,$8A-$8C,$98,$9B,$A4 (match)
    target_banks = {0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x8A, 0x8B, 0x8C, 0x98, 0x9B, 0xA4}
    
    filtered = [(b, a) for b, a in targets if b in target_banks]
    
    # Sort
    filtered.sort()
    
    # Output targets file format: bank:addr m x
    # Use None (2) for M/X to let the analyzer figure it out
    out_path = Path("recomp_targets.txt")
    with open(out_path, "w") as f:
        for bank, addr in filtered:
            f.write(f"{bank:02X}:{addr:04X} 2 2\n")
    
    print(f"Generated {len(filtered)} targets in {out_path}")
    print("Sample:")
    for b, a in filtered[:20]:
        print(f"  {b:02X}:{a:04X}")
    
    # Also print banks breakdown
    from collections import Counter
    bank_counts = Counter(b for b, _ in filtered)
    print("\nTargets per bank:")
    for bank in sorted(bank_counts):
        print(f"  ${bank:02X}: {bank_counts[bank]}")


if __name__ == "__main__":
    main()