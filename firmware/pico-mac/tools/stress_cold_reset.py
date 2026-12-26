#!/usr/bin/env python3
"""Cold-reset the board N times and tally Sad Mac failures.

Used to A/B test fixes for the intermittent Sad Mac on cold boot. After
each reset:
  - waits N seconds for the 68k to settle into either Sad Mac or normal
    operation
  - reads the 68k registers via the firmware UART bridge
  - classifies the run as SAD-MAC (sr=$2700 + a7=$4D1F8172, the canonical
    Sad Mac signature) or OK

Sample summary at the end shows total Sad Mac rate plus the failing
register state of the first few Sad Mac hits, in case the failure mode
shifts between runs.

Defaults are conservative: 15 s wait per iteration is enough for ROM
POST to finish (Sad Mac fires within ~5-7 s; reaching the boot splash
takes a few seconds before that).

Detection thresholds:
  SR == 0x2700 AND A7 == 0x4D1F8172 → Sad Mac (Mac Plus ROM signature
  stuffed into A7 by the Sad Mac handler; SR=$2700 means IPL=7
  supervisor, which the Sad Mac handler runs in)

Anything else (PC outside ROM Sad Mac region, A7 != ROM checksum,
etc.) is treated as OK — the board may still be in early boot, but it's
not in the ROM-detected-fault state.
"""
from __future__ import annotations

import argparse
import glob
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pico_bridge import Bridge  # noqa: E402


REPO_ROOT = Path(__file__).resolve().parent.parent


def default_openocd_cfg() -> Path:
    """Pick the right openocd config based on what UART is present.
    USB Debug Probe → cmsis-dap. Direct Pi GPIO probe → gpio cfg."""
    cmsis_uart = sorted(glob.glob("/dev/serial/by-id/*CMSIS-DAP*-if01"))
    if cmsis_uart:
        return REPO_ROOT / "tools" / "openocd-cmsis-dap.cfg"
    return REPO_ROOT / "tools" / "openocd-rpi5-gpio20-gpio21.cfg"


DEFAULT_OPENOCD_CFG = default_openocd_cfg()
# Boot-success classifier: poll CurApName ($910) until it reads "Finder"
# (or any other Finder-family string). Anything else after the deadline
# is a failure. Why curap is the right signal:
#   - The early ROM RAM-clear loop runs for ~25-30 s at PC $400E8E-EA2 —
#     looks like a tight loop but is just clearing RAM. PC samples
#     can't distinguish that from a real Sad Mac stall.
#   - $4D1F8172 in A7 is just the Mac Plus initial SSP loaded from ROM,
#     not a Sad Mac marker. SR & $0700 == $0700 is also normal during
#     early ROM init.
#   - The only conclusive "the Mac booted" signal is the OS reaching
#     Finder, which puts the app name at $910.
FINDER_DEADLINE_S = 60.0
FINDER_POLL_S     = 2.0
# When a run fails, we still record the final PC for diagnostics.
SADMAC_PC_LOW  = 0x00400000
SADMAC_PC_HIGH = 0x00401000     # Sad Mac handler lives in first 4 KB of ROM


def default_uart() -> str:
    cands = sorted(glob.glob("/dev/serial/by-id/*CMSIS-DAP*-if01"))
    if cands:
        return cands[0]
    if Path("/dev/ttyAMA0").exists():
        return "/dev/ttyAMA0"
    return "/dev/ttyACM0"


def cold_reset(openocd_cfg: Path) -> bool:
    cmd = ["openocd", "-f", str(openocd_cfg),
           "-c", "adapter speed 1000; init; cold_reset rp2350; exit"]
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=15)
        return proc.returncode == 0
    except Exception:
        return False


@dataclass
class Result:
    iteration: int
    success: bool                  # reached Finder within deadline
    finder_t: float                # seconds from cold reset to Finder (-1 on fail)
    final_pc: int                  # PC at deadline / Finder reach (for diagnostics)
    final_a0: int
    final_curap: str
    sad_mac: bool                  # PC stuck in early ROM at deadline
    error: str = ""


def classify(port: str, reset_t0: float, deadline_s: float) -> Result:
    """Poll CurApName until it reads 'Finder' or until deadline_s
    seconds after reset. Capture final state for diagnostics."""
    try:
        # Firmware takes ~3 s to come back up after cold reset (PSRAM init,
        # USB enum, audio init). Wait for ping before starting the poll
        # loop so we don't immediately fail with "no ping".
        b = None
        ping_deadline = reset_t0 + 8.0
        while time.time() < ping_deadline:
            try:
                b = Bridge(port)
                if b.ping():
                    break
            except Exception:
                pass
            try:
                if b is not None:
                    b.s.close()
            except Exception:
                pass
            b = None
            time.sleep(0.5)
        if b is None or not b.ping():
            return Result(0, False, -1, 0, 0, "", False,
                          error="firmware did not respond to ping within 8 s")
        deadline = reset_t0 + deadline_s
        last_curap = ""
        while time.time() < deadline:
            try:
                cur = b.curap()
            except Exception:
                cur = ""
            last_curap = cur
            if cur == "Finder":
                regs = b.regs()
                t = time.time() - reset_t0
                return Result(0, True, t,
                              regs.get("pc", 0), regs.get("a0", 0),
                              cur, False)
            time.sleep(FINDER_POLL_S)
        # Timed out without reaching Finder. Snapshot final state.
        regs = b.regs()
        pc = regs.get("pc", 0)
        a0 = regs.get("a0", 0)
        in_early_rom = SADMAC_PC_LOW <= pc < SADMAC_PC_HIGH
        return Result(0, False, -1, pc, a0, last_curap, in_early_rom)
    except Exception as e:
        return Result(0, False, -1, 0, 0, "", False, error=str(e))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=default_uart())
    ap.add_argument("--openocd-cfg", type=Path, default=DEFAULT_OPENOCD_CFG)
    ap.add_argument("-n", "--iterations", type=int, default=20)
    ap.add_argument("--deadline", type=float, default=60.0,
                    help="Max seconds per iteration to reach Finder "
                         "(default: 60)")
    ap.add_argument("--label", default="run",
                    help="Label printed in summary (e.g. 'baseline', 'lcd-paused')")
    args = ap.parse_args()

    print(f"== stress_cold_reset: label={args.label} iterations={args.iterations} "
          f"deadline={args.deadline}s")
    print(f"== UART {args.port}")
    print(f"== openocd {args.openocd_cfg}")
    print()

    results: list[Result] = []
    ok_count = 0
    fail_count = 0
    sad_count = 0
    err_count = 0
    finder_times: list[float] = []

    for i in range(1, args.iterations + 1):
        print(f"[{i:02d}/{args.iterations}] cold reset... ", end="", flush=True)
        ok = cold_reset(args.openocd_cfg)
        if not ok:
            print("OPENOCD FAIL")
            err_count += 1
            continue
        reset_t0 = time.time()
        r = classify(args.port, reset_t0, args.deadline)
        r.iteration = i
        results.append(r)
        if r.error:
            print(f"BRIDGE-ERR ({r.error})")
            err_count += 1
        elif r.success:
            ok_count += 1
            finder_times.append(r.finder_t)
            print(f"OK Finder@{r.finder_t:5.1f}s  pc=${r.final_pc:08x}")
        else:
            fail_count += 1
            tag = "SAD-MAC" if r.sad_mac else "TIMEOUT"
            sad_count += 1 if r.sad_mac else 0
            print(f"FAIL {tag}  pc=${r.final_pc:08x} a0=${r.final_a0:08x} "
                  f"curap={r.final_curap[:20]!r}")

    print()
    print(f"== summary [{args.label}] ==")
    classified = ok_count + fail_count
    print(f"  iterations:       {args.iterations}")
    print(f"  classified:       {classified}")
    print(f"  reached Finder:   {ok_count}  ({ok_count/max(classified,1)*100:.1f}%)")
    print(f"  failed (any):     {fail_count}  ({fail_count/max(classified,1)*100:.1f}%)")
    print(f"    of which Sad Mac (PC stuck in early ROM): {sad_count}")
    print(f"  bridge/openocd:   {err_count}  errors")
    if finder_times:
        print(f"  Finder time: min={min(finder_times):.1f}s "
              f"max={max(finder_times):.1f}s "
              f"mean={sum(finder_times)/len(finder_times):.1f}s")
    if fail_count:
        print(f"  failure details:")
        for r in results:
            if not r.success and not r.error:
                tag = "SAD-MAC" if r.sad_mac else "TIMEOUT"
                print(f"    iter {r.iteration:2d}: {tag} pc=${r.final_pc:08x} "
                      f"a0=${r.final_a0:08x}")
    return fail_count


if __name__ == "__main__":
    sys.exit(main())
