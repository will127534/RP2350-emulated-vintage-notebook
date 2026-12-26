#!/usr/bin/env python3
"""Build a compact System 7.0.1 HFS image for the embedded build.

Source media:
  - downloads/system701/System7_0_1.img — full pre-installed System 7.0.1
  - assets/umac_flash_minimal.img      — current System 6 image, used as a
                                          donor for Audio Test App and friends

Strategy: clone the System 7 System Folder (Finder + System + a small set of
Control Panels / Apple Menu Items / Extensions), strip TrueType (sfnt) and
most bitmap fonts (NFNT) from the System file to fit in the board's 2 MiB
flash budget. The embedded flash image is still compact, but it keeps a small
default app bundle so the board remains useful even without removable media.
Boot directly to Finder — under System 7, MultiFinder is the only option.
"""

import argparse
import inspect
import struct
import textwrap
from pathlib import Path

import machfs
import machfs.main as _machfs_main
import macresources


# Upstream machfs serializes File.x/.y into the file's FInfo but leaves
# Folder DInfo at all zeros, so Finder ignores any position we set on a
# Folder. Patch Volume.write() so Folder.x/.y land in DInfo.frLocation
# (offset 10..13 of the 16-byte dirUsrInfo).
_FINDER_INITED_BIT = 0x0100  # fInitialized — tells Finder fdLocation/frLocation is authoritative


def _patch_machfs_folder_positions() -> None:
    """Fix three machfs serialization bugs at import time:

    1. Folder DInfo is written as 16 zero bytes, dropping Folder.x/.y.
    2. File FInfo packs (obj.x, obj.y) into the fdLocation field, but
       Mac Point is {v, h} = (y, x) — machfs writes them swapped.
    3. Without the 0x0100 "fInitialized" bit set in fdFlags/frFlags,
       Finder ignores the stored position and auto-places the icon.
       Set it whenever the caller has specified a non-(0,0) position.
    """
    src = textwrap.dedent(inspect.getsource(_machfs_main.Volume.write))
    folder_needle = "dirUsrInfo = bytes(16)"
    folder_replacement = (
        "_frFlags = 0x0100 if (getattr(obj, 'x', 0) or getattr(obj, 'y', 0)) "
        "else 0; "
        "dirUsrInfo = b'\\x00' * 8 + struct.pack('>Hhh', _frFlags, "
        "getattr(obj, 'y', 0), getattr(obj, 'x', 0)) + b'\\x00' * 2"
    )
    file_needle = (
        "filUsrWds = struct.pack('>4s4sHHHxxxxxx', "
        "wrap.type, wrap.creator, obj.flags, obj.x, obj.y)"
    )
    file_replacement = (
        "filUsrWds = struct.pack('>4s4sHHHxxxxxx', "
        "wrap.type, wrap.creator, "
        "obj.flags | (0x0100 if (obj.x or obj.y) else 0), "
        "obj.y, obj.x)"
    )
    for needle in (folder_needle, file_needle):
        if needle not in src:
            raise RuntimeError("machfs Volume.write source has drifted; "
                               f"patch needs updating (missing: {needle!r})")
    new_src = src.replace(folder_needle, folder_replacement)
    new_src = new_src.replace(file_needle, file_replacement)
    scope = dict(_machfs_main.__dict__)
    exec(compile(new_src, "<machfs-patch>", "exec"), scope)
    _machfs_main.Volume.write = scope["write"]


_patch_machfs_folder_positions()


KEEP_SYSTEM_FOLDER_TOPLEVEL = {
    "System",
    "Finder",
    "Apple Menu Items",
    "Control Panels",
    "Extensions",
    "Preferences",
    "Startup Items",
}

# Control Panels list keeps only essentials so the user can tweak Sound and
# Memory. Keep the stock Apple Menu Items; local writable umac priming builds
# the Desktop DB/DF before this image is embedded into the read-only target.
KEEP_APPLE_MENU = {
    "Alarm Clock",
    "Calculator",
    "Chooser",
    "Control Panels",
    "Key Caps",
    "Note Pad",
    "Puzzle",
    "Scrapbook",
}
KEEP_CONTROL_PANELS = {"Sound", "Memory", "Mouse", "Keyboard", "General Controls"}
KEEP_EXTENSIONS: set[str] = set()  # nothing — we don't need any drivers
EMBEDDED_PROGRAMS = ("MacPaint 2.0", "MacWrite")
EMBEDDED_UTILITIES = ("TeachText",)
# SuperClock! archives are importable through LOCAL_CONTROL_PANELS, but leave
# them disabled by default: tested 4.0.2/4.0.4 builds break Finder folder and
# Apple-menu enumeration on the embedded read-only image.
OPTIONAL_CONTROL_PANELS: tuple[str, ...] = ()
LOCAL_CONTROL_PANELS = {
    "SuperClock!": "assets/utilities/SuperClock!.rsrc",
}
EMBEDDED_GAMES = (
    "Missile Command",
    "Lode Runner",
    "Daleks",
    "Solitaire 1.0",
    "Towers of Hanoi",
    "Life",
    "Reversi",
)

# NFNT font families to keep, by font family number stored in the high bits
# of the NFNT resource id (id >> 7). 0=Chicago (system font), 3=Geneva
# (Finder labels), 4=Monaco (monospaced). Keep only the core UI fonts so we
# can spend the flash budget on applications instead.
KEEP_NFNT_FAMILIES = {0, 3, 4}
KEEP_FOND_IDS = {0, 3, 4}
# sfnt (TrueType) resource IDs to keep — these are the ACTUAL Chicago /
# Geneva / Monaco that the Mac Plus Finder needs for its menu bar,
# disk window, and icon labels. System 7.0.1 ships them only as
# TrueType (no bitmap NFNT for these families), so stripping all sfnt
# leaves Finder with nothing but the ROM-embedded Chicago 12 fallback
# and synthesized bold/stretched text at every other size.
KEEP_SFNT_IDS = {5466, 14325, 19697}  # Chicago, Geneva, Monaco

ROOT_ICON_HELLO = (48, 72)
# Grid of icon positions at the volume root (Finder's "View by Icon"
# mode). 76 px horizontal pitch × 54 px vertical, 24 px left margin.
ROOT_ICON_BAD_APPLE       = ( 24, 16)
ROOT_ICON_BAD_APPLE_DATA  = (100, 16)
ROOT_ICON_PROGRAMS        = (176, 16)
ROOT_ICON_GAMES           = ( 24, 70)
ROOT_ICON_SYSTEM_FOLDER   = (100, 70)

# Positions inside the Apps/Programs folder (4 files, 2x2 grid).
TOOLS_ICON_MACPAINT   = ( 24, 16)
TOOLS_ICON_MACWRITE   = (100, 16)
TOOLS_ICON_BAD_APPLE      = ( 24, 70)
TOOLS_ICON_BAD_APPLE_DATA = (100, 70)

# Positions inside the Games folder (4 + 3 grid).
GAMES_POSITIONS = {
    "Missile Command":  ( 24, 16),
    "Lode Runner":      (100, 16),
    "Daleks":           (176, 16),
    "Solitaire 1.0":    (252, 16),
    "Towers of Hanoi":  ( 24, 70),
    "Life":             (100, 70),
    "Reversi":          (176, 70),
}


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


def strip_system_fonts(system_file: machfs.File,
                       bitmap_font_sources: list[machfs.File] | None = None) -> None:
    """Remove sfnt (TrueType), most NFNT (bitmap), and lpch (language
    packages) from the System file to fit our 2 MiB flash budget.

    Mac Plus ROM-only falls back to the embedded Chicago 12 and
    synthesizes all other sizes — Finder's icon labels end up as
    bolded/stretched Chicago 12 instead of proper Geneva 9. To fix,
    pass a list of bitmap_font_sources (System files / font suitcases
    from the multifinder image) and we'll copy their Chicago 12,
    Geneva 9/10/12/14/18, Monaco 9/12 FONT resources into the output
    in priority order (first source wins for duplicate IDs).
    """
    resources = list(macresources.parse_file(system_file.rsrc))
    before = len(system_file.rsrc)

    filtered = []
    for r in resources:
        if r.type == b"sfnt":
            if r.id not in KEEP_SFNT_IDS:
                continue
        if r.type == b"NFNT":
            if (r.id >> 7) not in KEEP_NFNT_FAMILIES:
                continue
        if r.type == b"FOND":
            if r.id not in KEEP_FOND_IDS:
                continue
        # Skip old-format FONTs here; we'll re-add the good ones from
        # the bitmap_font_source below (otherwise we'd keep the System
        # file's own FONTs, which on System 7.0.1 don't cover the sizes
        # we need).
        if r.type == b"FONT":
            continue
        # NOTE: do not strip lpch — System 7 init wedges without
        # these international packages even on an English-only build.
        filtered.append(r)

    # Import bitmap fonts from the extras image so Finder's Geneva 9
    # icon labels render correctly instead of being synthesized from
    # ROM Chicago 12. Walk the list of sources in priority order.
    added_bitmap = 0
    want_ids = {0, 12,                   # Chicago: family header + 12
                384, 393, 394, 396,      # Geneva: header + 9, 10, 12
                398, 402,                # Geneva 14, 18 (scaling fallback)
                512, 521, 524}           # Monaco: header + 9 + 12
    existing_keys = {(r.type, r.id) for r in filtered}
    if bitmap_font_sources:
        for src in bitmap_font_sources:
            src_resources = list(macresources.parse_file(src.rsrc))
            for r in src_resources:
                if r.type == b"FONT" and r.id in want_ids:
                    if (r.type, r.id) not in existing_keys:
                        filtered.append(r)
                        existing_keys.add((r.type, r.id))
                        added_bitmap += 1

    system_file.rsrc = bytearray(macresources.make_file(filtered))
    after = len(system_file.rsrc)
    print(f"  System file rsrc: {before} -> {after} ({before - after} saved, "
          f"{added_bitmap} bitmap fonts imported)")


def keep_only(folder: machfs.Folder, names: set[str]) -> None:
    drop = [n for n in folder if n not in names]
    for n in drop:
        del folder[n]


def find_app(volume: machfs.Volume, app_name: str) -> machfs.File | None:
    """Walk the volume looking for an APPL with the given name."""
    def walk(node):
        if isinstance(node, machfs.File):
            return None
        for n, c in node.items():
            if isinstance(c, machfs.File) and n == app_name:
                return c
            if isinstance(c, machfs.Folder):
                hit = walk(c)
                if hit is not None:
                    return hit
        return None
    return walk(volume)


def find_app_in_volumes(volumes: list[tuple[str, machfs.Volume]], app_name: str
                        ) -> tuple[machfs.File | None, str | None]:
    for label, volume in volumes:
        app = find_app(volume, app_name)
        if app is not None:
            return app, label
    return None, None


def resolve_item(root, path_parts: tuple[str, ...]):
    node = root
    for part in path_parts:
        if not isinstance(node, (machfs.Volume, machfs.Folder)):
            return None
        if part not in node:
            return None
        node = node[part]
    return node


def total_size(node) -> int:
    if isinstance(node, machfs.File):
        return len(node.data) + len(node.rsrc)
    return sum(total_size(c) for c in node.values())


def make_bad_apple_media_file(media_path: Path) -> machfs.File:
    media = machfs.File()
    media.type = b"BAPL"
    media.creator = b"BAPL"
    media.flags = 0x0000
    media.data = bytearray(media_path.read_bytes())
    media.rsrc = bytearray()
    return media


def make_file_from_appledouble(path: Path) -> machfs.File:
    """Build a machfs file from an AppleDouble sidecar emitted by unar."""
    blob = path.read_bytes()
    if len(blob) < 30 or struct.unpack(">I", blob[:4])[0] != 0x00051607:
        raise ValueError(f"{path} is not an AppleDouble file")

    entry_count = struct.unpack(">H", blob[24:26])[0]
    entries = {}
    for i in range(entry_count):
        off = 26 + i * 12
        entry_id, entry_off, entry_len = struct.unpack(">III", blob[off:off + 12])
        entries[entry_id] = blob[entry_off:entry_off + entry_len]

    finder_info = entries.get(9, b"")
    if len(finder_info) < 10:
        raise ValueError(f"{path} has no Finder info entry")

    out = machfs.File()
    out.type = finder_info[0:4]
    out.creator = finder_info[4:8]
    out.flags = struct.unpack(">H", finder_info[8:10])[0]
    out.data = bytearray(entries.get(1, b""))
    out.rsrc = bytearray(entries.get(2, b""))
    return out


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--system7-image", required=True, type=Path,
                        help="Path to the System 7.0.1 source disk image")
    parser.add_argument("--donor-image", required=True, type=Path,
                        help="Path to an existing image to copy apps from")
    parser.add_argument("--extras-image", type=Path,
                        help="Optional richer image to source apps/games from")
    parser.add_argument("--output-image", required=True, type=Path)
    parser.add_argument("--image-size", type=int, default=1359872,
                        help="Output HFS image size in bytes (default sized to fit 2 MiB flash with a compact System 7 image plus a small app bundle)")
    parser.add_argument("--startup-app", default="System Folder/Finder",
                        help="Boot-block startup app path, slash-separated "
                             "(default: System Folder/Finder)")
    parser.add_argument("--finder-app", default="",
                        help="Optional slash-separated app path to install "
                             "as System Folder/Finder for deterministic "
                             "System 7 test boots")
    parser.add_argument("--include-test-apps", action="store_true",
                        help="Keep the internal audio/debug test apps in the image")
    parser.add_argument("--bad-apple-media", type=Path,
                        help="Optional Bad Apple media blob. When present, embed "
                             "a standalone Bad Apple app plus this media at the "
                             "volume root for Finder launch testing.")
    parser.add_argument("--hello-window", action="store_true",
                        help="Embed a simple Toolbox Hello Window app at the volume root.")
    parser.add_argument("--prime-desktop-db", action="store_true",
                        help="After writing the image, run local umac with the "
                             "disc writable long enough for Finder to build the "
                             "Desktop DB from scratch (so user-app icons appear "
                             "on the read-only hardware target). Requires "
                             "external/umac/main and a ROM at assets/rom_800x600.bin.")
    parser.add_argument("--prime-seconds", type=int, default=75,
                        help="Seconds to let Finder run when priming Desktop DB.")
    args = parser.parse_args()

    print(f"Reading System 7 image: {args.system7_image}")
    s7 = read_volume(args.system7_image)
    print(f"Reading donor image:    {args.donor_image}")
    donor = read_volume(args.donor_image)
    extras = None
    if args.extras_image:
        print(f"Reading extras image:   {args.extras_image}")
        extras = read_volume(args.extras_image)

    app_sources: list[tuple[str, machfs.Volume]] = []
    if extras is not None:
        app_sources.append(("extras", extras))
    app_sources.append(("donor", donor))

    out = machfs.Volume()
    out.name = "Pico Sys7"

    # System Folder
    src_sf = s7["System Folder"]
    sf = machfs.Folder()
    sf.crdate = src_sf.crdate
    sf.mddate = src_sf.mddate

    # Always copy System and Finder
    sys_file = clone_item(src_sf["System"])
    # Source Mac-Plus-era bitmap FONTs from the extras image so Finder
    # gets real Chicago/Geneva/Monaco bitmaps at the sizes it actually
    # draws (9, 10, 12, 14, 18). Without these, System 7.0.1's System
    # file has Chicago/Geneva/Monaco only as TrueType (sfnt), and with
    # no TrueType scaler installed the Font Manager synthesizes ugly
    # bold/stretched bitmaps. Two sources cover all the sizes we need:
    #  1. Extras System file: Chicago 12, Geneva 9/12, Monaco 9/12
    #  2. /System 6 Extras/Font/DA Mover Folder/Fonts: Geneva 10/14/18
    bitmap_sources = []
    if extras is not None:
        try:
            bitmap_sources.append(extras["System Folder"]["System"])
        except KeyError:
            pass
        try:
            bitmap_sources.append(extras["System 6 Extras"]["Font/DA Mover Folder"]["Fonts"])
        except KeyError:
            pass
    print("Stripping fonts from System file...")
    strip_system_fonts(sys_file, bitmap_sources)
    sf["System"] = sys_file
    sf["Finder"] = clone_item(src_sf["Finder"])

    if "Apple Menu Items" in src_sf:
        ami = machfs.Folder()
        for n, c in src_sf["Apple Menu Items"].items():
            if n in KEEP_APPLE_MENU and isinstance(c, machfs.File):
                ami[n] = clone_item(c)
        sf["Apple Menu Items"] = ami

    # Slim Control Panels
    if "Control Panels" in src_sf:
        cp = machfs.Folder()
        for n, c in src_sf["Control Panels"].items():
            if n in KEEP_CONTROL_PANELS and isinstance(c, machfs.File):
                cp[n] = clone_item(c)
        for panel_name in OPTIONAL_CONTROL_PANELS:
            panel, source = find_app_in_volumes(app_sources, panel_name)
            if panel is not None:
                cp[panel_name] = clone_item(panel)
                print(f"  brought over {panel_name} from {source} → Control Panels/")
                continue
            local_panel = LOCAL_CONTROL_PANELS.get(panel_name)
            if local_panel:
                local_path = Path(__file__).resolve().parents[2] / local_panel
                if local_path.exists():
                    cp[panel_name] = make_file_from_appledouble(local_path)
                    print(f"  brought over {panel_name} from {local_path} → Control Panels/")
                    continue
            print(f"  WARN: optional control panel {panel_name} not found")
        sf["Control Panels"] = cp

    # Empty Preferences so apps can write into it
    sf["Preferences"] = machfs.Folder()

    # Keep the stock Extensions folder path even when filtering out all
    # extensions. Do not copy Scrapbook File here: on the read-only hardware
    # target it can lead Finder/Scrapbook into write paths that report -127.
    if "Extensions" in src_sf:
        ext = machfs.Folder()
        ext_src = src_sf["Extensions"]
        ext.crdate = ext_src.crdate
        ext.mddate = ext_src.mddate
        ext.bkdate = ext_src.bkdate
        ext.flags = ext_src.flags
        ext.x = ext_src.x
        ext.y = ext_src.y
        for n, c in ext_src.items():
            if n in KEEP_EXTENSIONS and isinstance(c, machfs.File):
                ext[n] = clone_item(c)
        sf["Extensions"] = ext

    if "Startup Items" in src_sf:
        sf["Startup Items"] = clone_item(src_sf["Startup Items"])
    else:
        sf["Startup Items"] = machfs.Folder()

    if args.include_test_apps:
        # Optional embedded debug payload for audio bring-up / regression work.
        from build_alert_probe_app import build_app as build_alert_probe_app_file
        from build_sysbeep_app import build_app as build_sysbeep_app_file
        alert_probe = build_alert_probe_app_file()
        sysbeep = build_sysbeep_app_file()
        print(f"  built Alert Probe ({len(alert_probe.rsrc)} byte rsrc)")
        print(f"  built SysBeep app ({len(sysbeep.rsrc)} byte rsrc)")

        startup = machfs.Folder()
        startup["SysBeep Test"] = sysbeep
        sf["Startup Items"] = startup

    sf.x, sf.y = ROOT_ICON_SYSTEM_FOLDER
    out["System Folder"] = sf

    # Group MacPaint + MacWrite in a Tools folder to keep the root window
    # uncluttered.
    tools = machfs.Folder()
    tools_positions = {
        "MacPaint 2.0": TOOLS_ICON_MACPAINT,
        "MacWrite":     TOOLS_ICON_MACWRITE,
    }
    for app_name in EMBEDDED_PROGRAMS:
        app, source = find_app_in_volumes(app_sources, app_name)
        if app is not None:
            cloned = clone_item(app)
            if app_name in tools_positions:
                cloned.x, cloned.y = tools_positions[app_name]
            tools[app_name] = cloned
            print(f"  brought over {app_name} from {source} ({len(app.data) + len(app.rsrc)} bytes) → Tools/")
        else:
            print(f"  WARN: {app_name} not found")

    for app_name in EMBEDDED_UTILITIES:
        app, source = find_app_in_volumes(app_sources, app_name)
        if app is not None:
            tools[app_name] = clone_item(app)
            print(f"  brought over {app_name} from {source} ({len(app.data) + len(app.rsrc)} bytes) → Programs/")
        else:
            print(f"  WARN: {app_name} not found")

    if tools:
        tools.x, tools.y = ROOT_ICON_PROGRAMS
        out["Programs"] = tools

    if args.include_test_apps:
        programs = machfs.Folder()
        audio_test, source = find_app_in_volumes(app_sources, "Audio Test App")
        if audio_test is not None:
            programs["Audio Test App"] = clone_item(audio_test)
            print(f"  brought over Audio Test App from {source} ({len(audio_test.data) + len(audio_test.rsrc)} bytes)")
        else:
            print("  WARN: Audio Test App not found")
        programs["Alert Probe"] = alert_probe
        programs["SysBeep Test"] = sysbeep
        print("  test apps in /Programs")
        out["Programs"] = programs

    games = machfs.Folder()
    for game_name in EMBEDDED_GAMES:
        game, source = find_app_in_volumes(app_sources, game_name)
        if game is not None:
            cloned = clone_item(game)
            if game_name in GAMES_POSITIONS:
                cloned.x, cloned.y = GAMES_POSITIONS[game_name]
            games[game_name] = cloned
            print(f"  brought over {game_name} from {source} ({len(game.data) + len(game.rsrc)} bytes)")
        else:
            print(f"  WARN: {game_name} not found")

    if games:
        games.x, games.y = ROOT_ICON_GAMES
        out["Games"] = games

    # System 7 Finder creates invisible "Desktop Folder" and "Trash" at volume
    # root on first mount. On a read-only embedded volume that fails with
    # "The desktop folder cannot be created." Pre-create them so Finder just
    # uses the existing ones.
    desktop = machfs.Folder()
    desktop.flags = 0x4000  # fInvisible
    out["Desktop Folder"] = desktop

    trash = machfs.Folder()
    trash.flags = 0x4000
    out["Trash"] = trash

    if args.bad_apple_media:
        from build_bad_apple_app import build_app as build_bad_apple_app_file

        bad_apple_app = build_bad_apple_app_file()
        bad_apple_media = make_bad_apple_media_file(args.bad_apple_media)
        # Put Bad Apple + its data inside the Programs/Apps folder so the
        # root window shrinks to just 3 visible items (Programs, Games,
        # System Folder). The hardware umac port caps Finder's root-window
        # enumeration at 3 visible items from the first ~2 catalog leaves.
        if "Programs" in out:
            bad_apple_app.x, bad_apple_app.y = TOOLS_ICON_BAD_APPLE
            bad_apple_media.x, bad_apple_media.y = TOOLS_ICON_BAD_APPLE_DATA
            out["Programs"]["Bad Apple"] = bad_apple_app
            out["Programs"]["Bad Apple Data"] = bad_apple_media
            print(f"  embedded Bad Apple app ({len(bad_apple_app.data) + len(bad_apple_app.rsrc)} bytes) → Programs/")
            print(f"  embedded Bad Apple Data ({len(bad_apple_media.data)} bytes) → Programs/")
        else:
            bad_apple_app.x, bad_apple_app.y = ROOT_ICON_BAD_APPLE
            bad_apple_media.x, bad_apple_media.y = ROOT_ICON_BAD_APPLE_DATA
            out["Bad Apple"] = bad_apple_app
            out["Bad Apple Data"] = bad_apple_media
            print(f"  embedded Bad Apple app ({len(bad_apple_app.data) + len(bad_apple_app.rsrc)} bytes) → root")
            print(f"  embedded Bad Apple Data ({len(bad_apple_media.data)} bytes) → root")

    if args.hello_window:
        from build_hello_window_app import build_app as build_hello_window_app_file

        hello_app = build_hello_window_app_file()
        hello_app.x, hello_app.y = ROOT_ICON_HELLO
        out["Hello Window"] = hello_app
        print(f"  embedded Hello Window app ({len(hello_app.data) + len(hello_app.rsrc)} bytes)")

    finder_app = tuple(part for part in args.finder_app.split("/") if part)
    if finder_app:
        finder_item = resolve_item(out, finder_app)
        if not isinstance(finder_item, machfs.File):
            raise SystemExit(f"--finder-app target not found or not a file: {finder_app!r}")
        sf["Finder"] = clone_item(finder_item)
        print(f"  replaced Finder with {finder_app!r}")

    # Stats
    print()
    print(f"Total payload: {total_size(out)} bytes")
    for name, item in out.items():
        print(f"  {name}: {total_size(item)}")

    # Boot directly to Audio Test App — skips Finder/Startup Items entirely.
    # System 7 still initialises MultiFinder but launches the specified app
    # as the one process, just like System 6's classic boot-to-app path.
    startup_app = tuple(part for part in args.startup_app.split("/") if part)
    payload = out.write(
        size=args.image_size,
        bootable=True,
        desktopdb=False,
        startapp=startup_app if startup_app else None,
    )
    args.output_image.write_bytes(payload)
    print()
    print(f"Wrote {args.output_image} ({len(payload)} bytes)")
    print(f"Startup app path: {startup_app!r}")
    if finder_app:
        print(f"Finder replaced with: {finder_app!r}")

    if args.prime_desktop_db:
        _prime_desktop_db(args.output_image, args.prime_seconds)


def _prime_desktop_db(image_path: Path, seconds: int) -> None:
    """Boot the image in local umac (writable) so Finder builds a real
    Desktop DB in place. Fixes generic-icon display for user apps on
    the read-only hardware target — the hardware build cannot rebuild
    the Desktop DB because writes are silently discarded.
    """
    import subprocess
    umac_main = Path(__file__).resolve().parents[1] / "external" / "umac" / "main"
    rom = Path(__file__).resolve().parents[2] / "assets" / "rom_4096_800x600.bin"
    if not umac_main.exists():
        print(f"WARN: can't prime Desktop DB — {umac_main} not found")
        return
    if not rom.exists():
        print(f"WARN: can't prime Desktop DB — {rom} not found")
        return
    print(f"Priming Desktop DB via local umac for {seconds}s...")
    result = subprocess.run(
        [str(umac_main), "-r", str(rom), "-d", str(image_path),
         "-H", "-w", "-t", str(seconds)],
        check=False,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True,
    )
    if result.returncode != 0:
        print(result.stdout[-2000:], end="")
        print(result.stderr[-2000:], end="")
        raise SystemExit(f"local umac Desktop DB priming failed with exit code {result.returncode}")

    desktop_sizes: dict[str, int] = {}
    try:
        import struct as _s
        blob = image_path.read_bytes()
        vib = blob[1024:1024 + 162]
        drAlBlSt = _s.unpack('>H', vib[28:30])[0]
        drAlBlkSiz = _s.unpack('>I', vib[20:24])[0]
        first_alloc = _s.unpack('>H', vib[150:152])[0]
        cat_off = drAlBlSt * 512 + first_alloc * drAlBlkSiz
        drCTFlSize = _s.unpack('>I', vib[146:150])[0]
        for n in range(drCTFlSize // 512):
            npos = cat_off + n * 512
            if _s.unpack('>b', blob[npos + 8:npos + 9])[0] != -1:
                continue
            nrecs = _s.unpack('>H', blob[npos + 10:npos + 12])[0]
            for r in range(nrecs):
                ro = _s.unpack('>H', blob[npos + 510 - 2 * r:npos + 512 - 2 * r])[0]
                abs_ = npos + ro
                kl = blob[abs_]
                kpad = kl + 1
                if kpad & 1:
                    kpad += 1
                data = abs_ + kpad
                if blob[data] != 2:
                    continue
                nl = blob[abs_ + 6]
                nm = blob[abs_ + 7:abs_ + 7 + nl].decode('mac_roman', 'replace')
                if nm.startswith('Desktop'):
                    ln = _s.unpack('>I', blob[data + 26:data + 30])[0]
                    desktop_sizes[nm] = ln
    except Exception as e:
        raise SystemExit(f"could not confirm Desktop DB size: {e}") from e

    for name in sorted(desktop_sizes):
        print(f"  {name}: {desktop_sizes[name]} bytes")
    if desktop_sizes.get("Desktop DB", 0) <= 0 or desktop_sizes.get("Desktop DF", 0) <= 0:
        raise SystemExit("local umac did not create non-empty Desktop DB/DF")


if __name__ == "__main__":
    main()
