#!/usr/bin/env python3

from __future__ import annotations

import argparse
import struct
from pathlib import Path

import machfs
import macresources

SUPPORTED_IDS = (5, 6, 8, 9)
OUTPUT_RATE = 22254


def load_system_resources(image_path: Path):
    volume = machfs.Volume()
    volume.read(image_path.read_bytes())
    system_file = volume["System Folder"]["System"]
    resources = list(macresources.parse_file(system_file.rsrc))
    by_type: dict[bytes, dict[int, macresources.Resource]] = {}
    for resource in resources:
        by_type.setdefault(resource.type, {})[resource.id] = resource
    return by_type


def decode_standard_snd(resource: macresources.Resource) -> tuple[str, bytes]:
    data = resource.data
    fmt = struct.unpack_from(">H", data, 0)[0]
    if fmt != 1:
        raise ValueError(f"resource {resource.id} is not format 1")

    modifier_count = struct.unpack_from(">H", data, 2)[0]
    command_off = 4 + modifier_count * 6
    command_count = struct.unpack_from(">H", data, command_off)[0]
    if command_count != 1:
        raise ValueError(f"resource {resource.id} uses {command_count} commands")
    command_off += 2
    cmd, _param1, param2 = struct.unpack_from(">HhL", data, command_off)
    if cmd != 0x8051:
        raise ValueError(f"resource {resource.id} uses unsupported cmd 0x{cmd:04x}")

    header_off = param2
    sample_ptr, length, sample_rate, loop_start, loop_end, encoding, base_freq = struct.unpack_from(
        ">LLLLLBb", data, header_off
    )
    if sample_ptr != 0:
        raise ValueError(f"resource {resource.id} uses external sample_ptr")
    if sample_rate != 0x2B7745D1:
        raise ValueError(f"resource {resource.id} uses sample rate 0x{sample_rate:08x}")
    if encoding != 0:
        raise ValueError(f"resource {resource.id} uses encoding {encoding}")
    if loop_start + 2 != loop_end + 1:
        # The stock alerts still carry a nominal loop region, but we only play them once.
        pass

    sample_data = data[header_off + 22 : header_off + 22 + length]
    if len(sample_data) != length:
        raise ValueError(f"resource {resource.id} truncated sample payload")

    upsampled = bytearray()
    for sample in sample_data:
        upsampled.append(sample)
        upsampled.append(sample)

    name = resource.name if isinstance(resource.name, str) else resource.name.decode("mac_roman")
    return name, bytes(upsampled)


def emit_header(image_path: Path, out_path: Path) -> None:
    resources = load_system_resources(image_path)
    sounds = []
    for sound_id in SUPPORTED_IDS:
        name, samples = decode_standard_snd(resources[b"snd "][sound_id])
        sounds.append((sound_id, name, samples))

    lines: list[str] = []
    lines.append("#ifndef ALERT_COMPAT_DATA_H")
    lines.append("#define ALERT_COMPAT_DATA_H")
    lines.append("")
    lines.append("#include <stddef.h>")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append(f"#define ALERT_COMPAT_SAMPLE_RATE_HZ {OUTPUT_RATE}u")
    lines.append("")
    lines.append("struct alert_compat_sound {")
    lines.append("        uint16_t id;")
    lines.append("        const char *name;")
    lines.append("        uint32_t sample_count;")
    lines.append("        const uint8_t *samples;")
    lines.append("};")
    lines.append("")

    for sound_id, _name, samples in sounds:
        lines.append(f"static const uint8_t alert_compat_sound_{sound_id}[] = {{")
        row: list[str] = []
        for index, sample in enumerate(samples):
            row.append(f"0x{sample:02x}")
            if len(row) == 16 or index + 1 == len(samples):
                lines.append("        " + ", ".join(row) + ",")
                row = []
        lines.append("};")
        lines.append("")

    lines.append("static const struct alert_compat_sound alert_compat_sounds[] = {")
    for sound_id, name, samples in sounds:
        lines.append(
            f'        {{ {sound_id}u, "{name}", {len(samples)}u, alert_compat_sound_{sound_id} }},'
        )
    lines.append("};")
    lines.append("")
    lines.append("static inline const struct alert_compat_sound *alert_compat_find(uint16_t id)")
    lines.append("{")
    lines.append("        for (size_t i = 0; i < sizeof(alert_compat_sounds) / sizeof(alert_compat_sounds[0]); i++) {")
    lines.append("                if (alert_compat_sounds[i].id == id)")
    lines.append("                        return &alert_compat_sounds[i];")
    lines.append("        }")
    lines.append("        return NULL;")
    lines.append("}")
    lines.append("")
    lines.append("#endif")
    lines.append("")

    out_path.write_text("\n".join(lines), encoding="ascii")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    emit_header(args.image, args.output)


if __name__ == "__main__":
    main()
