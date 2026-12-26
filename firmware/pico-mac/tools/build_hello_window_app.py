#!/usr/bin/env python3
"""Assemble and wrap Hello Window as a classic Mac APPL."""

from __future__ import annotations

import argparse
import subprocess
import tempfile
from pathlib import Path

import machfs
import macresources


SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent.parent
ASM_PATH = SCRIPT_DIR / "mac_app" / "hello_window_app.S"
DONOR_SHELL_RSRC = ROOT / "assets" / "bad_apple_shell_donor.rsrc"
APP_CREATOR = b"HELO"
# The donor's one jump-table entry (CODE 0) starts the program at 0x1738 counted from the end of CODE 1's 4-byte header.
# Until 2026-12-21 the code went in at 0x1738 of the whole resource, so the Mac entered it 4 bytes late (see
# build_notebook_app.py): the first instruction never ran.
CODE1_HEADER = 4
CODE1_ENTRY_OFFSET = 0x1738
HELLO_MBAR = b"\x00\x01\x01\x00"  # MBAR 128 -> one menu: MENU 256 (File)


def rewrite_bundle_creator(data: bytes) -> bytes:
    if len(data) < 4:
        raise RuntimeError("BNDL resource is too short")
    return APP_CREATOR + data[4:]


def donor_shell_resources() -> list[macresources.Resource]:
    return list(macresources.parse_file(DONOR_SHELL_RSRC.read_bytes()))


def donor_code1_data() -> bytes:
    for resource in donor_shell_resources():
        if resource.type == b"CODE" and resource.id == 1:
            if len(resource.data) < CODE1_HEADER + CODE1_ENTRY_OFFSET:
                raise RuntimeError(
                    f"donor CODE 1 is shorter than expected entry offset 0x{CODE1_ENTRY_OFFSET:x}"
                )
            return bytes(resource.data)
    raise RuntimeError(f"donor shell in {DONOR_SHELL_RSRC} did not contain CODE 1")


def build_code1() -> bytes:
    with tempfile.TemporaryDirectory(prefix="hello_window_app_") as td:
        td_path = Path(td)
        obj = td_path / "hello_window_app.o"
        elf = td_path / "hello_window_app.elf"
        blob = td_path / "hello_window_app.bin"

        subprocess.run(["m68k-linux-gnu-as", "-m68000", "-o", str(obj), str(ASM_PATH)], check=True)
        subprocess.run(["m68k-linux-gnu-ld", "-Ttext=0", "-o", str(elf), str(obj)], check=True)
        subprocess.run(
            ["m68k-linux-gnu-objcopy", "-O", "binary", "--only-section=.text", str(elf), str(blob)],
            check=True,
        )
        body = blob.read_bytes()

    donor = bytearray(donor_code1_data())
    at = CODE1_HEADER + CODE1_ENTRY_OFFSET
    end = at + len(body)
    if end > len(donor):
        donor.extend(b"\x00" * (end - len(donor)))
    donor[at:end] = body
    return bytes(donor)


def build_app() -> machfs.File:
    replacement_code1 = build_code1()
    resources: list[macresources.Resource] = []
    replaced = False
    has_mbar = False
    for resource in donor_shell_resources():
        if resource.type == b"CODE" and resource.id == 1:
            resources.append(macresources.Resource(b"CODE", 1, data=replacement_code1))
            replaced = True
            continue
        if resource.type == b"BNDL":
            resources.append(
                macresources.Resource(b"BNDL", resource.id, data=rewrite_bundle_creator(bytes(resource.data)))
            )
            continue
        if resource.type == b"MBAR" and resource.id == 128:
            resources.append(macresources.Resource(b"MBAR", 128, data=HELLO_MBAR))
            has_mbar = True
            continue
        resources.append(resource)

    if not replaced:
        raise RuntimeError("donor shell did not contain CODE 1")
    if not has_mbar:
        resources.append(macresources.Resource(b"MBAR", 128, data=HELLO_MBAR))

    app = machfs.File()
    app.type = b"APPL"
    app.creator = APP_CREATOR
    app.flags = 0x2100
    app.data = bytearray()
    app.rsrc = bytearray(macresources.make_file(resources))
    return app


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    app = build_app()
    args.out.write_bytes(bytes(app.rsrc))
    print(f"Wrote {args.out} ({len(app.rsrc)} byte rsrc)")


if __name__ == "__main__":
    main()
