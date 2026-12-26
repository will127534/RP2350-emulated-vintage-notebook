#!/usr/bin/env python3
"""Drive the pico-mac UART debug bridge.

Commands implemented by pico-mac/src/main.c:uart_inject_handle_line():
  move dx dy             — relative mouse delta
  moveto x y             — teleport cursor (absolute screen pos)
  button down|up         — mouse button state
  click / dblclick       — synthesized at current cursor
  key hidcode down|up    — keyboard
  regs                   — dump 68k registers
  mem addr len           — dump RAM window (hex, max 0x400 bytes)
  fb                     — dump 800x600 1-bpp framebuffer
  curap                  — CurApName ($910)
  sound / alert id / ping
"""
from __future__ import annotations

import argparse
import pathlib
import os
import re
import sys
import time
import serial


DEFAULT_PORT = os.environ.get("PICO_BRIDGE_PORT", "/dev/ttyACM0")   # the serial port of the debug probe


class Bridge:
    def __init__(self, port: str = DEFAULT_PORT, baud: int = 115200):
        self.s = serial.Serial(port, baud, timeout=0.05)
        self.s.reset_input_buffer()
        self.s.reset_output_buffer()

    def send(self, line: str) -> None:
        self.s.write((line + "\n").encode())
        self.s.flush()

    def read_for(self, seconds: float) -> str:
        end = time.time() + seconds
        buf = b""
        while time.time() < end:
            chunk = self.s.read(4096)
            if chunk:
                buf += chunk
        return buf.decode(errors="replace")

    def read_until(self, marker: str, timeout: float = 10.0) -> str:
        end = time.time() + timeout
        buf = b""
        marker_b = marker.encode()
        while time.time() < end:
            chunk = self.s.read(4096)
            if chunk:
                buf += chunk
                if marker_b in buf:
                    break
        return buf.decode(errors="replace")

    # Higher-level helpers
    def ping(self) -> bool:
        self.send("ping")
        return "INJECT pong" in self.read_until("INJECT pong", 2.0)

    def find_bad_apple_a5(self, samples: int = 30, delay: float = 0.05) -> int | None:
        """Sample the live A5 register until we land on one that looks like
        the Bad Apple app's globals. Returns the most common plausible
        candidate, or None if nothing matches.

        The heuristic (mirrors verify_video.py): A5 in RAM range, V_WP at
        a5-72 points into app heap, and the WindowRecord's contRgn
        (wp+118) dereferences to a valid region handle.
        """
        candidates: dict[int, int] = {}
        for _ in range(samples):
            a5 = self.regs().get("a5", 0) & 0xFFFFFF
            if 0x100000 <= a5 < 0x400000:
                wp_bytes = self.mem(a5 - 72, 4)
                if len(wp_bytes) == 4:
                    wp = int.from_bytes(wp_bytes, "big") & 0xFFFFFF
                    if 0x100000 <= wp < 0x3FFD00:
                        crgn = int.from_bytes(self.mem(wp + 118, 4), "big") & 0xFFFFFF
                        if 0 < crgn < 0x400000:
                            candidates[a5] = candidates.get(a5, 0) + 1
            time.sleep(delay)
        if not candidates:
            return None
        return max(candidates, key=candidates.get)

    def read_vtick(self, a5: int) -> int:
        """Return Bad Apple's V_TICK counter (at A5-48, big-endian word)."""
        d = self.mem(a5 - 48, 2)
        return int.from_bytes(d, "big") if len(d) == 2 else 0

    def read_diag(self, a5: int) -> dict | None:
        """Read Bad Apple's diagnostic counters from the workspace.

        Layout mirrors WORK_DIAG_* in bad_apple_player.S:
          prev_tc (long), overruns (long), max_delta (word),
          ticks (long), blits (long).

        V_WORK_PTR lives at A5-92 as a long pointer to the 52 KB app
        workspace; WORK_DIAG_STATE_OFF is 16416 into that workspace
        (16384-byte frame buffer + 32-byte decoder/DM-direct state).
        """
        wp_bytes = self.mem(a5 - 92, 4)
        if len(wp_bytes) != 4:
            return None
        wp = int.from_bytes(wp_bytes, "big") & 0xFFFFFF
        if wp == 0 or wp >= 0x400000:
            return None
        diag_base = wp + 16416
        # Layout: prev_tc(4) overruns(4) max_delta(2) ticks(4) blits(4)
        # pad(2) overrun_hist[8](32) = 52 bytes total.
        d = self.mem(diag_base, 52)
        if len(d) != 52:
            return None
        hist = [int.from_bytes(d[20 + 4*i:24 + 4*i], "big") for i in range(8)]
        return {
            "prev_tc":   int.from_bytes(d[0:4],   "big"),
            "overruns":  int.from_bytes(d[4:8],   "big"),
            "max_delta": int.from_bytes(d[8:10],  "big"),
            "ticks":     int.from_bytes(d[10:14], "big"),
            "blits":     int.from_bytes(d[14:18], "big"),
            "overrun_hist": hist,
        }

    def measure_vtick_rate(self, duration: float = 10.0, a5: int | None = None
                           ) -> dict | None:
        """Measure Bad Apple's V_TICK rate in Hz and % of 60 Hz.

        This is the authoritative tempo indicator — it's the guest's own
        loop counter, ticked once per completed audio/video iteration.
        If this reports below ~55 Hz the guest is overloaded and audio
        will play slow (each tick_loop iteration can't finish inside one
        16.6 ms Mac VBL budget).

        Prefer this over the `clock` UART command, which reports
        emulator-requested `global_time_us` and is not a true tempo
        signal.
        """
        if a5 is None:
            a5 = self.find_bad_apple_a5()
            if a5 is None:
                return None
        t0 = time.time()
        v0 = self.read_vtick(a5)
        d0 = self.read_diag(a5)
        while time.time() - t0 < duration:
            time.sleep(min(0.2, duration - (time.time() - t0)))
        t = time.time()
        v = self.read_vtick(a5)
        d1 = self.read_diag(a5)
        elapsed = t - t0
        rate = (v - v0) / elapsed if elapsed > 0 else 0.0
        result = {
            "a5": a5,
            "vtick_start": v0,
            "vtick_end": v,
            "duration_s": elapsed,
            "rate_hz": rate,
            "pct_60hz": rate / 60.0 * 100,
        }
        if d0 and d1:
            ticks_d = d1["ticks"] - d0["ticks"]
            overruns_d = d1["overruns"] - d0["overruns"]
            blits_d = d1["blits"] - d0["blits"]
            hist_d = [d1["overrun_hist"][i] - d0["overrun_hist"][i] for i in range(8)]
            result.update({
                "ticks_delta": ticks_d,
                "overruns": overruns_d,
                "overrun_pct": (overruns_d / ticks_d * 100) if ticks_d else 0.0,
                "max_delta_ticks": d1["max_delta"],  # cumulative, not delta
                "blits_delta": blits_d,
                "blits_per_sec": blits_d / elapsed if elapsed else 0.0,
                "overrun_hist_delta": hist_d,
            })
        return result

    def _cursor_pos(self) -> tuple[int, int]:
        """Read MTemp (v at $828, h at $82a) from guest RAM."""
        data = self.mem(0x828, 4)
        if len(data) != 4:
            return (0, 0)
        v = int.from_bytes(data[0:2], "big", signed=True)
        h = int.from_bytes(data[2:4], "big", signed=True)
        return (h, v)

    def moveto(self, x: int, y: int, timeout: float = 4.0) -> None:
        """Teleport cursor, then wait until MTemp matches.

        hid_mouse_inject_move only queues a delta; umac walks the cursor
        at 30 px / tick via the SCC mouse queue, so a long jump can take
        many ticks to settle. Poll MTemp to confirm arrival instead of a
        blind sleep.
        """
        self.send(f"moveto {x} {y}")
        self.read_until("INJECT moveto", 2.0)
        end = time.time() + timeout
        while time.time() < end:
            cx, cy = self._cursor_pos()
            if abs(cx - x) <= 1 and abs(cy - y) <= 1:
                return
            # If a prior delta wasn't fully consumed, top it up.
            dx = x - cx
            dy = cy - y  # umac "positive up"
            if abs(dx) > 1 or abs(dy) > 1:
                self.send(f"moveto {x} {y}")
                self.read_until("INJECT moveto", 1.0)
            time.sleep(0.05)

    def click(self) -> None:
        self.send("click")
        self.read_until("INJECT click", 1.0)

    def dblclick(self) -> None:
        self.send("dblclick")
        self.read_until("INJECT dblclick", 1.0)

    def regs(self) -> dict:
        self.send("regs")
        txt = self.read_until("INJECT regs d0", 2.0)
        out: dict[str, int] = {}
        for m in re.finditer(r"(pc|sr|a5|a7|d0|d1|a0|a1)=([0-9a-f]+)", txt):
            out[m.group(1)] = int(m.group(2), 16)
        return out

    def curap(self) -> str:
        self.send("curap")
        txt = self.read_until("INJECT curap", 2.0)
        m = re.search(r'INJECT curap len=\d+ "([^"]*)"', txt)
        return m.group(1) if m else ""

    def mem(self, addr: int, length: int) -> bytes:
        self.send(f"mem {addr:x} {length:x}")
        txt = self.read_until("INJECT mem done", 5.0)
        out = bytearray()
        for line in txt.splitlines():
            if line.startswith("INJECT ") and not line.startswith("INJECT mem"):
                hx = line.split(" ", 1)[1].strip()
                if re.fullmatch(r"[0-9a-f]+", hx):
                    out.extend(bytes.fromhex(hx))
        return bytes(out[:length])

    def fb(self, attempts: int = 3) -> bytes:
        """Dump the 800x600x1bpp Mac framebuffer (60000 bytes)."""
        rows: list[bytes | None] = [None] * 600
        for attempt in range(attempts):
            self.s.reset_input_buffer()
            self.send("fb")
            txt = self.read_until("INJECT fb end", 45.0)
            for line in txt.splitlines():
                m = re.match(r"INJECT fb (\d{3}) ([0-9a-f]+)$", line)
                if m:
                    y = int(m.group(1))
                    if rows[y] is None:
                        rows[y] = bytes.fromhex(m.group(2))
            missing = [i for i, r in enumerate(rows) if r is None]
            if not missing:
                break
        if missing:
            raise RuntimeError(
                f"fb dump missing {len(missing)} rows after {attempts} tries"
            )
        return b"".join(rows)  # type: ignore[arg-type]

    def save_fb_png(self, path: str | pathlib.Path, atomic: bool = True) -> None:
        from PIL import Image, ImageOps

        if atomic:
            self.send("guest_pause")
            self.read_until("INJECT guest_pause", 2.0)
        try:
            raw = self.fb()
        finally:
            if atomic:
                self.send("guest_resume")
                self.read_until("INJECT guest_resume", 2.0)
        img = Image.frombytes("1", (800, 600), raw)
        img = ImageOps.invert(img.convert("L")).convert("1")
        img.save(str(path))


def _cli() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping")
    sub.add_parser("regs")
    sub.add_parser("curap")
    p = sub.add_parser("moveto")
    p.add_argument("x", type=int)
    p.add_argument("y", type=int)
    sub.add_parser("click")
    sub.add_parser("dblclick")
    p = sub.add_parser("fb")
    p.add_argument("out")
    p = sub.add_parser("mem")
    p.add_argument("addr", type=lambda s: int(s, 0))
    p.add_argument("length", type=lambda s: int(s, 0))
    p = sub.add_parser("raw")
    p.add_argument("line")
    p.add_argument("--wait", default="INJECT")
    p.add_argument("--timeout", type=float, default=2.0)
    p = sub.add_parser("tickrate",
                       help="Measure Bad Apple V_TICK rate — authoritative "
                            "playback tempo indicator. Reports Hz and "
                            "percent of 60 Hz real-time.")
    p.add_argument("--duration", type=float, default=10.0)
    args = ap.parse_args()

    b = Bridge(args.port)
    if args.cmd == "ping":
        print("OK" if b.ping() else "NO RESPONSE")
    elif args.cmd == "regs":
        for k, v in b.regs().items():
            print(f"{k}={v:08x}")
    elif args.cmd == "curap":
        print(repr(b.curap()))
    elif args.cmd == "moveto":
        b.moveto(args.x, args.y)
    elif args.cmd == "click":
        b.click()
    elif args.cmd == "dblclick":
        b.dblclick()
    elif args.cmd == "fb":
        b.save_fb_png(args.out)
        print(f"wrote {args.out}")
    elif args.cmd == "mem":
        data = b.mem(args.addr, args.length)
        for i in range(0, len(data), 16):
            line = " ".join(f"{x:02x}" for x in data[i : i + 16])
            print(f"{args.addr + i:08x}  {line}")
    elif args.cmd == "raw":
        b.send(args.line)
        print(b.read_until(args.wait, args.timeout))
    elif args.cmd == "tickrate":
        res = b.measure_vtick_rate(duration=args.duration)
        if not res:
            print("no Bad Apple A5 found — is the app running?")
        else:
            status = ("OK" if res["pct_60hz"] >= 98
                      else "SLOW" if res["pct_60hz"] < 95
                      else "WARN")
            print(f"a5={res['a5']:08x}  V_TICK {res['vtick_start']}->{res['vtick_end']} "
                  f"over {res['duration_s']:.1f}s")
            print(f"rate={res['rate_hz']:.2f} Hz = {res['pct_60hz']:.1f}% of 60 Hz  [{status}]")
            if res["pct_60hz"] < 98:
                print(f"  implication: audio plays at {res['pct_60hz']/100:.2f}x tempo")
            if "ticks_delta" in res:
                print(f"tick_loop iterations in window: {res['ticks_delta']}")
                print(f"  overruns (tick took >1 VBL): {res['overruns']} "
                      f"({res['overrun_pct']:.1f}% of ticks)")
                print(f"  worst stretch ever observed: {res['max_delta_ticks']} VBLs")
                print(f"  overruns by frame_mod (0=read+decode chunk 0, "
                      f"N-1=blit tick):")
                for i, n in enumerate(res["overrun_hist_delta"]):
                    if n or i < 6:  # show at least first 6 slots
                        marker = "  ← disk read tick" if i == 0 else \
                                 ("  ← blit tick" if i == res["overrun_hist_delta"].index(
                                     max(res["overrun_hist_delta"])) and False else "")
                        print(f"    frame_mod={i}: {n} overruns")
                print(f"frame pacing: {res['blits_delta']} blits in {res['duration_s']:.1f}s "
                      f"= {res['blits_per_sec']:.2f} frames/sec")


if __name__ == "__main__":
    _cli()
