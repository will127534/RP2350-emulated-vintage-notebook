#!/usr/bin/env python3
"""QC the 1-bpp LCD pipeline end-to-end.

Always starts from a cold reset so every run is reproducible. The flow:

  1. Open the UART serial port (drains any pre-reset junk).
  2. Trigger a cold reset via openocd (no reprogramming — fast path).
  3. Capture UART for --capture-sec seconds while the firmware boots.
  4. Verify every boot marker. All must be present.
  5. Liveness probe (ping) over the UART bridge.
  6. Dump the 800x600 1-bpp Mac framebuffer via the `fb` UART command
     and save fb.png (visual record) + fb.bin (pixel-exact diffs).
  7. Pixel sanity — black fraction in Mac-UI range, menubar has
     content, framebuffer is not frozen.

Pass/fail rolls up at the end. Exit code is the number of failed checks.

There is no --skip-* flag. The whole point of this harness is that a
"PASS" line means we cold-booted, captured the boot, verified every
marker, and confirmed the LCD pipeline is producing pixels.
"""
from __future__ import annotations

import argparse
import glob
import re
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pico_bridge import Bridge  # noqa: E402


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OPENOCD_CFG = REPO_ROOT / "tools" / "openocd-rpi5-gpio20-gpio21.cfg"


def default_uart() -> str:
    if Path("/dev/ttyAMA0").exists():
        return "/dev/ttyAMA0"
    cands = sorted(glob.glob("/dev/serial/by-id/*CMSIS-DAP*-if01"))
    return cands[0] if cands else "/dev/ttyAMA0"


# Boot markers expected after cold reset. (regex, human label).
# Order is loose — we just check each is present somewhere in the log.
BOOT_MARKERS = [
    (r"Boot count=\d+ reset_cause=0x[0-9a-f]+",
                                             "reset cause"),
    (r"Clock sys=\d+ Hz",                    "clock + voltage"),
    (r"PSRAM detected: (\d+) bytes",         "PSRAM detected"),
    (r"Using built-in flash image \((\d+) bytes\)",
                                             "embedded HFS image"),
    (r"Audio ready",                         "audio init"),
    (r"Launching core 1",                    "core 1 launch"),
]

# Patterns that, if found, indicate trouble. The vec4 @ 0x594 ROM CPU
# probe is the one documented benign exception.
FAULT_MARKERS = [
    r"FATAL",
    r"PANIC",
    r"PSRAM stress FAIL",
    r"GUEST EXC vector=(?!4 \(illegal\) pc=00400594)",
]


@dataclass
class Check:
    name: str
    passed: bool
    detail: str = ""


def cold_reset(openocd_cfg: Path) -> Check:
    """Run openocd just long enough to issue cold_reset rp2350. Does not
    reprogram. Returns a Check that reports openocd exit status."""
    cmd = [
        "openocd",
        "-f", str(openocd_cfg),
        "-c", "adapter speed 1000; init; cold_reset rp2350; exit",
    ]
    try:
        proc = subprocess.run(
            cmd, capture_output=True, text=True, timeout=15,
        )
    except subprocess.TimeoutExpired:
        return Check("reset: openocd cold_reset", False,
                     "timed out after 15 s")
    except FileNotFoundError:
        return Check("reset: openocd cold_reset", False,
                     "openocd binary not found in PATH")
    if proc.returncode != 0:
        # Stick the last few lines of stderr in the detail to make
        # debugging easier (openocd writes its progress to stderr).
        tail = "\n".join(proc.stderr.strip().splitlines()[-3:])
        return Check("reset: openocd cold_reset", False,
                     f"rc={proc.returncode}; stderr_tail={tail!r}")
    return Check("reset: openocd cold_reset", True, "rc=0")


def capture_boot(port: str, seconds: float) -> tuple[str, Bridge]:
    """Open the serial port, drain pre-reset junk, then capture for
    `seconds`. Returns (log_text, open_bridge). Caller should reuse
    the bridge for follow-up commands so we don't re-open the port."""
    b = Bridge(port)
    # Bridge.__init__ already calls reset_input_buffer(). The cold
    # reset is triggered immediately before this function in main(),
    # so the boot output starts arriving within the first few ms.
    text = b.read_for(seconds)
    return text, b


def wait_for_finder(b: Bridge, timeout: float) -> tuple[Check, str]:
    """Poll CurApName ($910) until it reports 'Finder' or we time out.

    Without this, FB dumps caught mid-boot show the gray desktop pattern
    before the menubar paints, which fools the menubar-content check
    into a false negative."""
    deadline = time.time() + timeout
    last = ""
    while time.time() < deadline:
        try:
            name = b.curap().strip()
        except Exception:
            name = ""
        if name:
            last = name
            if name == "Finder":
                elapsed = timeout - (deadline - time.time())
                return (
                    Check("finder: reached Finder",
                          True,
                          f"curap='Finder' after {elapsed:.1f}s"),
                    name,
                )
        time.sleep(0.5)
    return (
        Check("finder: reached Finder",
              False,
              f"timed out after {timeout:.0f}s; last curap={last!r}"),
        last,
    )


def check_boot(log: str) -> list[Check]:
    out: list[Check] = []
    for pat, label in BOOT_MARKERS:
        m = re.search(pat, log)
        if m:
            extra = f" (groups={m.groups()})" if m.groups() else ""
            out.append(Check(f"boot: {label}", True, m.group(0) + extra))
        else:
            out.append(Check(f"boot: {label}", False, "marker not found"))
    faults: list[str] = []
    for pat in FAULT_MARKERS:
        for m in re.finditer(pat, log):
            faults.append(m.group(0))
    out.append(Check("boot: no fatal markers",
                     not faults,
                     "; ".join(faults[:3]) if faults else "clean"))
    return out


def dump_fb(b: Bridge, png_path: Path, bin_path: Path
            ) -> tuple[Check, bytes | None]:
    """Pull the 800x600 1-bpp Mac framebuffer over UART. Save raw + PNG."""
    try:
        raw = b.fb()
        bin_path.write_bytes(raw)
        b.save_fb_png(png_path)
        size_ok = len(raw) == 800 * 600 // 8
        return (
            Check(
                "fb: dump",
                size_ok,
                f"{len(raw)} bytes raw → {bin_path.name}, {png_path.name}",
            ),
            raw if size_ok else None,
        )
    except Exception as e:
        return Check("fb: dump", False, f"exception: {e}"), None


def check_pixels(raw: bytes) -> list[Check]:
    out: list[Check] = []

    # Mac convention: 1 = black, 0 = white. So popcount = black pixel count.
    bits_set = sum(bin(b).count("1") for b in raw)
    total_bits = len(raw) * 8
    black_frac = bits_set / total_bits

    out.append(Check(
        "fb: not all-white",
        bits_set > 0,
        f"{bits_set} black bits out of {total_bits}",
    ))
    out.append(Check(
        "fb: not all-black",
        bits_set < total_bits,
        f"{total_bits - bits_set} white bits",
    ))
    # Mac-UI range is wide because the System 7 desktop's 5/8-gray
    # dither pattern (bytes 0xb6/0xdb/0x6d) is 62.5% black bits. A
    # mostly-desktop screen lands around 50–65%. The lower bound just
    # rules out a frozen white screen.
    out.append(Check(
        "fb: black fraction in Mac-UI range (0.5–70%)",
        0.005 <= black_frac <= 0.70,
        f"black_frac={black_frac:.3%}",
    ))

    # Menubar = top 20 rows. Mostly white (~95% white) with apple icon
    # + menu titles giving 2–15% black. The upper bound catches a
    # menubar that's still showing the desktop dither (would be ~62%).
    bytes_per_row = 800 // 8  # = 100
    menubar = raw[: 20 * bytes_per_row]
    menubar_bits = sum(bin(b).count("1") for b in menubar)
    menubar_frac = menubar_bits / (len(menubar) * 8)
    out.append(Check(
        "fb: menubar mostly white with content (top 20 rows, 1–25% black)",
        0.01 <= menubar_frac <= 0.25,
        f"menubar black_frac={menubar_frac:.3%}",
    ))

    # Body region (rows 30-end, skipping menubar) is the desktop and
    # window content. Menubar should differ noticeably from body
    # because it's mostly white with menu titles, while the desktop is
    # the 5/8-gray dither (bytes 0xb6/0xdb/0x6d). If menubar and body
    # have the same byte histogram the menubar is unrendered.
    body = raw[30 * bytes_per_row :]
    body_bits = sum(bin(x).count("1") for x in body)
    body_frac = body_bits / (len(body) * 8)
    out.append(Check(
        "fb: menubar distinct from desktop body",
        abs(menubar_frac - body_frac) > 0.05,
        f"menubar={menubar_frac:.3%} body={body_frac:.3%} "
        f"|delta|={abs(menubar_frac - body_frac):.3%}",
    ))

    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=default_uart(),
                    help="UART device (default: /dev/ttyAMA0 if present)")
    ap.add_argument("--openocd-cfg", type=Path, default=DEFAULT_OPENOCD_CFG,
                    help="openocd config used to drive cold_reset")
    ap.add_argument("--capture-sec", type=float, default=8.0,
                    help="Seconds to capture UART after cold reset "
                         "(default: 8, must cover boot to 'Launching core 1')")
    ap.add_argument("--finder-timeout", type=float, default=45.0,
                    help="Max seconds to wait for CurApName=='Finder' "
                         "before dumping the framebuffer (default: 45)")
    ap.add_argument("--out-dir", type=Path, default=Path("/tmp/qc_lcd_1bpp"),
                    help="Where to drop fb.png, fb.bin, and uart_capture.log")
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)

    print(f"== UART {args.port}")
    print(f"== openocd {args.openocd_cfg}")
    print(f"== out    {args.out_dir}")
    print()

    checks: list[Check] = []

    # Drain any pending UART data BEFORE we trigger reset, so the
    # capture window starts clean. We discard the bridge afterwards
    # because openocd's reset takes ~2 s and we want a fresh port for
    # the actual capture (Bridge.__init__ resets the input buffer).
    try:
        Bridge(args.port).s.close()
    except Exception:
        pass

    print(f"-- triggering cold reset")
    reset_check = cold_reset(args.openocd_cfg)
    checks.append(reset_check)
    if not reset_check.passed:
        # No point continuing; the board is in an unknown state.
        print(f"  cold reset FAILED: {reset_check.detail}")
        for c in checks:
            print(f"  [{'PASS' if c.passed else 'FAIL'}] {c.name}: {c.detail}")
        return 1

    print(f"-- capturing UART for {args.capture_sec}s")
    log_text, b = capture_boot(args.port, args.capture_sec)
    snap = args.out_dir / "uart_capture.log"
    snap.write_text(log_text)
    print(f"   saved {len(log_text)} bytes to {snap}")

    checks.extend(check_boot(log_text))

    # Active liveness probe — confirms the UART bridge is responsive
    # AFTER the boot window. Does not depend on chatty UART output.
    try:
        alive = b.ping()
        checks.append(Check("liveness: ping",
                            alive,
                            "firmware echoed INJECT pong" if alive
                            else "no INJECT pong within 2 s"))
    except Exception as e:
        checks.append(Check("liveness: ping", False, f"exception: {e}"))

    # Wait for Finder to be the foreground app before dumping the FB,
    # so the menubar is painted and pixel checks see a real Mac UI.
    print(f"-- waiting up to {args.finder_timeout}s for CurApName=='Finder'")
    finder_check, _ = wait_for_finder(b, args.finder_timeout)
    checks.append(finder_check)

    png = args.out_dir / "fb.png"
    bin_ = args.out_dir / "fb.bin"
    fb_check, raw = dump_fb(b, png, bin_)
    checks.append(fb_check)
    if raw is not None:
        checks.extend(check_pixels(raw))

    print()
    fails = 0
    for c in checks:
        tag = "PASS" if c.passed else "FAIL"
        print(f"  [{tag}] {c.name:<48s} {c.detail}")
        if not c.passed:
            fails += 1
    print()
    print(f"== {len(checks) - fails}/{len(checks)} checks passed", end="")
    if fails:
        print(f"  ({fails} FAIL)")
    else:
        print("  (all PASS)")
    return fails


if __name__ == "__main__":
    sys.exit(main())
