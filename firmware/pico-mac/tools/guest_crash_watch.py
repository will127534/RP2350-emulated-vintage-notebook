#!/usr/bin/env python3
"""Watch a live pico-mac board for the first fatal guest exception.

The firmware latches the first non-expected, non-A-line guest exception
into globals that survive long enough for a host-side debugger dump.
This tool polls those globals over OpenOCD, optionally captures the
target UART, and writes a structured report when the latch trips.
"""

from __future__ import annotations

import argparse
import datetime as dt
import glob
import json
import re
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path
from typing import Any


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_ELF = REPO_ROOT / "build" / "firmware.elf"
DEFAULT_OPENOCD_CMD = [
    "openocd",
    "-f", str(REPO_ROOT / "tools" / "openocd-cmsis-dap.cfg"),
    "-c", "init",
]
DEFAULT_RAM_SIZE = 4 * 1024 * 1024
TRACE_DEPTH = 32
DAR_COUNT = 16
OPENOCD_HOST = "127.0.0.1"
OPENOCD_PORT = 4444

UART_FATAL_PATTERNS = (
    b"HB fatal latched=1",
    b"GUEST FATAL latch",
    b"GUEST EXC vector=11",
    b"GUEST EXC vector=4",
)

NEEDED_SYMBOLS = {
    "_ram_base",
    "_rom_base",
    "m68ki_cpu",
    "guest_last_exception_vector",
    "guest_last_exception_pc",
    "guest_last_exception_opcode",
    "guest_last_exception_sr",
    "guest_last_exception_sp",
    "guest_exception_count",
    "guest_fatal_latched",
    "guest_fatal_vector",
    "guest_fatal_pc",
    "guest_fatal_opcode",
    "guest_fatal_sr",
    "guest_fatal_sp",
    "guest_fatal_trace_index",
    "guest_fatal_dar",
    "guest_fatal_trace_pc",
    "guest_fatal_trace_opcode",
}


def default_uart() -> str | None:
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
    tty_usb = sorted(glob.glob("/dev/ttyUSB*"))
    if tty_usb:
        return tty_usb[0]
    return None


def load_symbols(elf: Path) -> dict[str, int]:
    out = subprocess.check_output(["nm", "-n", str(elf)], text=True)
    symbols: dict[str, int] = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            try:
                addr = int(parts[0], 16)
            except ValueError:
                continue
            symbols[parts[2]] = addr
    missing = sorted(NEEDED_SYMBOLS - symbols.keys())
    if missing:
        raise SystemExit(f"ELF missing required symbols: {', '.join(missing)}")
    return symbols


def port_open(host: str, port: int) -> bool:
    try:
        with socket.create_connection((host, port), timeout=0.5):
            return True
    except OSError:
        return False


class OpenOCDTelnet:
    def __init__(self, host: str, port: int) -> None:
        self.sock = socket.create_connection((host, port), timeout=2.0)
        self.sock.settimeout(1.0)
        self._read_until_prompt()

    def close(self) -> None:
        self.sock.close()

    @staticmethod
    def _strip_telnet(data: bytes) -> bytes:
        out = bytearray()
        i = 0
        while i < len(data):
            b = data[i]
            if b == 0xFF:
                if i + 1 < len(data) and data[i + 1] == 0xFF:
                    out.append(0xFF)
                    i += 2
                elif i + 2 < len(data):
                    i += 3
                else:
                    break
                continue
            if b != 0:
                out.append(b)
            i += 1
        return bytes(out)

    def _read_until_prompt(self) -> str:
        data = bytearray()
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            try:
                chunk = self.sock.recv(4096)
            except socket.timeout:
                chunk = b""
            if chunk:
                data.extend(chunk)
                cleaned = self._strip_telnet(bytes(data))
                if cleaned.endswith(b"\r\n> ") or cleaned.endswith(b"\n> ") or cleaned.endswith(b"> "):
                    return cleaned.decode("utf-8", errors="replace")
            else:
                time.sleep(0.05)
        cleaned = self._strip_telnet(bytes(data))
        return cleaned.decode("utf-8", errors="replace")

    def cmd(self, text: str) -> str:
        self.sock.sendall(text.encode("ascii") + b"\n")
        return self._read_until_prompt()


WORD_RE = re.compile(r"0x[0-9a-f]+:\s+([0-9a-f ]+)", re.IGNORECASE)
BYTE_RE = re.compile(r"0x[0-9a-f]+:\s+([0-9a-f ]+)", re.IGNORECASE)


def parse_words(text: str) -> list[int]:
    words: list[int] = []
    for line in text.splitlines():
        match = WORD_RE.search(line)
        if not match:
            continue
        for word in match.group(1).split():
            if len(word) == 8:
                words.append(int(word, 16))
    return words


def parse_bytes(text: str) -> bytes:
    data = bytearray()
    for line in text.splitlines():
        match = BYTE_RE.search(line)
        if not match:
            continue
        for byte in match.group(1).split():
            if len(byte) == 2:
                data.append(int(byte, 16))
    return bytes(data)


def u16le(data: bytes, offset: int) -> int:
    return data[offset] | (data[offset + 1] << 8)


def u32le(data: bytes, offset: int) -> int:
    return (
        data[offset]
        | (data[offset + 1] << 8)
        | (data[offset + 2] << 16)
        | (data[offset + 3] << 24)
    )


def u16be(data: bytes, offset: int) -> int:
    return (data[offset] << 8) | data[offset + 1]


def u32be(data: bytes, offset: int) -> int:
    return (
        (data[offset] << 24)
        | (data[offset + 1] << 16)
        | (data[offset + 2] << 8)
        | data[offset + 3]
    )


class UARTCapture(threading.Thread):
    def __init__(self, path: str, log_path: Path) -> None:
        super().__init__(daemon=True)
        self.path = path
        self.log_path = log_path
        self.stop_event = threading.Event()
        self.trigger_event = threading.Event()
        self.trigger_line = ""
        self.error: str | None = None

    def stop(self) -> None:
        self.stop_event.set()

    def run(self) -> None:
        try:
            import serial  # type: ignore
        except ImportError:
            self.error = "pyserial not installed"
            return

        try:
            with serial.Serial(self.path, 115200, timeout=0.25) as port, \
                    self.log_path.open("ab") as out:
                line = bytearray()
                while not self.stop_event.is_set():
                    chunk = port.read(4096)
                    if not chunk:
                        continue
                    out.write(chunk)
                    out.flush()
                    for b in chunk:
                        line.append(b)
                        if b != 0x0A:
                            continue
                        raw = bytes(line)
                        if any(pat in raw for pat in UART_FATAL_PATTERNS):
                            self.trigger_line = raw.decode("utf-8", errors="replace").rstrip()
                            self.trigger_event.set()
                        line.clear()
        except Exception as exc:  # pragma: no cover - hardware dependent
            self.error = str(exc)


class OpenOCDServer:
    def __init__(self, log_path: Path, cmd: list[str]) -> None:
        self.log_path = log_path
        self.cmd = cmd
        self.proc: subprocess.Popen[bytes] | None = None
        self.spawned = False

    def ensure(self) -> None:
        if port_open(OPENOCD_HOST, OPENOCD_PORT):
            return
        with self.log_path.open("wb") as log:
            self.proc = subprocess.Popen(
                self.cmd,
                cwd=REPO_ROOT,
                stdout=log,
                stderr=subprocess.STDOUT,
            )
        self.spawned = True
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            if port_open(OPENOCD_HOST, OPENOCD_PORT):
                return
            if self.proc is not None and self.proc.poll() is not None:
                break
            time.sleep(0.1)
        raise SystemExit(
            f"failed to start OpenOCD; see {self.log_path}"
        )

    def shutdown(self) -> None:
        if not self.spawned:
            return
        try:
            client = OpenOCDTelnet(OPENOCD_HOST, OPENOCD_PORT)
            client.cmd("shutdown")
            client.close()
        except OSError:
            pass
        if self.proc is not None:
            try:
                self.proc.wait(timeout=2.0)
            except subprocess.TimeoutExpired:
                self.proc.kill()


def read_words(client: OpenOCDTelnet, addr: int, count: int,
               target: str = "rp2350.cm0") -> list[int]:
    return parse_words(client.cmd(f"{target} mdw 0x{addr:08x} {count}"))


def read_bytes(client: OpenOCDTelnet, addr: int, count: int,
               target: str = "rp2350.cm0") -> bytes:
    return parse_bytes(client.cmd(f"{target} mdb 0x{addr:08x} {count}"))


def read_u32_symbol(client: OpenOCDTelnet, symbols: dict[str, int], name: str) -> int:
    words = read_words(client, symbols[name], 1)
    if len(words) != 1:
        raise RuntimeError(f"failed to read symbol {name}")
    return words[0]


def guest_ram_addr(ram_base: int, guest_addr: int) -> int:
    return ram_base + (guest_addr & 0x00FFFFFF)


def read_pascal_string(client: OpenOCDTelnet, addr: int, limit: int) -> str:
    raw = read_bytes(client, addr, limit + 1)
    if not raw:
        return ""
    length = min(raw[0], limit, len(raw) - 1)
    chars = []
    for b in raw[1:1 + length]:
        chars.append(chr(b) if 0x20 <= b < 0x7F else "?")
    return "".join(chars)


def decode_trace(pcs: list[int], opcodes: list[int], index: int) -> list[dict[str, int]]:
    items: list[dict[str, int]] = []
    for i in range(len(pcs)):
        idx = (index + i) % len(pcs)
        pc = pcs[idx]
        opcode = opcodes[idx]
        if pc == 0 and opcode == 0:
            continue
        items.append({
            "slot": idx,
            "pc": pc,
            "opcode": opcode,
        })
    return items


def snapshot_target(client: OpenOCDTelnet, symbols: dict[str, int],
                    ram_size: int) -> dict[str, Any]:
    ram_base = read_u32_symbol(client, symbols, "_ram_base")
    rom_base = read_u32_symbol(client, symbols, "_rom_base")

    fatal_trace_pc = read_words(client, symbols["guest_fatal_trace_pc"], TRACE_DEPTH)
    fatal_trace_opcode_bytes = read_bytes(
        client, symbols["guest_fatal_trace_opcode"], TRACE_DEPTH * 2
    )
    fatal_trace_opcode = [
        u16le(fatal_trace_opcode_bytes, i * 2)
        for i in range(TRACE_DEPTH)
    ]

    fatal_dar = read_words(client, symbols["guest_fatal_dar"], DAR_COUNT)
    m68ki_words = read_words(client, symbols["m68ki_cpu"], 3 + DAR_COUNT)
    lowmem_bomb = u16be(read_bytes(client, guest_ram_addr(ram_base, 0x00000AF0), 2), 0)
    curap = read_pascal_string(client, guest_ram_addr(ram_base, 0x00000910), 31)
    crash_area = read_bytes(client, guest_ram_addr(ram_base, 0x003FFC80), 80)

    fatal = {
        "latched": read_u32_symbol(client, symbols, "guest_fatal_latched"),
        "vector": read_u32_symbol(client, symbols, "guest_fatal_vector"),
        "pc": read_u32_symbol(client, symbols, "guest_fatal_pc"),
        "opcode": read_u32_symbol(client, symbols, "guest_fatal_opcode"),
        "sr": read_u32_symbol(client, symbols, "guest_fatal_sr"),
        "sp": read_u32_symbol(client, symbols, "guest_fatal_sp"),
        "trace_index": read_u32_symbol(client, symbols, "guest_fatal_trace_index"),
        "dar": fatal_dar,
        "trace": decode_trace(fatal_trace_pc, fatal_trace_opcode,
                               read_u32_symbol(client, symbols, "guest_fatal_trace_index") % TRACE_DEPTH),
    }

    last_exception = {
        "count": read_u32_symbol(client, symbols, "guest_exception_count"),
        "vector": read_u32_symbol(client, symbols, "guest_last_exception_vector"),
        "pc": read_u32_symbol(client, symbols, "guest_last_exception_pc"),
        "opcode": read_u32_symbol(client, symbols, "guest_last_exception_opcode"),
        "sr": read_u32_symbol(client, symbols, "guest_last_exception_sr"),
        "sp": read_u32_symbol(client, symbols, "guest_last_exception_sp"),
    }

    live = {
        "ir": m68ki_words[0],
        "ppc": m68ki_words[1],
        "pc": m68ki_words[2],
        "dar": m68ki_words[3:3 + DAR_COUNT],
    }

    interesting_guest_pc = fatal["pc"] if fatal["latched"] else live["ppc"]
    pc_bytes = b""
    if 0 <= interesting_guest_pc < ram_size:
        pc_bytes = read_bytes(client, guest_ram_addr(ram_base, interesting_guest_pc), 16)
    elif 0x00400000 <= interesting_guest_pc < 0x00500000:
        pc_bytes = read_bytes(client, rom_base + (interesting_guest_pc - 0x00400000), 16)

    stack_bytes = b""
    stack_guest = fatal["sp"] if fatal["latched"] else live["dar"][15]
    if 0 <= stack_guest < ram_size:
        stack_bytes = read_bytes(client, guest_ram_addr(ram_base, stack_guest), 32)

    crash_saved = {
        "d0": u32be(crash_area, 0),
        "d1": u32be(crash_area, 4),
        "d2": u32be(crash_area, 8),
        "d3": u32be(crash_area, 12),
        "d4": u32be(crash_area, 16),
        "d5": u32be(crash_area, 20),
        "d6": u32be(crash_area, 24),
        "d7": u32be(crash_area, 28),
        "a0": u32be(crash_area, 32),
        "a1": u32be(crash_area, 36),
        "a2": u32be(crash_area, 40),
        "a3": u32be(crash_area, 44),
        "a4": u32be(crash_area, 48),
        "a5": u32be(crash_area, 52),
        "a6": u32be(crash_area, 56),
        "a7": u32be(crash_area, 60),
        "saved_pc": u32be(crash_area, 64),
        "saved_sr": u16be(crash_area, 68),
    }

    return {
        "timestamp_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
        "ram_base": ram_base,
        "rom_base": rom_base,
        "ram_size": ram_size,
        "curap": curap,
        "lowmem_bomb_code": lowmem_bomb,
        "fatal": fatal,
        "last_exception": last_exception,
        "live": live,
        "crash_saved": crash_saved,
        "pc_bytes": pc_bytes.hex(),
        "stack_bytes": stack_bytes.hex(),
    }


def infer_root_cause(snapshot: dict[str, Any]) -> str:
    fatal = snapshot["fatal"]
    pc_bytes = bytes.fromhex(snapshot["pc_bytes"]) if snapshot["pc_bytes"] else b""
    if not fatal["latched"]:
        return "No fatal guest exception is currently latched; this is a live-state snapshot."
    if fatal["latched"]:
        if (fatal["vector"] == 11 and (fatal["opcode"] & 0xFFFF) == 0xFFFF
                and pc_bytes and all(b == 0xFF for b in pc_bytes)):
            return (
                "Fatal F-line came from executing 0xFFFF in guest RAM, which "
                "means control flow jumped into blank/corrupted memory. The "
                "upstream bug is a smashed callback, return address, or jump target."
            )
        if (fatal["vector"] == 4 and
                (fatal["pc"] & 0x00FFFFFF) == 0x00400594 and
                (fatal["opcode"] & 0xFFFF) == 0x4E7B):
            return "Observed vector-4 event is the expected ROM CPU probe, not the crash."
    return (
        "Fatal latch captured, but the target needs manual trace/register review "
        "to identify the producer of the bad PC."
    )


def write_summary(out_dir: Path, snapshot: dict[str, Any], trigger: str) -> None:
    fatal = snapshot["fatal"]
    live = snapshot["live"]
    trace = fatal["trace"]
    summary_lines = [
        f"trigger: {trigger}",
        f"curap: {snapshot['curap'] or '<unknown>'}",
        f"lowmem_bomb_code: 0x{snapshot['lowmem_bomb_code']:04x}",
        (
            f"fatal: latched={fatal['latched']} vec={fatal['vector']} "
            f"pc=0x{fatal['pc']:08x} op=0x{fatal['opcode'] & 0xffff:04x} "
            f"sr=0x{fatal['sr'] & 0xffff:04x} sp=0x{fatal['sp']:08x}"
        ),
        (
            f"live: ir=0x{live['ir'] & 0xffff:04x} ppc=0x{live['ppc']:08x} "
            f"pc=0x{live['pc']:08x} a7=0x{live['dar'][15]:08x}"
        ),
        f"inference: {infer_root_cause(snapshot)}",
        "trace:",
    ]
    for item in trace:
        summary_lines.append(
            f"  [{item['slot']:02d}] pc=0x{item['pc']:08x} op=0x{item['opcode']:04x}"
        )
    if snapshot["pc_bytes"]:
        summary_lines.append(f"pc_bytes: {snapshot['pc_bytes']}")
    if snapshot["stack_bytes"]:
        summary_lines.append(f"stack_bytes: {snapshot['stack_bytes']}")
    text = "\n".join(summary_lines) + "\n"
    (out_dir / "summary.txt").write_text(text)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--elf", type=Path, default=DEFAULT_ELF)
    parser.add_argument("--uart", default=default_uart())
    parser.add_argument("--no-uart", action="store_true")
    parser.add_argument("--openocd-script", action="append", default=[],
                        help="Additional/alternate -f script(s) for the OpenOCD server. "
                             "If set, replaces the default USB Debug Probe command.")
    parser.add_argument("--openocd-command", action="append", default=[],
                        help="Extra OpenOCD -c command(s) appended after scripts.")
    parser.add_argument("--poll-ms", type=int, default=250)
    parser.add_argument("--timeout-sec", type=float, default=0.0,
                        help="0 means wait forever")
    parser.add_argument("--ram-size", type=int, default=DEFAULT_RAM_SIZE)
    parser.add_argument("--out-dir", type=Path,
                        default=Path("/tmp") / f"guest-crash-{int(time.time())}")
    parser.add_argument("--trigger-now", action="store_true",
                        help="Dump state immediately instead of waiting for a latch")
    parser.add_argument("--resume-on-exit", action="store_true",
                        help="Resume the target after dumping instead of leaving it halted")
    return parser.parse_args()


def build_openocd_cmd(args: argparse.Namespace) -> list[str]:
    if not args.openocd_script:
        return DEFAULT_OPENOCD_CMD.copy()

    cmd = ["openocd"]
    for script in args.openocd_script:
        cmd.extend(["-f", script])
    if args.openocd_command:
        for command in args.openocd_command:
            cmd.extend(["-c", command])
    else:
        cmd.extend(["-c", "init"])
    return cmd


def main() -> int:
    args = parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)

    symbols = load_symbols(args.elf)

    uart_thread: UARTCapture | None = None
    if not args.no_uart and args.uart:
        uart_log = args.out_dir / "uart.log"
        uart_thread = UARTCapture(args.uart, uart_log)
        uart_thread.start()
        print(f"[uart] capturing {args.uart} -> {uart_log}")
    elif not args.no_uart:
        print("[uart] no serial node found; debugger-only mode")

    openocd = OpenOCDServer(args.out_dir / "openocd.log", build_openocd_cmd(args))
    openocd.ensure()
    client = OpenOCDTelnet(OPENOCD_HOST, OPENOCD_PORT)

    trigger = "manual"
    deadline = (time.monotonic() + args.timeout_sec) if args.timeout_sec > 0 else None
    try:
        if not args.trigger_now:
            print("[watch] polling guest_fatal_latched...")
            while True:
                if uart_thread and uart_thread.trigger_event.is_set():
                    trigger = f"uart:{uart_thread.trigger_line}"
                    break
                try:
                    latched = read_u32_symbol(client, symbols, "guest_fatal_latched")
                except (OSError, RuntimeError):
                    time.sleep(max(args.poll_ms, 10) / 1000.0)
                    continue
                if latched:
                    trigger = "debugger:guest_fatal_latched"
                    break
                if deadline is not None and time.monotonic() >= deadline:
                    print("[watch] timeout with no fatal latch")
                    return 124
                time.sleep(max(args.poll_ms, 10) / 1000.0)

        client.cmd("halt")
        snapshot = snapshot_target(client, symbols, args.ram_size)
        snapshot["trigger"] = trigger
        if uart_thread and uart_thread.error:
            snapshot["uart_error"] = uart_thread.error

        with (args.out_dir / "snapshot.json").open("w") as fh:
            json.dump(snapshot, fh, indent=2, sort_keys=True)
        write_summary(args.out_dir, snapshot, trigger)

        fatal = snapshot["fatal"]
        print(f"[dump] wrote {args.out_dir / 'snapshot.json'}")
        print(
            "[dump] "
            f"latched={fatal['latched']} vec={fatal['vector']} "
            f"pc=0x{fatal['pc']:08x} op=0x{fatal['opcode'] & 0xffff:04x}"
        )
        print(f"[dump] {infer_root_cause(snapshot)}")
    finally:
        if args.resume_on_exit:
            try:
                client.cmd("reset run")
            except OSError:
                pass
        try:
            client.close()
        except OSError:
            pass
        if uart_thread:
            uart_thread.stop()
            uart_thread.join(timeout=1.0)
        openocd.shutdown()

    return 0


if __name__ == "__main__":
    sys.exit(main())
