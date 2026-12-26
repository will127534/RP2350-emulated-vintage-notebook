#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "Usage: $0 <disc-image.img> [build-dir]" >&2
    exit 1
fi

image_path=$(realpath "$1")
build_dir="${2:-build}"

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd "${script_dir}/.." && pwd)
header_path="${repo_root}/incbin/umac-disc.h"

if [[ ! -f "${image_path}" ]]; then
    echo "Image not found: ${image_path}" >&2
    exit 1
fi

image_size=$(stat -c '%s' "${image_path}")
flash_limit=$((16 * 1024 * 1024))
if (( image_size >= flash_limit )); then
    echo "Image is ${image_size} bytes, which will not fit in a 16 MiB flash build." >&2
    echo "Use a smaller image or external storage instead." >&2
    exit 1
fi

mkdir -p "${repo_root}/incbin"
xxd -i < "${image_path}" > "${header_path}"

echo "Wrote ${header_path} from ${image_path}"
echo "Next:"
echo "  cmake --build ${repo_root}/${build_dir} -j4"
echo "  flash ${repo_root}/${build_dir}/firmware.uf2"
