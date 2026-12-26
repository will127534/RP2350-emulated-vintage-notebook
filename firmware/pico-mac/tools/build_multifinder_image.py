#!/usr/bin/env python3

import argparse
import struct
from pathlib import Path

import machfs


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


def read_volume(path: Path) -> machfs.Volume:
    blob = path.read_bytes()
    volume = machfs.Volume()

    if len(blob) >= 84 + 1024 + 2 and blob[84 + 1024:84 + 1026] == b"BD":
        data_size = struct.unpack(">I", blob[64:68])[0]
        volume.read(blob[84:84 + data_size])
        return volume

    volume.read(blob)
    return volume


def resolve_system608_image(system608_dir: Path, basename: str) -> Path:
    candidates = [
        system608_dir / basename,
        system608_dir / basename.replace(" ", "_"),
        system608_dir / f"{basename}.bin",
        system608_dir / f"{basename.replace(' ', '_')}.bin",
    ]

    for candidate in candidates:
        if candidate.exists():
            return candidate

    raise FileNotFoundError(f"Could not find System 6 disk image for {basename!r} in {system608_dir}")


def merge_folder(dst: machfs.Folder, src: machfs.Folder) -> None:
    for name, obj in src.items():
        dst[name] = clone_item(obj)


def ensure_folder(parent: machfs.Folder, name: str) -> machfs.Folder:
    obj = parent.get(name)
    if isinstance(obj, machfs.Folder):
        return obj
    folder = machfs.Folder()
    parent[name] = folder
    return folder


def file_from_forks(data_path: Path, rsrc_path: Path, info_path: Path) -> machfs.File:
    info = info_path.read_bytes()
    if len(info) != 16:
        raise ValueError(f"Unexpected Finder info size for {info_path}: {len(info)}")

    out = machfs.File()
    out.data = bytearray(data_path.read_bytes())
    out.rsrc = bytearray(rsrc_path.read_bytes())
    out.type = info[0:4]
    out.creator = info[4:8]
    out.flags = struct.unpack(">H", info[8:10])[0]
    out.x = struct.unpack(">h", info[10:12])[0]
    out.y = struct.unpack(">h", info[12:14])[0]
    return out


def teachtext_file(text: str) -> machfs.File:
    out = machfs.File()
    out.type = b"TEXT"
    out.creator = b"ttxt"
    out.flags = 0x0100
    # Classic Mac text files conventionally use CR line endings.
    out.data = bytearray(text.replace("\n", "\r").encode("mac_roman", errors="replace"))
    out.rsrc = bytearray()
    return out


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--base-image", required=True, type=Path)
    parser.add_argument("--system608-dir", required=True, type=Path)
    parser.add_argument("--output-image", required=True, type=Path)
    parser.add_argument("--image-size", type=int,
                        help="Output HFS image size in bytes. Defaults to the base image size.")
    parser.add_argument("--macpaint-mfs-dir", type=Path,
                        help="Directory containing MacPaint 2.0 extracted as .data/.rsrc/.info forks")
    parser.add_argument("--minimal-flash", action="store_true",
                        help="Build a compact image for small on-board flash instead of cloning the full base image")
    parser.add_argument("--startup-app", default="System Folder/Multifinder",
                        help="Slash-delimited boot startup app path inside the HFS volume")
    args = parser.parse_args()

    base_volume = read_volume(args.base_image)
    disk1 = read_volume(resolve_system608_image(args.system608_dir, "SSW 6.0.8-800k Disk1of4.sea"))
    disk2 = read_volume(resolve_system608_image(args.system608_dir, "SSW 6.0.8-800k Disk2of4.sea"))
    disk3 = read_volume(resolve_system608_image(args.system608_dir, "SSW 6.0.8-800k Disk3of4.sea"))
    disk4 = read_volume(resolve_system608_image(args.system608_dir, "SSW 6.0.8-800k Disk4of4.sea"))

    if args.minimal_flash:
        out_volume = machfs.Volume()
    else:
        out_volume = clone_item(base_volume)
    out_volume.name = "Pico MultiFinder"

    system_folder = clone_item(base_volume["System Folder"])
    # Merge order matters: disk1's System file has the Control Panel DA
    # (DRVR id=15 "\x00Control Panel") baked into its resource fork, but
    # disk2's System file is the AFP/network variant which drops it in
    # favor of .XPP/.AFPTranslator. We apply disk2 first, then disk1,
    # so disk1's System file wins and Control Panel is preserved. We
    # lose the network drivers — fine for an embedded build with no
    # AppleTalk anyway.
    merge_folder(system_folder, disk2["System Folder"])
    merge_folder(system_folder, disk1["System Folder"])

    # Pull the extra Control Panel cdevs from disk3's System Folder
    # Additions so Sound / Keyboard / Mouse / Map all show up in the
    # Control Panel DA. Small files (<10 KiB each) — worth including
    # even on the minimal build.
    if "System Folder Additions" in disk3:
        sfa = disk3["System Folder Additions"]
        for cdev_name in ("Sound", "Keyboard", "Mouse", "Map"):
            if cdev_name in sfa:
                system_folder[cdev_name] = clone_item(sfa[cdev_name])

    # Keep the existing paravirtual hard-disk support file from the working image.
    if "Hard Disk 20" in base_volume["System Folder"]:
        system_folder["Hard Disk 20"] = clone_item(base_volume["System Folder"]["Hard Disk 20"])

    out_volume["System Folder"] = system_folder

    if not args.minimal_flash:
        extras = machfs.Folder()
        extras["Installer"] = clone_item(disk1["Installer"])
        extras["Installer Script"] = clone_item(disk1["Installer Script"])
        extras["Read Me"] = clone_item(disk1["Read Me"])
        extras["TeachText"] = clone_item(disk1["TeachText"])
        extras["Apple HD SC Setup"] = clone_item(disk2["Apple HD SC Setup"])
        extras["Disk First Aid"] = clone_item(disk2["Disk First Aid"])
        extras["Responder"] = clone_item(disk2["Responder"])
        extras["Apple File Exchange Folder"] = clone_item(disk3["Apple File Exchange Folder"])
        extras["Font/DA Mover Folder"] = clone_item(disk3["Font/DA Mover Folder"])
        extras["MacroMaker Folder"] = clone_item(disk3["MacroMaker Folder"])
        extras["System Folder Additions"] = clone_item(disk3["System Folder Additions"])
        extras["Printer Drivers"] = machfs.Folder()
        merge_folder(extras["Printer Drivers"], disk4)
        out_volume["System 6 Extras"] = extras

    if args.minimal_flash:
        programs = machfs.Folder()
        if "Programs" in base_volume:
            # Prefer MacPaint 2.0 (in umac_flash_multifinder.img) but fall
            # back to 1.3 if only the older one is around.
            wanted = ["MacWrite", "MacPaint 2.0", "MacPaint 1.3"]
            mp_seen = False
            for name in wanted:
                if name in base_volume["Programs"]:
                    if name.startswith("MacPaint"):
                        if mp_seen:
                            continue
                        mp_seen = True
                    programs[name] = clone_item(base_volume["Programs"][name])
        programs["TeachText"] = clone_item(disk1["TeachText"])
        if "Files" in base_volume:
            out_volume["Files"] = clone_item(base_volume["Files"])
        else:
            out_volume["Files"] = machfs.Folder()

        from build_sysbeep_app import build_app as build_sysbeep_app_file
        sysbeep = build_sysbeep_app_file()
        programs["SysBeep Test"] = sysbeep
        print(f"  built SysBeep app ({len(sysbeep.rsrc)} byte rsrc, "
              f"added to /Programs)")

        out_volume["Programs"] = programs

    if args.macpaint_mfs_dir is not None:
        programs = ensure_folder(out_volume, "Programs")
        programs.pop("MacPaint 1.3", None)
        programs["MacPaint 2.0"] = file_from_forks(
            args.macpaint_mfs_dir / "MacPaint 2.0.data",
            args.macpaint_mfs_dir / "MacPaint 2.0.rsrc",
            args.macpaint_mfs_dir / "MacPaint 2.0.info",
        )

    image_size = args.image_size or args.base_image.stat().st_size
    startup_app = tuple(part for part in args.startup_app.split("/") if part)
    payload = out_volume.write(
        size=image_size,
        bootable=True,
        desktopdb=True,
        startapp=startup_app if startup_app else None,
    )
    args.output_image.write_bytes(payload)

    boot_startapp = payload[0x5A:0x6A].rstrip(b"\x00")
    print(f"Wrote {args.output_image} ({len(payload)} bytes)")
    print(f"Startup app in boot blocks: {boot_startapp!r}")
    print(f"Startup app path: {startup_app!r}")


if __name__ == "__main__":
    main()
