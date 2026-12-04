#!/usr/bin/env python3
"""
pack_payload.py - Appends clean, non-proprietary application files (BYOR compliant:
NEVER includes .smc/.sfc ROMs) as an indexed trailer onto the compiled Win32 GUI
installer stub to produce a standalone single-file Windows x64 Setup executable.
"""
import argparse, hashlib, os, struct, sys

MAGIC = b"FB96INST"

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stub", required=True, help="Compiled installer stub .exe")
    ap.add_argument("--out", required=True, help="Output standalone Setup .exe")
    ap.add_argument("--file", action="append", required=True, help="rel_name=src_path")
    args = ap.parse_args()

    entries = []
    for spec in args.file:
        rel, src = spec.split("=", 1)
        ext = os.path.splitext(rel)[1].lower()
        if ext in (".smc", ".sfc", ".fig", ".swc"):
            raise RuntimeError(f"BYOR violation: refusing to bundle ROM file {rel}")
        data = open(src, "rb").read()
        sha = hashlib.sha256(data).digest()
        entries.append((rel.encode("utf-8"), data, sha))

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    stub = open(args.stub, "rb").read()

    payload = bytearray()
    payload += struct.pack("<I", len(entries))
    for name_b, data, sha in entries:
        payload += struct.pack("<HI", len(name_b), len(data))
        payload += name_b
        payload += sha
        payload += data

    # Trailer: [uint64 payload_offset][uint64 payload_len][8-byte MAGIC]
    payload_offset = len(stub)
    payload_len = len(payload)
    trailer = struct.pack("<QQ8s", payload_offset, payload_len, MAGIC)

    with open(args.out, "wb") as f:
        f.write(stub)
        f.write(payload)
        f.write(trailer)

    total_mb = (len(stub) + len(payload) + len(trailer)) / (1024.0 * 1024.0)
    print(f"[FB96 Installer] Packaged {len(entries)} files -> {args.out} ({total_mb:.2f} MB, 0 ROM bytes)")

if __name__ == "__main__":
    main()
