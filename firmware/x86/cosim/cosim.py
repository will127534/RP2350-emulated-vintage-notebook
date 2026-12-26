#!/usr/bin/env python3
"""cosim.py <end> [options] : run two builds of the repeatable PC side by side and find the first instruction at which they differ.
  -a PROG   the reference (default build/ref)          -b PROG   the other one (default build/new)
  -i INI    the machine (default floppy.ini)           -e FILE   input events
  -c N      a checkpoint every N instructions (default 1000000)
  -o DIR    where the traces go (default /dev/shm/cosim_<pid>, removed at the end; a folder given here is kept)
  -H        thorough: the state after every single instruction is hashed, not only at every quantum (several times slower)
  -k N      steps shown before the difference (default 6)
  -t S      give up on a program that writes no checkpoint for S seconds while the other one is ahead (default 60)
  -f FILE   append the result to FILE as well                     -T TEXT   a title for it
Exit code 0: no difference, 1: a difference, 2: something else went wrong.
Passes: 1 checkpoints with a hash of all memory; 2 every quantum between the last equal and the first different checkpoint;
3 one instruction at a time in that quantum; 4 both memories just after that instruction."""
import getopt, os, shutil, struct, subprocess, sys, time
R = struct.Struct("<5Q" + "I" * 25 + "i16s")
NAMES = ["eip", "eflags", "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "es", "cs", "ss", "ds", "fs", "gs", "ldt", "tr",
         "cr0", "cr2", "cr3", "gdt_base", "gdt_limit", "idt_base", "idt_limit"]
QUANTUM = 1024
FL = [(1, "CF"), (4, "PF"), (16, "AF"), (64, "ZF"), (128, "SF"), (256, "TF"), (512, "IF"), (1024, "DF"), (2048, "OF"), (0x4000, "NT"), (0x10000, "RF"), (0x20000, "VM")]

class Rec:
    def __init__(s, b):
        f = R.unpack(b)
        s.vt, s.cycle, s.runhash, s.memhash, s.iohash = f[:5]
        s.r = f[5:30]; s.irq = f[30]; s.code = f[31]
    def d(s): return dict(zip(NAMES, s.r))
    def key(s, coarse): return (s.vt, s.cycle, s.memhash, s.iohash, s.r) + ((s.runhash,) if coarse else ())

def diff(a, b):
    out = []
    if a.vt != b.vt: out.append("vt %d / %d" % (a.vt, b.vt))
    if a.cycle != b.cycle: out.append("instruction count %d / %d" % (a.cycle, b.cycle))
    for n, x, y in zip(NAMES, a.r, b.r):
        if x != y:
            t = "%s %08x / %08x" % (n, x, y)
            if n == "eflags": t += " (" + " ".join("%s %d/%d" % (m, bool(x & k), bool(y & k)) for k, m in FL if (x ^ y) & k) + ")"
            out.append(t)
    if a.memhash != b.memhash: out.append("memory")
    if a.iohash != b.iohash: out.append("port accesses or VGA memory writes")
    if not out and a.runhash != b.runhash: out.append("the running hash only: the states differed earlier and became equal again")
    return out

def show(r):
    d = r.d()
    fl = " ".join(n for k, n in FL if d["eflags"] & k) + " IOPL%d" % (d["eflags"] >> 12 & 3)
    mode = "real" if not d["cr0"] & 1 else "v86" if d["eflags"] & 0x20000 else "prot"
    return ("vt %d  instr %d  %s%s\n    eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x\n"
            "    cs %04x ds %04x es %04x ss %04x fs %04x gs %04x ldt %04x tr %04x  cr0 %08x cr2 %08x cr3 %08x  fl %08x %s\n"
            "    next: %04x:%08x  %s") % ((r.vt, r.cycle, mode, "" if r.irq < 0 else "  [interrupt %02x taken]" % r.irq) +
            tuple(d[k] for k in ("eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp", "cs", "ds", "es", "ss", "fs", "gs", "ldt", "tr", "cr0", "cr2", "cr3", "eflags"))
            + (fl, d["cs"], d["eip"], r.code.hex(" ")))

class Run:
    """one program writing a trace, read while it grows"""
    def __init__(s, prog, ini, trace, args):
        s.prog, s.trace, s.log = prog, trace, trace + ".log"
        open(trace, "wb").close()
        s.p = subprocess.Popen([prog, ini, "-o", trace] + args, stdout=open(s.log, "wb"), stderr=subprocess.STDOUT)
        s.f = open(trace, "rb"); s.buf = b""; s.n = 0; s.last = time.time()
    def get(s):
        """the next record, None if there is none yet, False if there will be none"""
        done = s.p.poll() is not None
        if len(s.buf) < R.size: s.buf += s.f.read(1 << 20)
        if len(s.buf) >= R.size:
            b, s.buf = s.buf[:R.size], s.buf[R.size:]; s.n += 1; s.last = time.time()
            return Rec(b)
        return False if done else None
    def stop(s):
        if s.p.poll() is None: s.p.kill()
        s.p.wait(); s.f.close()
    def tail(s, n=6):
        t = open(s.log, "rb").read().decode("latin1").splitlines()
        return "\n".join("    | " + x[:200] for x in t[-n:])

def compare(a, b, coarse, timeout, keep=6):
    """-> (equal records, last equal ones, record a, record b, why)"""
    last, n = [], 0
    while True:
        ra = rb = None; t0 = time.time()
        while ra is None or rb is None:
            if ra is None: ra = a.get()
            if rb is None: rb = b.get()
            if ra is None or rb is None:
                if (ra is not None or rb is not None) and time.time() - max(t0, a.last if ra is None else b.last) > timeout:
                    return n, last, ra, rb, "%s stands still" % (a.prog if ra is None else b.prog)
                if ra is None and rb is None and time.time() - max(a.last, b.last) > 5 * timeout: return n, last, None, None, "both stand still"
                time.sleep(0.01)
        if ra is False and rb is False:
            if n == 0: sys.exit("neither program wrote a record:\n%s\n%s" % (a.tail(), b.tail()))
            return n, last, None, None, None
        if ra is False and a.p.returncode == -6:   # abort(): a case tiny386 gives up on (a fault while delivering a fault, ...)
            return n, last, None, None, None if n else "%s aborted at once" % a.prog
        if ra is False or rb is False:
            w = a if ra is False else b
            return n, last, ra, rb, "%s ended early (exit code %s)\n%s" % (w.prog, w.p.returncode, w.tail())
        if ra.key(coarse) != rb.key(coarse): return n, last, ra, rb, "state"
        last = (last + [ra])[-keep:]; n += 1

def main():
    if len(sys.argv) < 2: sys.exit(__doc__)
    end = int(float(sys.argv[1]))
    o = dict(getopt.getopt(sys.argv[2:], "a:b:i:e:c:o:k:t:f:T:H")[0])
    A, B = o.get("-a", "build/ref"), o.get("-b", "build/new")
    ini, every, timeout, keep = o.get("-i", "floppy.ini"), int(float(o.get("-c", 1e6))), float(o.get("-t", 60)), int(o.get("-k", 6))
    out = o.get("-o", "/dev/shm/cosim_%d" % os.getpid()); os.makedirs(out, exist_ok=True)
    ev = ["-e", o["-e"]] if "-e" in o else []
    if "-H" in o: ev.append("-H")
    text = []
    def say(*x):
        t = " ".join(str(y) for y in x); text.append(t); print(t, flush=True)
    def both(tag, args, coarse, keep=6):
        a, b = (Run(p, ini, "%s/%s_%s" % (out, tag, w), args + ev) for p, w in ((A, "a"), (B, "b")))
        try: return compare(a, b, coarse, timeout, keep)
        finally: a.stop(); b.stop()
    code = 1
    try:
        t0 = time.time()
        n, last, ra, rb, why = both("1", ["-n", str(end), "-c", str(every)], True)
        if why is None:
            if last[-1].vt < end: say("(ended before %d: %s gave up, a case tiny386 does not handle, or the guest was stuck or shut down; compared up to there)" % (end, A))
            say("no difference between %s and %s: %d checkpoints up to vt %d (%d instructions), %.0f s; run hash %016x, port/VGA hash %016x" %
                (A, B, n, last[-1].vt, last[-1].cycle, time.time() - t0, last[-1].runhash, last[-1].iohash))
            code = 0; return code
        lo = last[-1].vt if last else 0
        hi = max(r.vt for r in (ra, rb) if r) if (ra or rb) else lo + every
        say("%s against %s: checkpoints equal up to vt %d; different at the next, vt %d (%.0f s)" % (A, B, lo, hi, time.time() - t0))
        if why != "state": say(why)
        # pass 2: every quantum in between
        n, last, ra, rb, why2 = both("2", ["-n", str(hi + QUANTUM), "-c", "1000000000000", "-w", "%d:%d:%d" % (lo, hi + QUANTUM, QUANTUM)], True)
        if why2 is None:
            say("the second run did not show it again: one of the two is not repeatable"); return code
        qlo = last[-1].vt if last else 0
        say("last equal quantum: vt %d" % qlo)
        if why2 == "state": say("one quantum later: " + "; ".join(diff(ra, rb)))
        # pass 3: that quantum one instruction at a time
        qhi = qlo + 2 * QUANTUM
        w = ["-c", "1000000000000", "-w", "%d:%d:1" % (qlo, qhi)]
        n, last, ra, rb, why3 = both("3", ["-n", str(qhi)] + w, False, keep)
        if why3 is None:
            say("stepped one instruction at a time the two are equal up to vt %d: the difference needs a long slice (cpui386_step(n), n > 1);"
                " one of the two CPUs depends on how a quantum is cut into calls (CONTRACT.md 2 and 10)" % qhi)
            return code
        say("\nlast equal states (the last one's 'next' is the instruction that goes wrong):")
        for r in last: say("  " + show(r))
        if why3 != "state": say("\nthen: " + why3); return code
        say("\nafter it, %s:\n  %s\nafter it, %s:\n  %s" % (A, show(ra), B, show(rb)))
        l = last[-1]; bits = "real" if not l.r[18] & 1 else "v86" if l.r[1] & 0x20000 else "prot"
        say("\nDIFFERENT after %s [%s] (bytes from CS:EIP on): %s" % (l.code[:10].hex(" ") if l.code != bytes(16) else "?", bits, "; ".join(diff(ra, rb))))
        if ra.memhash != rb.memhash and ra.vt == rb.vt:
            for p, x in ((A, "a"), (B, "b")):
                subprocess.run([p, ini, "-o", out + "/4_" + x, "-n", str(qhi), "-x", "%d:%s/mem_%s" % (ra.vt, out, x)] + w + ev,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ma, mb = open(out + "/mem_a", "rb").read(), open(out + "/mem_b", "rb").read()
            ram = len(ma) - (256 << 10); bad = []
            for p in range(0, len(ma), 4096):
                if ma[p:p + 4096] != mb[p:p + 4096]:
                    bad += [i for i in range(p, min(p + 4096, len(ma))) if ma[i] != mb[i]]
            say("memory: %d bytes differ:" % len(bad), ", ".join(("%x: %02x / %02x" % (i, ma[i], mb[i])) if i < ram else
                ("vga+%x: %02x / %02x" % (i - ram, ma[i], mb[i])) for i in bad[:16]))
        if ra.iohash != rb.iohash:
            for p, x in ((A, "a"), (B, "b")):
                subprocess.run([p, ini, "-n", str(ra.vt), "-o", "/dev/null", "-i", out + "/io_" + x] + w + ev, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            for p, x in ((A, "a"), (B, "b")):
                say("last port / VGA accesses in %s:\n%s" % (p, "\n".join("    " + l.rstrip() for l in open(out + "/io_" + x).readlines()[-4:])))
        return code
    finally:
        if "-f" in o:
            with open(o["-f"], "a") as f:
                f.write("\n## %s %s\n\n```\n%s\n```\n" % (time.strftime("%Y-%m-%d %H:%M"), o.get("-T", "%s against %s, %s" % (A, B, ini)), "\n".join(text)))
        if "-o" not in o: shutil.rmtree(out, ignore_errors=True)
if __name__ == "__main__": sys.exit(main())
