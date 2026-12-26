#!/usr/bin/env python3
"""Assemble and wrap the Bad Apple player as a classic Mac APPL."""

from __future__ import annotations

import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

import machfs
import macresources


SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent.parent
ASM_PATH = SCRIPT_DIR / "mac_app" / "bad_apple_player.S"
DONOR_SHELL_RSRC = ROOT / "assets" / "bad_apple_shell_donor.rsrc"
DONOR_SHELL_IMAGE = ROOT / "tmp_bad_apple" / "final_embedded_bad_apple_finder_test.img"
DONOR_SHELL_PATH = ("Bad Apple",)
APP_CREATOR = b"BAPL"
# The donor's one jump-table entry (CODE 0) starts the program at 0x1738 counted from the end of CODE 1's 4-byte header.
# Until 2026-12-21 the code went in at 0x1738 of the whole resource, so the Mac entered it 4 bytes late (see
# build_notebook_app.py): the first instruction never ran.
CODE1_HEADER = 4
CODE1_ENTRY_OFFSET = 0x1738


def make_size_resource() -> bytes:
    # MultiFinder-aware foreground app with a 2 MiB preferred partition.
    flags = 0x4400
    pref = 0x00200000
    min_ = 0x00100000
    return struct.pack(">HII", flags, pref, min_)


def rewrite_bundle_creator(data: bytes) -> bytes:
    if len(data) < 4:
        raise RuntimeError("BNDL resource is too short")
    return APP_CREATOR + data[4:]


def read_volume(path: Path) -> machfs.Volume:
    blob = path.read_bytes()
    volume = machfs.Volume()

    if len(blob) >= 84 + 1024 + 2 and blob[84 + 1024:84 + 1026] == b"BD":
        data_size = struct.unpack(">I", blob[64:68])[0]
        volume.read(blob[84:84 + data_size])
        return volume

    volume.read(blob)
    return volume


def resolve_item(root, path_parts: tuple[str, ...]):
    node = root
    for part in path_parts:
        if not isinstance(node, (machfs.Volume, machfs.Folder)):
            return None
        node = node.get(part)
        if node is None:
            return None
    return node


def donor_shell_resources() -> list[macresources.Resource]:
    if DONOR_SHELL_RSRC.exists():
        return list(macresources.parse_file(DONOR_SHELL_RSRC.read_bytes()))

    volume = read_volume(DONOR_SHELL_IMAGE)
    donor = resolve_item(volume, DONOR_SHELL_PATH)
    if not isinstance(donor, machfs.File):
        raise FileNotFoundError(f"donor app not found in {DONOR_SHELL_IMAGE}: {DONOR_SHELL_PATH!r}")
    return list(macresources.parse_file(bytes(donor.rsrc)))


def donor_code1_data() -> bytes:
    for resource in donor_shell_resources():
        if resource.type == b"CODE" and resource.id == 1:
            if len(resource.data) < CODE1_HEADER + CODE1_ENTRY_OFFSET:
                raise RuntimeError(
                    f"donor CODE 1 is shorter than expected entry offset 0x{CODE1_ENTRY_OFFSET:x}"
                )
            return bytes(resource.data)
    raise RuntimeError(f"donor shell in {DONOR_SHELL_IMAGE} did not contain CODE 1")


PREBUILT_BODY: bytes | None = None     # --bin: the assembled player, where there is no m68k assembler (it lives on the Pi)


def build_code1() -> bytes:
    if PREBUILT_BODY is not None:
        body = PREBUILT_BODY
        donor = bytearray(donor_code1_data())
        at = CODE1_HEADER + CODE1_ENTRY_OFFSET
        end = at + len(body)
        if end > len(donor):
            donor.extend(b"\x00" * (end - len(donor)))
        donor[at:end] = body
        return bytes(donor)
    with tempfile.TemporaryDirectory(prefix="bad_apple_app_") as td:
        td_path = Path(td)
        obj = td_path / "bad_apple_player.o"
        elf = td_path / "bad_apple_player.elf"
        blob = td_path / "bad_apple_player.bin"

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
    resources = []
    replaced = False
    for resource in donor_shell_resources():
        if resource.type == b"CODE" and resource.id == 1:
            resources.append(macresources.Resource(b"CODE", 1, data=replacement_code1))
            replaced = True
            continue
        if resource.type == b"BNDL":
            resources.append(macresources.Resource(b"BNDL", resource.id,
                                                   data=rewrite_bundle_creator(bytes(resource.data))))
            continue
        resources.append(resource)
    if not replaced:
        raise RuntimeError("donor shell did not contain CODE 1")
    app = machfs.File()
    app.type = b"APPL"
    app.creator = APP_CREATOR
    app.flags = 0x2100
    app.data = bytearray()
    app.rsrc = bytearray(macresources.make_file(resources))
    return app


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True,
                        help="Where to write the resource fork as a raw .rsrc file")
    parser.add_argument("--bin", type=Path,
                        help="Assembled player (as, ld -Ttext=0, objcopy -O binary --only-section=.text) instead of assembling here")
    args = parser.parse_args()

    if args.bin:
        global PREBUILT_BODY
        PREBUILT_BODY = args.bin.read_bytes()
    app = build_app()
    args.out.write_bytes(bytes(app.rsrc))
    print(f"Wrote {args.out} ({len(app.rsrc)} byte rsrc)")


if __name__ == "__main__":
    main()
