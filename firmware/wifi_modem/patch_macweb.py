#!/usr/bin/env python3
"""Two changes to MacWeb 2.0c+ on a disk image: patch_macweb.py <disk image>   (safe to run again)
1. Draw pictures once, when complete. MacWeb redraws a loading picture every 8 rows (macHTInline_new, CODE 9: move.w #7,$220(a2) is the row
   mask). For X-Bitmaps that partial redraw is stretched 8 times too tall and leaves scraps below the picture. Mask $7FFF: only the last one.
2. The Up and Down arrows scroll an eighth of the window (they only beeped). CODE 4: the key routine at $958C knew Home, End, Page Up and Page Down by
   character; ScrollPageMainWindow at $A118 took 1 = up, 0 = down, and now also 3 = line up, 2 = line down. Same length; every relocated
   address stays where it was."""
import sys
H = bytes.fromhex
P = [("pictures", H("357c00070220156b002a021a"), H("357c7fff0220156b002a021a")),
 ("arrow keys", H("5380672c578067325f8067065380671260321f3c00014eb90000a11a544f6000015c42274eb90000a11a544f6000014e"),
  H("5380672c57806732"          # subq #1 / beq Home / subq #3 / beq End
    "5f807201b0416310"          # subq.l #7,d0 / moveq #1,d1 / cmp.w d1,d0 / bls page: Page Up gives 0, Page Down 1
    "04400013b0416004"          # subi.w #$13,d0 / cmp.w d1,d0 / bra over: Up gives 0, Down 1
    "0000a11a"                  # not run: the loader relocates this long
    "622672039240"              # over: bhi any other key / moveq #3,d1 / page: sub.w d0,d1
    "1f014eb90000a11a544f6000014e")),   # move.b d1,-(a7) / jsr ScrollPageMainWindow / addq / bra done
 ("scroll by line", H("554f2f0aa960301f3800594f2f0aa95a201f36004a2e00086606300348c06006300348c04480320448c1d2802f01"),
  H("554f2f0aa960301f48c02600"  # value of the scroll bar -> d3
    "594f2f0aa95a201f48c0"      # its page size -> d0
    "082e000100086702e688"      # btst #1,8(a6) / beq / lsr.l #3,d0
    "082e0000000867024480"      # btst #0,8(a6) / beq / neg.l d0
    "d0832f00"))]               # add.l d3,d0 / push, then the old jsr
d = bytearray(open(sys.argv[1], "rb").read())
for name, old, new in P:
    assert len(old) == len(new), (name, len(old), len(new))
    if d.count(new) == 1 and not d.count(old): print(name, "already patched"); continue
    assert d.count(old) == 1, f"{name}: pattern found {d.count(old)} times"
    i = d.index(old); d[i:i + len(old)] = new; print(f"{name}: patched at {i:#x}")
open(sys.argv[1], "wb").write(d)
