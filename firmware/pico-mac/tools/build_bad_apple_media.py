#!/usr/bin/env python3
"""Build a compact Bad Apple media file for the classic Mac player.

The on-disk format is a simple sequential stream designed for a tiny 68K app:

Header (big-endian):
  0x00  char[4]  magic      = 'BAPL'
  0x04  uint16   version    = 2
  0x06  uint16   width      = source frame width in pixels (must be /8)
  0x08  uint16   height     = source frame height in pixels
  0x0A  uint16   rowbytes   = width / 8
  0x0C  uint16   frame_ticks  number of 60 Hz ticks between video frames
  0x0E  uint16   total_ticks  total playback ticks
  0x10  uint16   audio_bytes_per_tick
  0x12  uint16   audio_codec
  0x14  uint16   frame_count
  0x16  uint16   reserved   = 0

Then for each tick:
  audio chunk: audio_bytes_per_tick bytes
  if tick % frame_ticks == 0:
    uint16 video_len
    video_len bytes of PackBits-compressed XOR delta data
"""

from __future__ import annotations

import argparse
import math
import struct
import subprocess
import sys
from pathlib import Path


MAGIC = b"BAPL"
VERSION = 2
DEFAULT_FPS = 30
DEFAULT_WIDTH = 400
DEFAULT_HEIGHT = 300
DEFAULT_AUDIO_RATE = 22256
DEFAULT_AUDIO_CODEC = "pcm8"
DEFAULT_AUDIO_SAMPLES_PER_TICK = 370
TICKS_PER_SECOND = 60
AUDIO_CODEC_PCM8 = 0
AUDIO_CODEC_CVSD1 = 1


def run_ffmpeg_bytes(args: list[str]) -> bytes:
    proc = subprocess.run(args, check=True, capture_output=True)
    return proc.stdout


def packbits(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        run = 1
        while i + run < n and run < 128 and data[i + run] == data[i]:
            run += 1
        if run >= 3:
            out.append((257 - run) & 0xFF)
            out.append(data[i])
            i += run
            continue

        lit_start = i
        i += run
        while i < n:
            run = 1
            while i + run < n and run < 128 and data[i + run] == data[i]:
                run += 1
            if run >= 3:
                break
            # Bound literal length to 128 — otherwise the length byte wraps
            # (lit_len-1 >= 128 is a reserved/repeat code, corrupts the stream).
            room = 128 - (i - lit_start)
            if room <= 0:
                break
            i += min(run, room)
            if i - lit_start >= 128:
                break
        lit_len = i - lit_start
        out.append((lit_len - 1) & 0xFF)
        out.extend(data[lit_start:i])
    return bytes(out)


def mono_pack(frame_gray: bytes, width: int, height: int) -> bytes:
    rowbytes = width // 8
    out = bytearray(rowbytes * height)
    for y in range(height):
        row = frame_gray[y * width:(y + 1) * width]
        for xb in range(rowbytes):
            acc = 0
            base = xb * 8
            for bit in range(8):
                # Set a 1 bit for dark pixels so the player writes black bytes.
                if row[base + bit] < 128:
                    acc |= 1 << (7 - bit)
            out[y * rowbytes + xb] = acc
    return bytes(out)


def build_video_chunks(
    input_video: Path,
    width: int,
    height: int,
    fps_expr: str,
    crop: str | None = None,
    raw: bool = False,
    max_frames: int = 0,
) -> tuple[list[bytes], int]:
    frame_size = width * height
    chunks: list[bytes] = []
    prev = bytes(width * height // 8)
    frame_count = 0
    proc = subprocess.Popen(
        [
            "ffmpeg",
            "-v",
            "error",
            "-i",
            str(input_video),
            "-vf",
            f"fps={fps_expr},{'crop=' + crop + ',' if crop else ''}scale={width}:{height}:flags=lanczos,format=gray",
            "-f",
            "rawvideo",
            "-pix_fmt",
            "gray",
            "-",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    assert proc.stdout is not None
    assert proc.stderr is not None

    while True:
        frame_gray = proc.stdout.read(frame_size)
        if not frame_gray:
            break
        if len(frame_gray) != frame_size:
            proc.kill()
            raise SystemExit(f"short raw frame: expected {frame_size} bytes, got {len(frame_gray)}")
        frame = mono_pack(frame_gray, width, height)
        if raw:
            chunks.append(frame)                # version 3: every frame whole
        else:
            delta = bytes(a ^ b for a, b in zip(frame, prev))
            chunks.append(packbits(delta))
        prev = frame
        frame_count += 1
        if frame_count % 300 == 0:
            print(f"video frames encoded: {frame_count}", file=sys.stderr, flush=True)
        if max_frames and frame_count >= max_frames:
            proc.kill()
            proc.wait()
            return chunks, frame_count

    stderr = proc.stderr.read()
    rc = proc.wait()
    if rc:
        raise SystemExit(stderr.decode("utf-8", "replace") or f"ffmpeg failed with exit status {rc}")
    if not frame_count:
        raise SystemExit("no video frames extracted")
    return chunks, frame_count


def extract_audio_u8(input_video: Path, audio_rate: int) -> bytes:
    return run_ffmpeg_bytes(
        [
            "ffmpeg",
            "-v",
            "error",
            "-i",
            str(input_video),
            "-vn",
            "-ac",
            "1",
            "-ar",
            str(audio_rate),
            "-f",
            "u8",
            "-",
        ]
    )


class CvsdState:
    def __init__(self) -> None:
        self.pred = 128
        self.step = 4
        self.hist = 0

    def decode_bit(self, bit: int) -> int:
        if bit:
            self.pred = min(255, self.pred + self.step)
        else:
            self.pred = max(0, self.pred - self.step)
        self.hist = ((self.hist << 1) | bit) & 0x7
        if self.hist in (0, 7):
            self.step = min(48, self.step + 2)
        else:
            self.step = max(1, self.step - 1)
        return self.pred

    def choose_bit(self, target: int) -> int:
        up_err = abs(target - min(255, self.pred + self.step))
        down_err = abs(target - max(0, self.pred - self.step))
        bit = 1 if up_err < down_err else 0
        self.decode_bit(bit)
        return bit


def encode_audio_chunks(audio_u8: bytes, audio_rate: int, total_ticks: int) -> tuple[list[bytes], int, int]:
    if audio_rate % TICKS_PER_SECOND:
        raise SystemExit(f"audio rate {audio_rate} must divide evenly by {TICKS_PER_SECOND}")
    bits_per_tick = audio_rate // TICKS_PER_SECOND
    bytes_per_tick = math.ceil(bits_per_tick / 8)
    need_samples = total_ticks * bits_per_tick
    if len(audio_u8) < need_samples:
        audio_u8 = audio_u8 + bytes([128]) * (need_samples - len(audio_u8))
    elif len(audio_u8) > need_samples:
        audio_u8 = audio_u8[:need_samples]

    state = CvsdState()
    chunks: list[bytes] = []
    idx = 0
    for _tick in range(total_ticks):
        chunk = bytearray(bytes_per_tick)
        bit_index = 0
        for _ in range(bits_per_tick):
            bit = state.choose_bit(audio_u8[idx])
            idx += 1
            byte_index = bit_index >> 3
            shift = 7 - (bit_index & 7)
            chunk[byte_index] |= bit << shift
            bit_index += 1
        chunks.append(bytes(chunk))
    return chunks, bytes_per_tick, bits_per_tick


def encode_audio_chunks_pcm8(
    audio_u8: bytes,
    total_ticks: int,
    samples_per_tick: int,
) -> tuple[list[bytes], int]:
    if samples_per_tick <= 0:
        raise SystemExit("audio samples per tick must be positive")
    need_samples = total_ticks * samples_per_tick
    if len(audio_u8) < need_samples:
        audio_u8 = audio_u8 + bytes([128]) * (need_samples - len(audio_u8))
    elif len(audio_u8) > need_samples:
        audio_u8 = audio_u8[:need_samples]

    chunks = [
        audio_u8[i:i + samples_per_tick]
        for i in range(0, need_samples, samples_per_tick)
    ]
    return chunks, samples_per_tick


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input-video", type=Path, required=True)
    parser.add_argument("--output-media", type=Path, required=True)
    parser.add_argument("--video-width", type=int, default=DEFAULT_WIDTH)
    parser.add_argument("--video-height", type=int, default=DEFAULT_HEIGHT)
    parser.add_argument("--fps", type=int, default=DEFAULT_FPS)
    parser.add_argument("--raw", action="store_true",
                        help="no compression: one fixed-size record a frame (BAPL version 3), for a film on the SD card")
    parser.add_argument("--max-frames", type=int, default=0, help="stop after this many frames (test clips)")
    parser.add_argument("--crop", default=None, metavar="W:H:X:Y",
                        help="ffmpeg crop of the source before scaling, e.g. iw-4:ih-4:2:2 for a source with a 2-pixel "
                             "black edge (badapple.mp4 has one top and bottom: it shows as a line from 512x384 up)")
    parser.add_argument("--source-fps", default=None,
                        help="Optional ffmpeg fps expression for source sampling; defaults to --fps")
    parser.add_argument("--audio-rate", type=int, default=DEFAULT_AUDIO_RATE,
                        help="Source audio resample rate before tick chunking")
    parser.add_argument("--audio-samples-per-tick", type=int, default=DEFAULT_AUDIO_SAMPLES_PER_TICK,
                        help="PCM sample bytes stored for each 60 Hz playback tick")
    parser.add_argument("--audio-codec", choices=("pcm8", "cvsd1"), default=DEFAULT_AUDIO_CODEC)
    args = parser.parse_args()

    if args.video_width <= 0 or args.video_width % 8:
        raise SystemExit("--video-width must be a positive multiple of 8")
    if args.video_height <= 0:
        raise SystemExit("--video-height must be positive")
    if args.fps <= 0 or TICKS_PER_SECOND % args.fps:
        raise SystemExit("--fps must be a positive divisor of 60")

    source_fps = args.source_fps or str(args.fps)

    video_chunks, frame_count = build_video_chunks(
        args.input_video,
        args.video_width,
        args.video_height,
        source_fps,
        args.crop,
        args.raw,
        args.max_frames,
    )
    frame_ticks = TICKS_PER_SECOND // args.fps
    total_ticks = frame_count * frame_ticks

    audio_u8 = extract_audio_u8(args.input_video, args.audio_rate)
    if args.audio_codec == "pcm8":
        audio_chunks, audio_bytes_per_tick = encode_audio_chunks_pcm8(
            audio_u8,
            total_ticks,
            args.audio_samples_per_tick,
        )
        audio_codec = AUDIO_CODEC_PCM8
    else:
        audio_chunks, audio_bytes_per_tick, _audio_bits_per_tick = encode_audio_chunks(
            audio_u8,
            args.audio_rate,
            total_ticks,
        )
        audio_codec = AUDIO_CODEC_CVSD1

    header = struct.pack(
        ">4s10H",
        MAGIC,
        VERSION,
        args.video_width,
        args.video_height,
        args.video_width // 8,
        frame_ticks,
        total_ticks,
        audio_bytes_per_tick,
        audio_codec,
        frame_count,
        0,
    )

    if args.raw:
        # Version 3 (2026-12-21): no
        # compression. The header sits alone in the first 512 bytes; then one record a frame, all the same size and
        # a whole number of 512-byte disk blocks: the picture, then the frame's ticks of sound, then padding. The
        # player reads a record straight from the disk driver into its work area, so showing a frame costs the same
        # whatever is in it.
        header = header[:4] + struct.pack(">H", 3) + header[6:]
        rec = (len(video_chunks[0]) + frame_ticks * audio_bytes_per_tick + 511) // 512 * 512
        with open(args.output_media, "wb") as f:
            f.write(header.ljust(512, b"\0"))
            for i, frame in enumerate(video_chunks):
                r = frame + b"".join(audio_chunks[i * frame_ticks:(i + 1) * frame_ticks])
                f.write(r.ljust(rec, b"\0"))
        print(f"raw: frames={frame_count} frame_ticks={frame_ticks} total_ticks={total_ticks} record={rec} bytes "
              f"({rec * args.fps // 1024} KB/s) total={512 + rec * frame_count} bytes -> {args.output_media}")
        return

    out = bytearray(header)
    frame_idx = 0
    for tick in range(total_ticks):
        out.extend(audio_chunks[tick])
        if tick % frame_ticks == 0:
            chunk = video_chunks[frame_idx]
            if len(chunk) > 0xFFFF:
                raise SystemExit(f"video chunk {frame_idx} is too large: {len(chunk)} bytes")
            out.extend(struct.pack(">H", len(chunk)))
            out.extend(chunk)
            frame_idx += 1

    args.output_media.write_bytes(out)

    video_payload = sum(len(c) for c in video_chunks) + (2 * len(video_chunks))
    audio_payload = len(audio_chunks) * audio_bytes_per_tick
    print(f"frames={frame_count} frame_ticks={frame_ticks} total_ticks={total_ticks}")
    print(f"source_fps={source_fps}")
    print(f"video={args.video_width}x{args.video_height}@{args.fps} payload={video_payload} bytes")
    print(
        f"audio={args.audio_rate}Hz samples_per_tick={audio_bytes_per_tick} "
        f"codec={args.audio_codec} payload={audio_payload} bytes"
    )
    print(f"total={len(out)} bytes -> {args.output_media}")


if __name__ == "__main__":
    main()
