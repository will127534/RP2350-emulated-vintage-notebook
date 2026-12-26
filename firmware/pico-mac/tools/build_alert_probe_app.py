#!/usr/bin/env python3
"""Build a tiny System 7 APPL that alternates SysBeep alert IDs.

The app writes xPRAM offset 0x7c (System 7 alert sound id), first to
0x0001 ("Simple Beep"), then to 0x0007 ("Quack"), and calls SysBeep
after each write. A reserved 0xAFF0 debug trap emits the active alert id
so host and board logs can verify which pass is running.
"""

import argparse
import struct
from pathlib import Path

import machfs
import macresources


XPRAM_ALERT_ID_OFFSET = 0x007C
ALERT_SIMPLE_BEEP = 0x0001
ALERT_QUACK = 0x0007


def make_code0() -> bytes:
    above_a5 = 0x00000028
    below_a5 = 0x00000422
    jt_size = 0x00000008
    jt_offset = 0x00000020
    entry_offset = 0x0004
    jt_entry = struct.pack(">HHHH", entry_offset, 0x3F3C, 0x0001, 0xA9F0)
    return struct.pack(">IIII", above_a5, below_a5, jt_size, jt_offset) + jt_entry


def make_code1() -> bytes:
    header = struct.pack(">HH", 0x0000, 0x0001)
    code_bytes: list[int] = []

    def emit(hex_str: str) -> None:
        code_bytes.extend(bytes.fromhex(hex_str.replace(" ", "")))

    def emit_probe(alert_id: int) -> None:
        emit(f"3F3C {alert_id:04X}")                     # MOVE.W #id, -(SP)
        emit(f"203C 0002{XPRAM_ALERT_ID_OFFSET:04X}")    # MOVE.L #$0002007C, D0
        emit("204F")                                     # MOVEA.L SP, A0
        emit("A052")                                     # _WriteXPRam
        emit("548F")                                     # ADDQ.L #2, SP
        emit(f"700{alert_id & 0xF:X}")                  # MOVEQ #id, D0
        emit("AFF0")                                     # guest debug trap
        emit("3F3C 0014")                                # MOVE.W #20, -(SP)
        emit("A9C8")                                     # _SysBeep
        emit("9FFC 00000010")                            # SUBA.L #16, SP
        emit("4267")                                     # CLR.W -(SP)
        emit("3F3C FFFF")                                # MOVE.W #$FFFF, -(SP)
        emit("486F 0004")                                # PEA 4(SP)
        emit("A970")                                     # _GetNextEvent
        emit("548F")                                     # ADDQ.L #2, SP
        emit("DFFC 00000010")                            # ADDA.L #16, SP
        emit("207C 00000078")                            # MOVEA.L #120, A0
        emit("A03B")                                     # _Delay

    emit("7001")                # MOVEQ #1, D0
    emit("AFF0")                # guest debug trap
    emit("486D FFFC")           # PEA -4(A5)
    emit("A86E")                # _InitGraf
    emit("A8FE")                # _InitFonts
    emit("A912")                # _InitWindows
    emit("A930")                # _InitMenus
    emit("A9CC")                # _TEInit
    emit("42A7")                # CLR.L -(SP)
    emit("A97B")                # _InitDialogs
    emit("A850")                # _InitCursor

    start_offset = len(code_bytes)
    emit_probe(ALERT_SIMPLE_BEEP)
    emit_probe(ALERT_QUACK)

    loop_size = len(code_bytes) - start_offset
    offset = (-loop_size - 2) & 0xFF
    emit(f"60{offset:02X}")

    return header + bytes(code_bytes)


def make_size_resource() -> bytes:
    flags = 0x4400
    pref = 0x00080000
    min_ = 0x00040000
    return struct.pack(">HII", flags, pref, min_)


def build_app() -> machfs.File:
    resources = [
        macresources.Resource(b"CODE", 0, data=make_code0()),
        macresources.Resource(b"CODE", 1, data=make_code1()),
        macresources.Resource(b"SIZE", -1, data=make_size_resource()),
    ]

    app = machfs.File()
    app.type = b"APPL"
    app.creator = b"ALRT"
    app.flags = 0x0000
    app.data = bytearray()
    app.rsrc = bytearray(macresources.make_file(resources))
    return app


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", type=Path, required=True,
                    help="Where to write the resource fork as a raw .rsrc file")
    args = ap.parse_args()

    app = build_app()
    args.out.write_bytes(bytes(app.rsrc))
    print(f"Wrote {args.out} ({len(app.rsrc)} byte rsrc)")


if __name__ == "__main__":
    main()
