#!/usr/bin/env python3
"""Packs SingleStepTests nes6502 JSON into a compact binary form.

usage: python3 -I convert-nes-vectors.py <json-dir> <out-dir> [cases-per-opcode]

One output file per opcode, XX.bin, little endian:
  "NSV1", u32 case count, then per case
    initial state, final state, u8 cycle count, cycles
  state:  u16 pc, u8 s a x y p, u8 n, n * (u16 addr, u8 value)
  cycle:  u16 addr, u8 value, u8 is_write
Standard library only.
"""
import json
import os
import struct
import sys


def state(s):
    out = [struct.pack("<HBBBBBB", s["pc"], s["s"], s["a"], s["x"], s["y"], s["p"], len(s["ram"]))]
    out += [struct.pack("<HB", addr, value) for addr, value in s["ram"]]
    return b"".join(out)


def case(c):
    kinds = {"read": 0, "write": 1}
    out = [state(c["initial"]), state(c["final"]), struct.pack("<B", len(c["cycles"]))]
    out += [struct.pack("<HBB", addr, value, kinds[kind]) for addr, value, kind in c["cycles"]]
    return b"".join(out)


def main(argv):
    if len(argv) < 3:
        sys.exit(__doc__)
    src, dst = argv[1], argv[2]
    count = int(argv[3]) if len(argv) > 3 else 500
    os.makedirs(dst, exist_ok=True)
    for opcode in range(256):
        name = "%02x" % opcode
        with open(os.path.join(src, name + ".json"), "rb") as f:
            cases = json.load(f)[:count]
        blob = b"NSV1" + struct.pack("<I", len(cases)) + b"".join(case(c) for c in cases)
        tmp = os.path.join(dst, name + ".bin.tmp")
        with open(tmp, "wb") as f:
            f.write(blob)
        os.replace(tmp, os.path.join(dst, name + ".bin"))


if __name__ == "__main__":
    main(sys.argv)
