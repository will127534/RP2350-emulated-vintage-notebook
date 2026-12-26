#!/usr/bin/env python3
"""Package the Bad Apple app + media into test and floppy images."""

from __future__ import annotations

import argparse
import struct
from pathlib import Path

import machfs

from build_bad_apple_app import build_app
from build_system7_image import read_volume


SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent.parent
APP_NAME = "Bad Apple"
MEDIA_NAME = "Bad Apple Data"
APP_FOLDER = "Programs"


def clone_item(item):
    if isinstance(item, machfs.File):
        out = machfs.File()
        out.type = item.type
        out.creator = item.creator
        out.flags = item.flags
        out.x = item.x
        out.y = item.y
        out.locked = item.locked
        out.crdate = item.crdate
        out.mddate = item.mddate
        out.bkdate = item.bkdate
        out.aliastarget = item.aliastarget
        out.data = bytearray(item.data)
        out.rsrc = bytearray(item.rsrc)
        return out

    if isinstance(item, machfs.Volume):
        out = machfs.Volume()
        out.name = item.name
    elif isinstance(item, machfs.Folder):
        out = machfs.Folder()
        out.flags = item.flags
        out.x = item.x
        out.y = item.y
    else:
        raise TypeError(f"Unsupported HFS object: {type(item)!r}")

    out.crdate = item.crdate
    out.mddate = item.mddate
    out.bkdate = item.bkdate
    for name, child in item.items():
        out[name] = clone_item(child)
    return out


def make_media_file(media_path: Path) -> machfs.File:
    media = machfs.File()
    media.type = b"BAPL"
    media.creator = b"BAPL"
    media.flags = 0x0000
    media.data = bytearray(media_path.read_bytes())
    media.rsrc = bytearray()
    return media


def total_size(node) -> int:
    if isinstance(node, machfs.File):
        return len(node.data) + len(node.rsrc)
    return sum(total_size(c) for c in node.values())


def ensure_folder(parent, name: str) -> machfs.Folder:
    folder = parent.get(name)
    if isinstance(folder, machfs.Folder):
        return folder

    folder = machfs.Folder()
    parent[name] = folder
    return folder


def install_payloads(vol: machfs.Volume, media_path: Path) -> None:
    programs = ensure_folder(vol, APP_FOLDER)
    programs[APP_NAME] = build_app()
    programs[MEDIA_NAME] = make_media_file(media_path)


def build_raw_media_image(media_path: Path, output_image: Path, image_size: int) -> None:
    vol = machfs.Volume()
    vol.name = "Bad Apple"
    install_payloads(vol, media_path)
    payload = vol.write(size=image_size, desktopdb=False)
    output_image.write_bytes(payload)
    print(f"Media payload={total_size(vol)} image={len(payload)} -> {output_image}")


def build_test_image(base_image: Path, media_path: Path, output_image: Path, image_size: int) -> None:
    vol = clone_item(read_volume(base_image))
    install_payloads(vol, media_path)
    payload = vol.write(
        size=image_size,
        bootable=True,
        desktopdb=True,
        startapp=(APP_FOLDER, APP_NAME),
    )
    output_image.write_bytes(payload)
    print(f"Test payload={total_size(vol)} image={len(payload)} -> {output_image}")


def build_finder_test_image(base_image: Path, media_path: Path, output_image: Path, image_size: int) -> None:
    vol = clone_item(read_volume(base_image))
    install_payloads(vol, media_path)

    sys_folder = vol["System Folder"]
    finder = clone_item(sys_folder["Finder"])
    app = vol[APP_FOLDER][APP_NAME]
    if not isinstance(app, machfs.File):
        raise TypeError(f"Expected {APP_FOLDER}/{APP_NAME} to be a file")

    # Keep Finder metadata so System 7 boots the usual path, but replace
    # its forks with the app so local umac validation lands in the player
    # deterministically instead of stopping at Finder.
    finder.data = bytearray(app.data)
    finder.rsrc = bytearray(app.rsrc)
    sys_folder["Finder"] = finder
    sys_folder[MEDIA_NAME] = make_media_file(media_path)

    payload = vol.write(
        size=image_size,
        bootable=True,
        desktopdb=True,
        startapp=("System Folder", "Finder"),
    )
    output_image.write_bytes(payload)
    print(f"Finder-test payload={total_size(vol)} image={len(payload)} -> {output_image}")


def build_finder_boot_image(base_image: Path, media_path: Path, output_image: Path, image_size: int) -> None:
    vol = clone_item(read_volume(base_image))
    sys_folder = vol["System Folder"]
    finder = clone_item(sys_folder["Finder"])
    app = build_app()

    # Dedicated hardware boot image: boot straight into the player without
    # duplicating the app/media on the desktop volume. This avoids the slow
    # Finder-on-USB path and keeps the image compact enough for umac0.img.
    finder.data = bytearray(app.data)
    finder.rsrc = bytearray(app.rsrc)
    sys_folder["Finder"] = finder
    sys_folder[MEDIA_NAME] = make_media_file(media_path)

    payload = vol.write(
        size=image_size,
        bootable=True,
        desktopdb=True,
        startapp=("System Folder", "Finder"),
    )
    output_image.write_bytes(payload)
    print(f"Finder-boot payload={total_size(vol)} image={len(payload)} -> {output_image}")


def build_startup_items_boot_image(base_image: Path, media_path: Path, output_image: Path,
                                   image_size: int) -> None:
    vol = clone_item(read_volume(base_image))
    sys_folder = vol["System Folder"]
    startup = machfs.Folder()
    startup["Bad Apple"] = build_app()
    startup[MEDIA_NAME] = make_media_file(media_path)
    sys_folder["Startup Items"] = startup

    payload = vol.write(
        size=image_size,
        bootable=True,
        desktopdb=True,
        startapp=("System Folder", "Finder"),
    )
    output_image.write_bytes(payload)
    print(f"Startup-items payload={total_size(vol)} image={len(payload)} -> {output_image}")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--media", type=Path, required=True)
    parser.add_argument("--media-out", type=Path, required=True,
                        help="Raw removable-media image to place on USB, e.g. umac2.img")
    parser.add_argument("--media-size", type=int, default=4 * 1024 * 1024,
                        help="Size in bytes for the raw removable-media image")
    parser.add_argument("--test-base-image", type=Path, default=ROOT / "assets" / "umac_flash_system7.img")
    parser.add_argument("--test-out", type=Path, required=True)
    parser.add_argument("--finder-test-out", type=Path,
                        help="Optional self-launching local-emulator test image that replaces Finder with the app")
    parser.add_argument("--finder-boot-out", type=Path,
                        help="Optional compact hardware boot image that replaces Finder with the app "
                             "and stores a single media copy in System Folder")
    parser.add_argument("--startup-items-out", type=Path,
                        help="Optional hardware boot image that auto-launches the app from "
                             "System Folder/Startup Items with a single media copy")
    parser.add_argument("--test-size", type=int, default=3 * 1024 * 1024,
                        help="Size in bytes for the local emulator test image")
    args = parser.parse_args()

    build_raw_media_image(args.media, args.media_out, args.media_size)
    build_test_image(args.test_base_image, args.media, args.test_out, args.test_size)
    if args.finder_test_out:
        build_finder_test_image(args.test_base_image, args.media, args.finder_test_out, args.test_size)
    if args.finder_boot_out:
        build_finder_boot_image(args.test_base_image, args.media, args.finder_boot_out, args.test_size)
    if args.startup_items_out:
        build_startup_items_boot_image(args.test_base_image, args.media, args.startup_items_out,
                                       args.test_size)


if __name__ == "__main__":
    main()
