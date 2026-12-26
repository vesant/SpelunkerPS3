#!/usr/bin/env bash
# builds ps3 eboot.bin and installable .pkg inside existing ps3dev docker image
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "${script_dir}/.." && pwd)"
ps3_dir="${repo_root}/ps3"
dist_dir="${repo_root}/dist"

vpy="${repo_root}/server/.venv/bin/python"
py_bin="python3"
if [ -x "${vpy}" ]; then
    py_bin="${vpy}"
fi

if [ ! -f "${ps3_dir}/ICON0.PNG" ] || [ ! -f "${ps3_dir}/PIC1.PNG" ]; then
    "${py_bin}" "${script_dir}/generate_assets.py"
fi

chosen_image=""
for candidate in "ps3dev-docker:latest" "hldtux/ps3dev:latest"; do
    if docker image inspect "${candidate}" >/dev/null 2>&1; then
        chosen_image="${candidate}"
        break
    fi
done

if [ -z "${chosen_image}" ]; then
    chosen_image="hldtux/ps3dev:latest"
    echo "[build] pulling ${chosen_image} ..."
    docker pull "${chosen_image}"
fi

make_cmd="make pkg"
if [ "${1:-}" = "--clean" ]; then
    make_cmd="make clean && make pkg"
fi

echo "[build] using ps3dev image: ${chosen_image}"
docker run --rm -v "${ps3_dir}:/build" -w /build "${chosen_image}" sh -c "${make_cmd}"

mkdir -p "${dist_dir}"
cp -f "${ps3_dir}/spelunkr_ps3.pkg" "${dist_dir}/spelunkr_ps3.pkg"
cp -f "${ps3_dir}/build/EBOOT.BIN" "${dist_dir}/EBOOT.BIN"
if [ -f "${ps3_dir}/spelunkr_ps3.elf" ]; then
    cp -f "${ps3_dir}/spelunkr_ps3.elf" "${dist_dir}/spelunkr_ps3.elf"
fi
cp -f "${ps3_dir}/config.ini.example" "${dist_dir}/config.ini.example"

echo "[build] success -> dist/spelunkr_ps3.pkg and dist/EBOOT.BIN"
