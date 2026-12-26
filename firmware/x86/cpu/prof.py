#!/usr/bin/env python3
"""prof.py <program> <samples> [n] : where the PROF samples of steptime.c fall: functions, then source lines (needs -g -no-pie)"""
import sys, subprocess, collections, re
prog, f = sys.argv[1:3]; n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
c = collections.Counter(l.strip() for l in open(f)); tot = sum(c.values())
out = subprocess.run(["addr2line", "-f", "-e", prog], input="\n".join(c), capture_output=True, text=True).stdout.split("\n")
fn, ln = collections.Counter(), collections.Counter()
for i, a in enumerate(c):
    fn[out[2 * i]] += c[a]; ln[out[2 * i] + " " + re.sub(r".*/|\(.*", "", out[2 * i + 1])] += c[a]
for t in (fn, ln):
    for k, v in t.most_common(n): print("%5.1f%% %s" % (100 * v / tot, k))
    print()
