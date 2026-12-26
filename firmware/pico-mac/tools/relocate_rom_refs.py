#!/usr/bin/env python3
"""Move System 7's fixed Mac Plus ROM addresses from 0x40xxxx to 0x80xxxx, in place in a disk image.

    relocate_rom_refs.py --disk in.img --out out.img [--back]

For the 8 MB build (umac UMAC_MEMSIZE=8192, include/machw.h), where the ROM sits at 0x800000. The System file's patches for
the Plus ROM ('PTCH' 117, and two come-from tests in 'ptch' 41) jump to, push and compare ROM addresses as constants. Only
the operands of instructions that take a 32-bit address or immediate are changed, and only in those two resources, found by
their bytes so nothing else on the disk moves. --back undoes it."""
from __future__ import annotations
import argparse, struct, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_system7_image  # noqa: E402,F401  (patches machfs)
import machfs  # noqa: E402
import macresources  # noqa: E402

OLD, NEW = 0x400000, 0x800000
TARGETS = [(b"PTCH", 117), (b"ptch", 41)]


def takes_long(op: int) -> bool:
    """Opcode words followed directly by a 32-bit absolute address or immediate."""
    return (op in (0x4EB9, 0x4EF9, 0x4879)              # jsr / jmp / pea abs.l
            or (op & 0xF1FF) == 0x41F9                  # lea abs.l,An
            or (op & 0xF03F) == 0x203C                  # move.l / movea.l #imm,<ea>
            or (op & 0xFFC0) == 0x0C80                  # cmpi.l #imm,<ea>
            or (op & 0xF1FF) in (0xB0BC, 0xB1FC))       # cmp.l #imm,Dn / cmpa.l #imm,An


def relocate(data: bytes, old: int, new: int) -> tuple[bytes, int]:
    d = bytearray(data)
    n = 0
    for o in range(0, len(d) - 5, 2):
        op, v = struct.unpack_from(">HI", d, o)
        if takes_long(op) and old <= v < old + 0x20000:
            struct.pack_into(">I", d, o + 2, v - old + new)
            n += 1
    return bytes(d), n


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--disk", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--back", action="store_true")
    a = ap.parse_args()
    old, new = (NEW, OLD) if a.back else (OLD, NEW)
    raw = bytearray(a.disk.read_bytes())
    v = machfs.Volume()
    v.read(bytes(raw))
    res = {(r.type, r.id): bytes(r.data) for r in macresources.parse_file(bytes(v["System Folder"]["System"].rsrc))}
    for key in TARGETS:
        data = res[key]
        at = raw.find(data)
        if at < 0 or raw.find(data, at + 1) >= 0:
            sys.exit(f"{key}: not found as one piece in the image, or found twice")
        fixed, n = relocate(data, old, new)
        raw[at:at + len(data)] = fixed
        print(f"{key[0].decode()} {key[1]}: {n} addresses moved, at image offset {at}")
    a.out.write_bytes(bytes(raw))


if __name__ == "__main__":
    main()
