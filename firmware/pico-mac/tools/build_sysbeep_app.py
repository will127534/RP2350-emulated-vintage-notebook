#!/usr/bin/env python3
"""Build a tiny System 7 APPL whose only job is to call SysBeep in a loop.

No QuickDraw / Event Manager / Window Manager init — just:
    loop:  MOVE.W  #60, -(SP)
           _SysBeep
           MOVE.L  #120, D0
           _Delay
           BRA.S   loop

Used as a smoke test: if we hear it, the post-boot sound path works.
"""

import argparse
import struct
from pathlib import Path

import machfs
import macresources


def make_code0() -> bytes:
    # A5 world header + one jump-table entry pointing at the start of CODE 1.
    above_a5 = 0x00000028    # jump table + app globals above A5
    below_a5 = 0x00000422    # QD globals (~206 B) + stack frame room
    jt_size = 0x00000008     # one 8-byte entry
    jt_offset = 0x00000020   # standard JT offset from A5

    # Unloaded jump-table entry format (Inside Macintosh: Memory, p.59):
    #   word offset_in_seg
    #   word $3F3C  (MOVE.W #segnum, -(SP))
    #   word segnum
    #   word $A9F0  (_LoadSeg)
    entry_offset = 0x0004    # main entry lives at offset 4 of CODE 1 data
    jt_entry = struct.pack(">HHHH", entry_offset, 0x3F3C, 0x0001, 0xA9F0)

    return struct.pack(">IIII", above_a5, below_a5, jt_size, jt_offset) + jt_entry


def make_code1() -> bytes:
    # Segment header: first-jt-index (word) + num-jt-entries (word)
    header = struct.pack(">HH", 0x0000, 0x0001)

    # Hand-assembled 68000. The app writes breadcrumbs to the reserved
    # 68K exception vectors at $30 (counter) and $34 (last-marker) so
    # the host heartbeat can poll them. Each loop iteration fires one
    # short SysBeep and then blocks in _Delay for 3 seconds.
    #
    # NOTE on _Delay register convention: the trap $A03B takes numTicks
    # in **A0** (not D0), and returns the final TickCount in A0. The
    # Pascal `Delay(numTicks, finalTicks)` wrapper maps numTicks to D0
    # and the finalTicks pointer to A0, but the direct trap call we
    # use here takes the numTicks count in A0 and leaves the result in
    # A0 — hence the `MOVEA.L #180, A0` right before _Delay below. An
    # earlier version set D0 and forgot about A0, which was still
    # pointing at our $30 scratch area (~48), so _Delay only blocked
    # for ~0.8s and the beeps ran way faster than intended.
    #
    #   start:
    #    41F9 00000030   LEA      $30, A0          ; A0 = debug scratch
    #    5290            ADDQ.L   #1, (A0)         ; counter++
    #    217C 00000001 0004  MOVE.L #1, 4(A0)     ; marker = 1 (entered loop)
    #    3F3C 0014       MOVE.W   #20, -(SP)       ; 20 ticks (~0.33 s) beep
    #    A9C8            _SysBeep                  ; fire system beep
    #    41F9 00000030   LEA      $30, A0          ; reload (SysBeep may clobber)
    #    217C 00000002 0004  MOVE.L #2, 4(A0)     ; marker = 2 (post-SysBeep)
    #    207C 000000B4   MOVEA.L  #180, A0         ; 180 ticks = 3 s
    #    A03B            _Delay                    ; blocking delay
    #    41F9 00000030   LEA      $30, A0          ; reload once more
    #    217C 00000003 0004  MOVE.L #3, 4(A0)     ; marker = 3 (post-Delay)
    #    60C4            BRA.S    start
    code_bytes: list[int] = []

    def emit(hex_str: str) -> None:
        code_bytes.extend(bytes.fromhex(hex_str.replace(" ", "")))

    # Entry breadcrumb: prove CODE 1 actually started executing.
    emit("7001")                # MOVEQ  #1, D0
    emit("AFF0")                # guest debug trap

    # Standard Toolbox init — required for MultiFinder compatibility.
    emit("486D FFFC")           # PEA    -4(A5)         ; @thePort
    emit("A86E")                # _InitGraf
    emit("A8FE")                # _InitFonts
    emit("A912")                # _InitWindows
    emit("A930")                # _InitMenus
    emit("A9CC")                # _TEInit
    emit("42A7")                # CLR.L  -(SP)          ; nil filterProc
    emit("A97B")                # _InitDialogs
    emit("A850")                # _InitCursor

    start_offset = len(code_bytes)

    # Main beep loop. NO fixed-address writes — everything on stack.
    # Previous versions wrote breadcrumbs to $100 and EventRecord to
    # $110, which corrupted 68K TRAP vectors that MultiFinder uses
    # for context switching → address error (vector 3) → crash.

    # Loop breadcrumb: prove we reached the pre-SysBeep path.
    emit("7002")                # MOVEQ  #2, D0
    emit("AFF0")                # guest debug trap

    # SysBeep(20)
    emit("3F3C 0014")           # MOVE.W #20, -(SP)       (4)
    emit("7003")                # MOVEQ  #3, D0
    emit("AFF0")                # guest debug trap
    emit("A9C8")                # _SysBeep                 (2)
    emit("7004")                # MOVEQ  #4, D0
    emit("AFF0")                # guest debug trap

    # GetNextEvent(everyEvent, &evtRec) — stack-allocated EventRecord
    emit("9FFC 00000010")       # SUBA.L #16, SP           (6) reserve ER
    emit("4267")                # CLR.W  -(SP)             (2) result
    emit("3F3C FFFF")           # MOVE.W #$FFFF, -(SP)    (4) eventMask
    emit("486F 0004")           # PEA    4(SP)             (4) ptr to ER
    emit("A970")                # _GetNextEvent            (2)
    emit("548F")                # ADDQ.L #2, SP            (2) pop result
    emit("DFFC 00000010")       # ADDA.L #16, SP           (6) free ER

    # _Delay(180 ticks ≈ 3 sec)
    emit("207C 000000B4")       # MOVEA.L #180, A0        (6)
    emit("A03B")                # _Delay                   (2)

    # BRA.S back to start of the loop
    loop_size = len(code_bytes) - start_offset
    offset = (-loop_size - 2) & 0xFF
    emit(f"60{offset:02X}")

    code = bytes(code_bytes)
    return header + code


def make_size_resource() -> bytes:
    # SIZE -1: flags, prefSize, minSize.
    # flags=0x4000: MultiFinder-aware. The app does InitGraf etc and
    # uses _Delay which yields to MultiFinder under the hood.
    flags = 0x4400           # MultiFinder-aware + accepts suspend events
    pref = 0x00080000        # 512 KB
    min_ = 0x00040000        # 256 KB
    return struct.pack(">HII", flags, pref, min_)


def build_app() -> machfs.File:
    resources = [
        macresources.Resource(b"CODE", 0, data=make_code0()),
        macresources.Resource(b"CODE", 1, data=make_code1()),
        macresources.Resource(b"SIZE", -1, data=make_size_resource()),
    ]

    app = machfs.File()
    app.type = b"APPL"
    app.creator = b"BEEP"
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
