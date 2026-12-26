#!/usr/bin/env python3
"""End-to-end audio QC for the physical pico-mac board.

This intentionally keeps the currently flashed baseline image. It drives
the board through the UART bridge, records the headphone output through an
ALSA capture device, and writes artifacts plus a text report.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import subprocess
import sys
import time
import wave
from pathlib import Path

import numpy as np

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

from pico_bridge import Bridge  # noqa: E402


AUDIO_STATS_RE = re.compile(
    r"underruns=(\d+) dropped=(\d+) ring=(\d+) irq=(\d+) "
    r"mclk=(\d+) i2s_target_mHz=(\d+) i2s_actual_mHz=(\d+) "
    r"i2s_div_fixed8=(\d+)"
)
CLOCK_RE = re.compile(r"emulated_us=(\d+) wall_us=(\d+)")


def run_arecord(device: str, channels: int, seconds: float, out: Path) -> subprocess.Popen:
    out.parent.mkdir(parents=True, exist_ok=True)
    return subprocess.Popen([
        "arecord",
        "-D", device,
        "-f", "S16_LE",
        "-c", str(channels),
        "-r", "48000",
        "-d", str(math.ceil(seconds)),
        str(out),
    ], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def finish_arecord(proc: subprocess.Popen, label: str, timeout: float = 120.0) -> None:
    stdout, stderr = proc.communicate(timeout=timeout)
    if proc.returncode != 0:
        raise RuntimeError(f"arecord failed during {label}: {stdout}\n{stderr}")


def read_wav(path: Path) -> tuple[int, np.ndarray]:
    with wave.open(str(path), "rb") as wf:
        sr = wf.getframerate()
        channels = wf.getnchannels()
        width = wf.getsampwidth()
        raw = wf.readframes(wf.getnframes())
    if width != 2:
        raise RuntimeError(f"unsupported sample width in {path}: {width}")
    data = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
    if channels > 1:
        data = data.reshape(-1, channels).mean(axis=1)
    data -= float(np.mean(data)) if data.size else 0.0
    return sr, data


def window_rms(data: np.ndarray, sr: int, win_s: float = 0.05) -> np.ndarray:
    win = max(1, int(sr * win_s))
    n = data.size // win
    if n == 0:
        return np.array([], dtype=np.float64)
    trimmed = data[:n * win].reshape(n, win)
    return np.sqrt(np.mean(trimmed * trimmed, axis=1))


def dominant_freqs(data: np.ndarray, sr: int, win_s: float = 1.0,
                   hop_s: float = 0.5) -> list[dict]:
    win = int(sr * win_s)
    hop = int(sr * hop_s)
    if data.size < win:
        return []
    taper = np.hanning(win)
    freqs = np.fft.rfftfreq(win, 1.0 / sr)
    band = (freqs >= 50.0) & (freqs <= 3000.0)
    out: list[dict] = []
    for start in range(0, data.size - win + 1, hop):
        chunk = data[start:start + win]
        rms = float(np.sqrt(np.mean(chunk * chunk)))
        if rms < 0.002:
            continue
        spec = np.abs(np.fft.rfft(chunk * taper))
        spec_band = spec[band]
        if not spec_band.size:
            continue
        idx_band = int(np.argmax(spec_band))
        peak_freq = float(freqs[band][idx_band])
        peak = float(spec_band[idx_band])
        median = float(np.median(spec_band)) + 1e-12
        out.append({
            "t_s": start / sr,
            "rms": rms,
            "freq_hz": peak_freq,
            "peak_to_median": peak / median,
        })
    return out


def audio_summary(path: Path) -> dict:
    sr, data = read_wav(path)
    abs_data = np.abs(data)
    rms_env = window_rms(data, sr)
    rms = float(np.sqrt(np.mean(data * data))) if data.size else 0.0
    peak = float(np.max(abs_data)) if data.size else 0.0
    clipped_frac = float(np.mean(abs_data > 0.98)) if data.size else 0.0
    if rms_env.size:
        active_threshold = 0.003
        active_frac = float(np.mean(rms_env > active_threshold))
        silent_frac = float(np.mean(rms_env < 0.003))
    else:
        active_threshold = 0.003
        active_frac = 0.0
        silent_frac = 1.0
    diffs = np.abs(np.diff(data)) if data.size > 1 else np.array([])
    click_rate = float(np.mean(diffs > 0.75) * sr) if diffs.size else 0.0
    return {
        "path": str(path),
        "sample_rate": sr,
        "duration_s": data.size / sr if sr else 0.0,
        "rms": rms,
        "peak": peak,
        "clipped_frac": clipped_frac,
        "active_frac": active_frac,
        "silent_frac": silent_frac,
        "active_threshold": active_threshold,
        "click_rate_per_s": click_rate,
        "dominant": dominant_freqs(data, sr),
    }


def count_bursts(path: Path) -> int:
    sr, data = read_wav(path)
    env = window_rms(data, sr, 0.05)
    if not env.size:
        return 0
    threshold = max(0.008, float(np.median(env)) * 5.0)
    active = env > threshold
    bursts = 0
    in_burst = False
    quiet = 0
    for flag in active:
        if flag and not in_burst:
            bursts += 1
            in_burst = True
            quiet = 0
        elif not flag and in_burst:
            quiet += 1
            if quiet >= 4:
                in_burst = False
        elif flag:
            quiet = 0
    return bursts


def raw_cmd(bridge: Bridge, line: str, marker: str = "INJECT",
            timeout: float = 3.0) -> str:
    bridge.send(line)
    return bridge.read_until(marker, timeout)


def audio_stats(bridge: Bridge) -> dict:
    txt = raw_cmd(bridge, "audio_stats", "INJECT audio_stats", 3.0)
    m = AUDIO_STATS_RE.search(txt)
    if not m:
        return {"raw": txt.strip()}
    keys = [
        "underruns", "dropped", "ring", "irq", "mclk", "i2s_target_mHz",
        "i2s_actual_mHz", "i2s_div_fixed8",
    ]
    return dict(zip(keys, (int(x) for x in m.groups())))


def clock_sample(bridge: Bridge) -> dict:
    txt = raw_cmd(bridge, "clock", "INJECT clock", 3.0)
    m = CLOCK_RE.search(txt)
    if not m:
        return {"raw": txt.strip()}
    return {"emulated_us": int(m.group(1)), "wall_us": int(m.group(2))}


def delta(a: dict, b: dict, key: str) -> int | None:
    return b.get(key) - a.get(key) if key in a and key in b else None


def verdict(name: str, passed: bool, detail: str) -> dict:
    return {"name": name, "passed": bool(passed), "detail": detail}


def do_tone_qc(bridge: Bridge, device: str, channels: int,
               out_dir: Path) -> tuple[dict, list[dict]]:
    wav = out_dir / "tone_440_1000.wav"
    before = audio_stats(bridge)
    proc = run_arecord(device, channels, 10.0, wav)
    time.sleep(0.5)
    raw_cmd(bridge, "test_tone on", "INJECT test_tone", 3.0)
    time.sleep(8.0)
    raw_cmd(bridge, "test_tone off", "INJECT test_tone", 3.0)
    finish_arecord(proc, "test tone")
    after = audio_stats(bridge)
    summary = audio_summary(wav)
    dom = summary["dominant"]
    near_440 = [d for d in dom if 425.0 <= d["freq_hz"] <= 455.0]
    near_1000 = [d for d in dom if 970.0 <= d["freq_hz"] <= 1030.0]
    checks = [
        verdict("tone has 440 Hz segment", len(near_440) >= 2,
                f"{len(near_440)} windows near 440 Hz"),
        verdict("tone has 1000 Hz segment", len(near_1000) >= 2,
                f"{len(near_1000)} windows near 1000 Hz"),
        verdict("tone not clipped", summary["clipped_frac"] < 0.001,
                f"clipped_frac={summary['clipped_frac']:.6f}"),
        verdict("tone no new underruns", (delta(before, after, "underruns") or 0) == 0,
                f"underrun_delta={delta(before, after, 'underruns')}"),
    ]
    summary["stats_before"] = before
    summary["stats_after"] = after
    return summary, checks


def do_alert_qc(bridge: Bridge, device: str, channels: int,
                out_dir: Path) -> tuple[dict, list[dict]]:
    wav = out_dir / "alerts_5_6_8_9.wav"
    before = audio_stats(bridge)
    proc = run_arecord(device, channels, 9.0, wav)
    time.sleep(0.5)
    for alert_id in (5, 6, 8, 9):
        raw_cmd(bridge, f"alert {alert_id}", "INJECT", 3.0)
        time.sleep(1.5)
    finish_arecord(proc, "alerts")
    after = audio_stats(bridge)
    summary = audio_summary(wav)
    bursts = count_bursts(wav)
    checks = [
        verdict("alerts audible", summary["rms"] > 0.003,
                f"rms={summary['rms']:.5f}"),
        verdict("alerts have separate bursts", bursts >= 4,
                f"bursts={bursts}"),
        verdict("alerts not clipped", summary["clipped_frac"] < 0.005,
                f"clipped_frac={summary['clipped_frac']:.6f}"),
        verdict("alerts no new underruns", (delta(before, after, "underruns") or 0) == 0,
                f"underrun_delta={delta(before, after, 'underruns')}"),
    ]
    summary["bursts"] = bursts
    summary["stats_before"] = before
    summary["stats_after"] = after
    return summary, checks


def launch_bad_apple(bridge: Bridge) -> None:
    # Start from a clean Finder desktop. The baseline image keeps the
    # disk icon at top-right; opening it gives a deterministic root
    # window, then Programs opens at the same top-left position.
    bridge.moveto(766, 50)
    bridge.dblclick()
    time.sleep(1.5)
    bridge.moveto(215, 112)
    bridge.dblclick()
    time.sleep(1.5)
    bridge.moveto(63, 160)
    time.sleep(0.15)
    bridge.dblclick()


def do_bad_apple_qc(bridge: Bridge, device: str, out_dir: Path,
                    channels: int, duration: float) -> tuple[dict, list[dict]]:
    before_png = out_dir / "finder_before_bad_apple.png"
    after_png = out_dir / "bad_apple_after_launch.png"
    bridge.save_fb_png(before_png)
    before_stats = audio_stats(bridge)
    c0 = clock_sample(bridge)
    wav = out_dir / "bad_apple_user_flow.wav"
    proc = run_arecord(device, channels, duration, wav)
    time.sleep(0.5)
    launch_bad_apple(bridge)
    time.sleep(5.0)
    curap = bridge.curap()
    tick = bridge.measure_vtick_rate(duration=max(5.0, min(12.0, duration - 8.0)))
    finish_arecord(proc, "bad apple user flow")
    c1 = clock_sample(bridge)
    after_stats = audio_stats(bridge)
    bridge.save_fb_png(after_png)
    summary = audio_summary(wav)
    ratio = None
    if "emulated_us" in c0 and "emulated_us" in c1:
        de = c1["emulated_us"] - c0["emulated_us"]
        dw = c1["wall_us"] - c0["wall_us"]
        ratio = de / dw if dw else None
    checks = [
        verdict("Bad Apple launched", "Bad Apple" in curap,
                f"curap={curap!r}"),
        verdict("Bad Apple audio active", summary["active_frac"] > 0.08 and summary["rms"] > 0.002,
                f"active_frac={summary['active_frac']:.3f} rms={summary['rms']:.5f}"),
        verdict("Bad Apple audio not clipped", summary["clipped_frac"] < 0.01,
                f"clipped_frac={summary['clipped_frac']:.6f}"),
        verdict("Bad Apple no new underruns", (delta(before_stats, after_stats, "underruns") or 0) == 0,
                f"underrun_delta={delta(before_stats, after_stats, 'underruns')}"),
    ]
    if ratio is not None:
        checks.append(verdict("emulator clock near realtime", 0.995 <= ratio <= 1.005,
                              f"ratio={ratio:.6f}"))
    if tick:
        checks.append(verdict("Bad Apple V_TICK near 60 Hz", tick["pct_60hz"] >= 98.0,
                              f"{tick['rate_hz']:.2f} Hz, {tick['pct_60hz']:.1f}%"))
    summary.update({
        "curap": curap,
        "tickrate": tick,
        "clock_before": c0,
        "clock_after": c1,
        "clock_ratio": ratio,
        "stats_before": before_stats,
        "stats_after": after_stats,
        "before_png": str(before_png),
        "after_png": str(after_png),
    })
    return summary, checks


def write_report(out_dir: Path, result: dict) -> None:
    (out_dir / "report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    lines = ["Audio Deep QC Report", ""]
    for section in ("tone", "alerts", "bad_apple"):
        lines.append(f"[{section}]")
        for check in result[section]["checks"]:
            mark = "PASS" if check["passed"] else "FAIL"
            lines.append(f"{mark:4s} {check['name']}: {check['detail']}")
        lines.append("")
    all_checks = [
        c for section in ("tone", "alerts", "bad_apple")
        for c in result[section]["checks"]
    ]
    lines.append(f"Overall: {'PASS' if all(c['passed'] for c in all_checks) else 'FAIL'}")
    (out_dir / "report.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/ttyAMA0")
    ap.add_argument("--capture-device", default="hw:CARD=Device,DEV=0")
    ap.add_argument("--capture-channels", type=int, default=1)
    ap.add_argument("--out-dir", type=Path, default=Path("/tmp/pico_audio_qc"))
    ap.add_argument("--bad-apple-sec", type=float, default=30.0)
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    bridge = Bridge(args.port)
    if not bridge.ping():
        raise SystemExit("board did not respond to UART ping")

    result: dict = {
        "port": args.port,
        "capture_device": args.capture_device,
        "capture_channels": args.capture_channels,
        "started_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
    }
    tone_summary, tone_checks = do_tone_qc(
        bridge, args.capture_device, args.capture_channels, args.out_dir
    )
    result["tone"] = {"summary": tone_summary, "checks": tone_checks}
    alert_summary, alert_checks = do_alert_qc(
        bridge, args.capture_device, args.capture_channels, args.out_dir
    )
    result["alerts"] = {"summary": alert_summary, "checks": alert_checks}
    bad_summary, bad_checks = do_bad_apple_qc(
        bridge, args.capture_device, args.out_dir, args.capture_channels,
        args.bad_apple_sec
    )
    result["bad_apple"] = {"summary": bad_summary, "checks": bad_checks}
    write_report(args.out_dir, result)

    for section in ("tone", "alerts", "bad_apple"):
        print(f"[{section}]")
        for check in result[section]["checks"]:
            print(f"  {'PASS' if check['passed'] else 'FAIL'} {check['name']}: {check['detail']}")
    all_ok = all(
        check["passed"]
        for section in ("tone", "alerts", "bad_apple")
        for check in result[section]["checks"]
    )
    print(f"Artifacts: {args.out_dir}")
    print(f"Overall: {'PASS' if all_ok else 'FAIL'}")
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
