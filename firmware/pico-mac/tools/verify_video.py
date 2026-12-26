#!/usr/bin/env python3
"""Verify Bad Apple playback on hardware.

Decodes the expected video frame from the media file for the player's
current V_TICK, pulls the actual on-screen and in-memory scratch frame
via the UART bridge, and reports per-row diffs + saves a side-by-side
PNG so corruption is immediately visible.
"""
from __future__ import annotations

import argparse
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pico_bridge import Bridge  # noqa: E402


def parse_media(path: Path):
    data = path.read_bytes()
    header = struct.unpack(">4s10H", data[:24])
    magic, version, w, h, rb, frame_ticks, total_ticks, ab, codec, fc, _ = header
    assert magic == b"BAPL" and version == 2 and codec == 0
    return {
        "data": data,
        "width": w,
        "height": h,
        "rowbytes": rb,
        "frame_ticks": frame_ticks,
        "total_ticks": total_ticks,
        "audio_bytes": ab,
        "frame_count": fc,
    }


def packbits_decode(src: bytes, expected_len: int) -> bytes:
    out = bytearray(expected_len)
    i, j = 0, 0
    while j < expected_len and i < len(src):
        n = src[i]
        i += 1
        if n < 128:
            run = n + 1
            out[j:j + run] = src[i:i + run]
            i += run
            j += run
        elif n > 128:
            run = 257 - n
            out[j:j + run] = bytes([src[i]]) * run
            i += 1
            j += run
    return bytes(out)


def render_frame_at(media: dict, target_tick: int) -> bytes:
    """Replay the XOR-delta chain from tick 0 to target_tick inclusive.

    Returns the reconstructed 1-bpp frame (rowbytes * height bytes).
    """
    data = media["data"]
    rb = media["rowbytes"]
    h = media["height"]
    ab = media["audio_bytes"]
    ft = media["frame_ticks"]
    total = media["total_ticks"]
    scratch = bytearray(rb * h)
    pos = 24
    for t in range(min(target_tick + 1, total)):
        pos += ab
        if t % ft == 0:
            vlen = int.from_bytes(data[pos:pos + 2], "big")
            pos += 2
            chunk = data[pos:pos + vlen]
            pos += vlen
            delta = packbits_decode(chunk, rb * h)
            scratch = bytearray(a ^ b for a, b in zip(scratch, delta))
    return bytes(scratch)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--media", default="/tmp/bad_apple_lowq.bin",
                    help="Source media file (must match what's on the board)")
    ap.add_argument("--a5-offset-vtick", type=int, default=-48)
    ap.add_argument("--a5-offset-workptr", type=int, default=-92)
    ap.add_argument("--content-left-bytes", type=int, default=71,
                    help="Screen byte column where video content starts")
    ap.add_argument("--content-top-row", type=int, default=132,
                    help="Screen row where video content starts")
    ap.add_argument("--out", default="/tmp/verify_video.png")
    args = ap.parse_args()

    media = parse_media(Path(args.media))
    w, h, rb = media["width"], media["height"], media["rowbytes"]
    print(f"media: {w}x{h} rowbytes={rb} frame_ticks={media['frame_ticks']}")

    b = Bridge()
    # Sample the live A5 up to 20 times; for each candidate, verify
    # V_WP(a5-72) points into the app heap and dereferences to a
    # plausible WindowPtr with a contRgn handle that makes sense. This
    # avoids stashing into low-mem which trips 68k vector writes.
    a5 = None
    for _ in range(20):
        candidate = b.regs()["a5"] & 0xFFFFFF
        if candidate == 0 or candidate >= 0x400000:
            time.sleep(0.05)
            continue
        wp_bytes = b.mem(candidate - 72, 4)
        if len(wp_bytes) != 4:
            time.sleep(0.05)
            continue
        wp = int.from_bytes(wp_bytes, "big") & 0xFFFFFF
        if 0x100000 <= wp < 0x3FFD00:  # inside app heap, not screen/sound
            # Verify window-ness: contRgn at wp+118 is a RgnHandle
            crgn = int.from_bytes(b.mem(wp + 118, 4), "big") & 0xFFFFFF
            if 0 < crgn < 0x400000:
                a5 = candidate
                break
        time.sleep(0.05)
    if a5 is None:
        raise SystemExit("couldn't locate Bad Apple A5 via sampling — is it running?")

    # Measure V_TICK rate BEFORE pausing the guest — this is the real
    # tempo indicator. If it's < 98% of 60 Hz, audio will play slow and
    # no amount of frame-correctness checking will hide that from a
    # listener. Do a short 5 s window so verify runs stay fast.
    res = b.measure_vtick_rate(duration=5.0, a5=a5)
    if res:
        tag = ("OK" if res["pct_60hz"] >= 98
               else "SLOW" if res["pct_60hz"] < 95
               else "WARN")
        print(f"V_TICK rate: {res['rate_hz']:.2f} Hz = "
              f"{res['pct_60hz']:.1f}% of 60 Hz  [{tag}]")
        if res["pct_60hz"] < 98:
            print(f"  → audio will play at ~{res['pct_60hz']/100:.2f}x tempo")

    # Pause guest so scratch, V_TICK, and framebuffer are all snapshotted
    # at the same 68k instant. Otherwise the 5s hex-dump of the fb lets
    # playback advance several frames between reads.
    b.send("guest_pause")
    b.read_until("INJECT guest_pause", 2.0)
    try:
        vtick = int.from_bytes(b.mem(a5 + args.a5_offset_vtick, 2), "big")
        workptr = int.from_bytes(b.mem(a5 + args.a5_offset_workptr, 4), "big")
        print(f"A5={a5:08x}  V_TICK={vtick}  V_WORK_PTR={workptr:08x}  curap={b.curap()}")
        expected = render_frame_at(media, vtick)
        scratch = b.mem(workptr, rb * h)
        fb = b.fb(attempts=3)  # fb does its own pause/resume; redundant is fine
    finally:
        b.send("guest_resume")
        b.read_until("INJECT guest_resume", 2.0)
    on_screen = bytearray()
    for y in range(args.content_top_row, args.content_top_row + h):
        off = y * 100 + args.content_left_bytes
        on_screen.extend(fb[off:off + rb])

    # Per-row mismatch counts
    print("\n   row  scratch-vs-expected  screen-vs-expected  screen-vs-scratch")
    any_bad = False
    for y in range(h):
        exp = expected[y * rb:(y + 1) * rb]
        sc = bytes(scratch[y * rb:(y + 1) * rb])
        sn = bytes(on_screen[y * rb:(y + 1) * rb])
        se = sum(a != b for a, b in zip(sc, exp))
        ne = sum(a != b for a, b in zip(sn, exp))
        sn_sc = sum(a != b for a, b in zip(sn, sc))
        if se or ne or sn_sc:
            any_bad = True
            flag = "!!"
        else:
            flag = "  "
        if y < 10 or se or ne or sn_sc:
            print(f"  {y:4d}  {se:18d}  {ne:18d}  {sn_sc:18d}  {flag}")

    if not any_bad:
        print("\nALL ROWS MATCH — playback is correct")

    # Make side-by-side PNG
    from PIL import Image, ImageOps

    def bit2img(raw: bytes) -> Image.Image:
        img = Image.frombytes("1", (w, h), bytes(raw))
        return ImageOps.invert(img.convert("L")).convert("1")

    exp_img = bit2img(expected)
    sc_img = bit2img(scratch)
    sn_img = bit2img(on_screen)
    combined = Image.new("1", (w * 3 + 4, h), 0)
    combined.paste(exp_img, (0, 0))
    combined.paste(sc_img, (w + 2, 0))
    combined.paste(sn_img, (2 * (w + 2), 0))
    combined = combined.resize((combined.width * 4, combined.height * 4),
                               Image.NEAREST)
    combined.save(args.out)
    print(f"\nsaved {args.out} (left=expected  middle=scratch  right=onscreen)")


if __name__ == "__main__":
    main()
