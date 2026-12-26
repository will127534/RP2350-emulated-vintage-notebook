#!/usr/bin/env python3
"""Replay unix_main input scripts into the live board over debug UART."""

import argparse
import dataclasses
import sys
import time
from pathlib import Path


@dataclasses.dataclass
class Action:
    at_ms: int
    command: str


def load_actions(path: Path, offset_ms: int) -> list[Action]:
    actions: list[Action] = []
    for lineno, raw in enumerate(path.read_text().splitlines(), start=1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) < 2:
            raise SystemExit(f"{path}:{lineno}: missing action")
        try:
            at_ms = int(parts[0], 10)
        except ValueError as exc:
            raise SystemExit(f"{path}:{lineno}: bad time '{parts[0]}'") from exc

        action = parts[1]
        if action == "move" and len(parts) == 4:
            command = f"move {parts[2]} {parts[3]}"
        elif action == "button" and len(parts) == 3:
            command = f"button {parts[2]}"
        elif action == "key" and len(parts) == 4:
            command = f"key {parts[2]} {parts[3]}"
        else:
            raise SystemExit(f"{path}:{lineno}: unsupported action '{line}'")
        actions.append(Action(at_ms=max(0, at_ms + offset_ms), command=command))
    return actions


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--uart", required=True, help="UART path, e.g. /dev/ttyACM0")
    parser.add_argument("--script", type=Path, required=True)
    parser.add_argument("--offset-ms", type=int, default=0,
                        help="Shift all action timestamps by N ms")
    parser.add_argument("--start-after", default=None,
                        help="Wait for this UART substring before starting the script timer")
    parser.add_argument("--start-timeout-ms", type=int, default=60000,
                        help="Maximum wait for --start-after")
    parser.add_argument("--tail-ms", type=int, default=5000,
                        help="Extra capture time after the last action")
    parser.add_argument("--log-out", type=Path, default=None,
                        help="Optional full UART transcript path")
    args = parser.parse_args()

    actions = load_actions(args.script, args.offset_ms)
    if not actions:
        raise SystemExit(f"{args.script}: no actions")

    try:
        import serial  # type: ignore
    except ImportError as exc:
        raise SystemExit("pyserial is required for replay_board_input.py") from exc

    deadline_ms = actions[-1].at_ms + args.tail_ms
    transcript = bytearray()
    next_idx = 0
    start = None
    start_deadline = time.monotonic() + (args.start_timeout_ms / 1000.0)
    marker = args.start_after.encode("utf-8") if args.start_after else None

    with serial.Serial(args.uart, 115200, timeout=0.01) as port:
        while True:
            waiting = getattr(port, "in_waiting", 0)
            if waiting:
                transcript.extend(port.read(waiting))
            else:
                chunk = port.read(1)
                if chunk:
                    transcript.extend(chunk)

            if start is None:
                if marker:
                    if marker in transcript:
                        start = time.monotonic()
                    elif time.monotonic() >= start_deadline:
                        raise SystemExit(f"start marker not seen before timeout: {args.start_after!r}")
                else:
                    start = time.monotonic()
                continue

            now_ms = int((time.monotonic() - start) * 1000)
            while next_idx < len(actions) and now_ms >= actions[next_idx].at_ms:
                payload = (actions[next_idx].command + "\n").encode("ascii")
                port.write(payload)
                port.flush()
                next_idx += 1

            if now_ms >= deadline_ms and next_idx >= len(actions):
                break

    if args.log_out:
        args.log_out.write_bytes(bytes(transcript))

    sys.stdout.write(transcript.decode("utf-8", errors="replace"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
