#!/usr/bin/env python3
"""End-to-end test harness for the patched pico-mac emulator.

Builds the System 7 image, rebuilds the firmware, flashes via OpenOCD
over the USB Debug Probe CMSIS-DAP path, captures UART for N seconds, parses the machine-readable
`HB *` heartbeat lines in src/audio.c, and asserts on a fixed set of
health checks.

Run from inside pico-mac/:
    python3 tools/e2e_test.py

Fast iteration modes:
    python3 tools/e2e_test.py --skip-build --skip-flash
    python3 tools/e2e_test.py --skip-build
"""

import argparse
import dataclasses
import glob
import re
import subprocess
import sys
import time
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parent.parent
ASSETS = REPO_ROOT.parent / "assets"

# System 6 MultiFinder build (current default — ~1 MiB flash footprint)
SYS6_IMG = ASSETS / "umac_flash_sys6_beep.img"
SYS6_BASE_IMG = ASSETS / "umac_flash_multifinder.img"
SYSTEM608_DIR = REPO_ROOT.parent / "downloads" / "system608" / "unpacked"

# Legacy System 7.0.1 build (kept for regression comparison)
SYS7_IMG = ASSETS / "umac_flash_system7.img"
DONOR_IMG = ASSETS / "umac_flash_minimal.img"
SYS7_EXTRAS_IMG = ASSETS / "umac_flash_multifinder.img"
SYSTEM7_SRC = REPO_ROOT.parent / "downloads" / "system701" / "System7_0_1.img"


def default_uart() -> str:
    """Prefer the Debug Probe UART when it is attached."""
    candidates = sorted(glob.glob(
        "/dev/serial/by-id/*CMSIS-DAP*-if01"
    ))
    if candidates:
        return candidates[0]
    if Path("/dev/ttyAMA0").exists():
        return "/dev/ttyAMA0"
    tty_acm = sorted(glob.glob("/dev/ttyACM*"))
    if tty_acm:
        return tty_acm[0]
    # Last-resort fallback so --help still renders something.
    return "/dev/serial/by-id/usb-CMSIS-DAP-if01"


HB_CURAP = re.compile(
    rb'HB curap="([^"]{0,32})" syserr count=(\d+) '
    rb'last_code=(\d+) \(0x[0-9a-f]+\) last_pc=([0-9a-f]{8})'
)
HB_TICKS = re.compile(
    rb'HB ticks=(\d+) delta=(\d+) wall_dt_us=(\d+) '
    rb'expected=(\d+) ratio=(\d+)%'
)
HB_SOUND = re.compile(
    rb'HB sound p2=(\d+) vol=(\d+) gate=(\d+) act=(\d+) '
    rb'chg=(\d+) nm=(\d+) absd=(\d+) sig=([0-9a-f]+) '
    rb'sb=([0-9a-f]+) lane=(\d+) eff=(\d+) '
    rb'even=([0-9a-f]{8}) odd=([0-9a-f]{8}) '
    rb'pcm=([0-9a-f]{8}) pabs=(\d+) pmin=(-?\d+) pmax=(-?\d+) '
    rb'mO=([0-9a-f]+) m4=([0-9a-f]{8}) '
    rb'aO=([0-9a-f]+) a4=([0-9a-f]{8})'
)
HB_DBG = re.compile(
    rb'HB dbg count=(\d+) d0=([0-9a-f]{8}) '
    rb'a0=([0-9a-f]{8}) pc=([0-9a-f]{8})'
)


@dataclasses.dataclass
class Samples:
    curap: list[tuple[str, int, int, str]] = dataclasses.field(default_factory=list)
    ticks: list[tuple[int, int, int, int, int]] = dataclasses.field(default_factory=list)
    sound: list[dict] = dataclasses.field(default_factory=list)
    dbg: list[tuple[int, int, int, int]] = dataclasses.field(default_factory=list)


@dataclasses.dataclass
class Result:
    id: str
    name: str
    passed: bool
    detail: str


def run(cmd: list[str], cwd: Path | None = None, check: bool = True) -> None:
    print(f"  $ {' '.join(str(c) for c in cmd)}")
    subprocess.run(cmd, cwd=cwd, check=check)


def build_step(build_dir: Path, os_choice: str) -> None:
    if os_choice == "system6":
        print("[build] rebuilding System 6 MultiFinder image...")
        run([
            "python3", "tools/build_multifinder_image.py",
            "--base-image", str(SYS6_BASE_IMG),
            "--system608-dir", str(SYSTEM608_DIR),
            "--output-image", str(SYS6_IMG),
            "--minimal-flash",
            "--image-size", "1179648",
            "--startup-app", "Programs/SysBeep Test",
        ], cwd=REPO_ROOT)
        img = SYS6_IMG
    else:
        print("[build] rebuilding System 7 image...")
        run([
            "python3", "tools/build_system7_image.py",
            "--system7-image", str(SYSTEM7_SRC),
            "--donor-image", str(DONOR_IMG),
            "--extras-image", str(SYS7_EXTRAS_IMG),
            "--output-image", str(SYS7_IMG),
        ], cwd=REPO_ROOT)
        img = SYS7_IMG
    print(f"[build] embedding {img.name} into firmware...")
    run(["bash", "tools/set-disc-image.sh", str(img)], cwd=REPO_ROOT)
    print(f"[build] building firmware in {build_dir}...")
    run(["cmake", "--build", str(build_dir), "-j4"])


def flash_step(build_dir: Path) -> None:
    elf = build_dir / "firmware.elf"
    if not elf.exists():
        raise SystemExit(f"firmware.elf not found: {elf}")
    print("[flash] programming via openocd + cold reset...")
    run([
        "openocd",
        "-f", str(REPO_ROOT / "tools" / "openocd-cmsis-dap.cfg"),
        "-c",
        f"init; program {elf} verify; "
        f"cold_reset rp2350; exit",
    ])


def capture_uart_pyserial(path: str, seconds: int) -> bytes:
    import serial  # type: ignore
    buf = bytearray()
    deadline = time.monotonic() + seconds
    with serial.Serial(path, 115200, timeout=0.25) as port:
        while time.monotonic() < deadline:
            chunk = port.read(4096)
            if chunk:
                buf.extend(chunk)
    return bytes(buf)


def capture_uart_stty(path: str, seconds: int) -> bytes:
    subprocess.run(
        ["stty", "-F", path, "115200", "raw", "-echo", "-ixon", "-ixoff",
         "-crtscts"],
        check=True,
    )
    # `timeout N cat PATH` — simple and portable fallback.
    proc = subprocess.run(
        ["timeout", str(seconds), "cat", path],
        capture_output=True,
    )
    return proc.stdout


def capture_step(uart: str, seconds: int, log_out: Path) -> bytes:
    print(f"[capture] reading UART {uart} for {seconds}s...")
    try:
        import serial  # noqa: F401
        log = capture_uart_pyserial(uart, seconds)
    except ImportError:
        print("  (pyserial not installed — falling back to stty+cat)")
        log = capture_uart_stty(uart, seconds)
    log_out.write_bytes(log)
    print(f"[capture] wrote {len(log)} bytes to {log_out}")
    return log


def parse_heartbeats(log: bytes) -> Samples:
    s = Samples()
    for m in HB_CURAP.finditer(log):
        name = m.group(1).decode("ascii", errors="replace")
        s.curap.append((name, int(m.group(2)), int(m.group(3)),
                        m.group(4).decode("ascii")))
    for m in HB_TICKS.finditer(log):
        s.ticks.append(tuple(int(m.group(i)) for i in range(1, 6)))
    for m in HB_SOUND.finditer(log):
        s.sound.append({
            "p2": int(m.group(1)),
            "vol": int(m.group(2)),
            "gate": int(m.group(3)),
            "act": int(m.group(4)),
            "chg": int(m.group(5)),
            "nm": int(m.group(6)),
            "absd": int(m.group(7)),
            "sig": m.group(8).decode("ascii"),
            "lane": int(m.group(10)),
            "eff": int(m.group(11)),
            "even": m.group(12).decode("ascii"),
            "odd": m.group(13).decode("ascii"),
            "pcm": m.group(14).decode("ascii"),
            "pabs": int(m.group(15)),
            "pmin": int(m.group(16)),
            "pmax": int(m.group(17)),
            "m4": m.group(19).decode("ascii"),
            "a4": m.group(21).decode("ascii"),
        })
    for m in HB_DBG.finditer(log):
        s.dbg.append((int(m.group(1)),
                      int(m.group(2), 16),
                      int(m.group(3), 16),
                      int(m.group(4), 16)))
    return s


def assertion_results(full_log: bytes, log: bytes, s: Samples,
                      flashed: bool) -> list[Result]:
    """`full_log` is the raw UART capture; `log` is truncated to start at
    the boot banner. A1/A2 look at `full_log` so pre-banner firmware
    prints are still visible."""
    results: list[Result] = []

    def add(id_, name, passed, detail=""):
        results.append(Result(id_, name, passed, detail))

    # A1 boot banner — only meaningful if we actually flashed and captured
    # the boot window. In --skip-flash mode, the board booted long before
    # we started capturing, so treat the check as informational.
    banner_seen = b"Enjoyable Mac times now begin" in full_log
    if flashed:
        add("A1", "boot banner",
            banner_seen,
            "found" if banner_seen else "missing")
    else:
        add("A1", "boot banner (skipped, --skip-flash)",
            True,
            "skipped")

    # A2 psram detected — printed before the banner, so check full_log
    psram_seen = b"PSRAM detected" in full_log
    if flashed:
        add("A2", "psram detected",
            psram_seen,
            "found" if psram_seen else "missing")
    else:
        add("A2", "psram detected (skipped, --skip-flash)",
            True,
            "skipped")

    # A3 curap reaches SysBeep Test
    curap_names = sorted({c[0] for c in s.curap})
    add("A3", "curap reaches SysBeep Test",
        any(c[0] == "SysBeep Test" for c in s.curap),
        f"seen: {curap_names!r}")

    # Shared: longest monotonic tick suffix — drops PSRAM-carryover
    # garbage at the start of a cold-reset run. Used by both A4 and A5.
    longest_start = 0
    for i in range(1, len(s.ticks)):
        if s.ticks[i][0] < s.ticks[i - 1][0]:
            longest_start = i

    # A4 tick rate sane. TickCount advances at 60 Hz under idle, but the
    # host falls behind while SysBeep is actively queuing samples — the
    # bridge / I2S / 68K Sound Manager compete for Musashi cycles and we
    # drop to ~60% of real-time. A lower bound of 50% catches a frozen
    # clock without tripping on legitimate SysBeep-induced slow-downs;
    # the upper bound catches a galloping clock. Use the monotonic
    # suffix from A5 so pre-boot garbage ratios are ignored.
    rate_samples = s.ticks[longest_start:]
    healthy = [t for t in rate_samples if 50 <= t[4] <= 110]
    add("A4", "tick rate sane",
        len(healthy) >= 3,
        f"{len(healthy)}/{len(rate_samples)} samples in 50..110% "
        f"(ratios seen: {sorted({t[4] for t in rate_samples})})")

    # A5 tick monotonic. PSRAM is preserved across cold_reset so
    # TickCount at $16A can hold leftover values for the first ~second;
    # we only require the monotonic suffix to be large enough.
    mono_suffix = s.ticks[longest_start:]
    tick_range = ""
    if mono_suffix:
        tick_range = f" ({mono_suffix[0][0]} -> {mono_suffix[-1][0]})"
    add("A5", "tick monotonic",
        len(mono_suffix) >= 5,
        f"{len(mono_suffix)} monotonic samples"
        f" (from offset {longest_start}/{len(s.ticks)}){tick_range}")

    # Heartbeats are emitted together in a single block per ~1 s interval,
    # so index N of each HB_* list corresponds to the same sampling instant
    # as long as the parser saw all of them. Build the set of sample
    # indices where curap == "SysBeep Test" and filter the per-family
    # lists by membership before running A7/A8.
    sysbeep_idx = {i for i, c in enumerate(s.curap) if c[0] == "SysBeep Test"}

    def scoped(lst):
        return [item for i, item in enumerate(lst) if i in sysbeep_idx]

    sysbeep_sound = scoped(s.sound)

    # A7 sound gate engaged — scoped to the SysBeep Test phase so that
    # the boot chime (which also produces gate=1 via ROM) cannot satisfy
    # the check on its own.
    engaged = [snd for snd in sysbeep_sound
               if snd["gate"] == 1 and snd["act"] == 1]
    add("A7", "sound gate engaged during SysBeep Test",
        len(engaged) >= 2,
        f"{len(engaged)} engaged samples out of "
        f"{len(sysbeep_sound)} SysBeep samples "
        f"(total HB sound samples: {len(s.sound)})")

    # A8 auto-selected lane is the live sound lane. The stale bug pinned
    # the bridge to lane 0 even when SysBeep audio lived on lane 1.
    live_lane = [snd for snd in sysbeep_sound
                 if snd["eff"] == 1 and snd["lane"] == 1]
    add("A8", "audio lane resolves to live SysBeep lane",
        len(live_lane) >= 2,
        f"{len(live_lane)} lane-1/effective samples; "
        f"lanes seen: {sorted({snd['lane'] for snd in sysbeep_sound})}")

    # A9 no fatal syserror
    allowed_codes = {0, 40}
    bad = [c for c in s.curap if c[1] > 1 or c[2] not in allowed_codes]
    add("A9", "no fatal syserror",
        len(bad) == 0,
        "clean" if not bad else f"found {bad[:3]}")

    # The old A6 fixed-address breadcrumb check was removed when the
    # SysBeep app stopped scribbling on low memory. If we need a direct
    # guest breadcrumb again, use the reserved 0xAFF0 debug trap and add
    # a separate assertion keyed off HB dbg.

    return results


def print_report(results: list[Result], capture_sec: int) -> bool:
    print()
    print(f"E2E test report (capture {capture_sec}s)")
    width = max(len(r.id) for r in results)
    for r in results:
        mark = "PASS" if r.passed else "FAIL"
        print(f"  [{mark}] {r.id:<{width}}  {r.name} — {r.detail}")
    all_pass = all(r.passed for r in results)
    print()
    print(f"Overall: {'PASS' if all_pass else 'FAIL'}")
    return all_pass


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("--build-dir", type=Path,
                   default=REPO_ROOT / "build")
    p.add_argument("--uart", default=default_uart())
    p.add_argument("--capture-sec", type=int, default=35)
    p.add_argument("--log-out", type=Path, default=Path("/tmp/e2e_uart.log"))
    p.add_argument("--skip-build", action="store_true")
    p.add_argument("--skip-flash", action="store_true")
    p.add_argument("--os", choices=("system6", "system7"), default="system6",
                   help="Which guest OS image to embed and test "
                        "(default: system6, ~1 MiB flash footprint)")
    args = p.parse_args()

    if not args.skip_build:
        build_step(args.build_dir, args.os)

    if not args.skip_flash:
        flash_step(args.build_dir)
    elif not args.skip_build:
        print("[flash] --skip-flash set, board keeps whatever is in flash")

    full_log = capture_step(args.uart, args.capture_sec, args.log_out)
    # Truncate to the most recent boot banner. `rfind` (not `find`) is
    # important here: if the UART buffer carried stale bytes from a
    # previous interrupted run, those may contain their own
    # "Enjoyable Mac times" marker, and locking onto the first one would
    # leave the current-run data after a second, stale heartbeat stream
    # mixed in.
    banner = b"Enjoyable Mac times now begin"
    idx = full_log.rfind(banner)
    log = full_log[idx:] if idx >= 0 else full_log
    if idx >= 0:
        print(f"[parse] truncated {idx} bytes before most recent boot banner")
    samples = parse_heartbeats(log)
    print(f"[parse] curap={len(samples.curap)} ticks={len(samples.ticks)} "
          f"sound={len(samples.sound)} dbg={len(samples.dbg)}")
    results = assertion_results(full_log, log, samples,
                                 flashed=not args.skip_flash)
    ok = print_report(results, args.capture_sec)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
