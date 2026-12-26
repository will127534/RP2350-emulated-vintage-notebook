#!/usr/bin/env python3
"""m33prof.py <elf> <samples> : functions, then source lines (innermost inlined place excluded, outermost line in run)"""
import sys, subprocess, collections, re
import os
A = os.path.join(os.environ.get("ARM_GCC_BIN", r"C:\Program Files (x86)\GNU Arm Embedded Toolchain\10 2021.10\bin"), "arm-none-eabi-")
elf, f = sys.argv[1:3]
c = collections.Counter(int(l, 16) for l in open(f)); tot = sum(c.values())
syms = []
for l in subprocess.run([A + "nm", "-n", elf], capture_output=True, text=True).stdout.split("\n"):
    m = re.match(r"([0-9a-f]+) [tT] (\S+)", l)
    if m and m[2][0] != "$": syms.append((int(m[1], 16) & ~1, m[2]))
import bisect
ks = [s[0] for s in syms]
fn = collections.Counter()
for a, n in c.items():
    i = bisect.bisect_right(ks, a) - 1
    fn[syms[i][1] if i >= 0 else "?"] += n
for k, v in fn.most_common(34): print("%5.1f%% %s" % (100 * v / tot, k))
addrs = list(c)
out = subprocess.run([A + "addr2line", "-a", "-i", "-e", elf], input="\n".join("%x" % a for a in addrs), capture_output=True, text=True).stdout
ln = collections.Counter()
for blk in out.split("0x")[1:]:
    l = blk.strip().split("\n"); a = int(l[0], 16)
    ln[re.sub(r".*[/\\]", "", l[-1]).split(" ")[0]] += c.get(a, 0)
print()
for k, v in ln.most_common(45): print("%5.1f%% %s" % (100 * v / tot, k))
