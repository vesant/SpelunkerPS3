#!/usr/bin/env bash
# deploys .pkg or eboot.bin to ps3 over ftp with automatic lan ps3 ip discovery
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "${script_dir}/.." && pwd)"
server_dir="${repo_root}/server"
dist_dir="${repo_root}/dist"

mode="pkg"
ps3_ip="auto"
ftp_port="21"

while [ $# -gt 0 ]; do
    case "$1" in
        --mode|-m)
            mode="${2:-pkg}"
            shift 2
            ;;
        --ps3-ip|-i)
            ps3_ip="${2:-auto}"
            shift 2
            ;;
        --port|-p)
            ftp_port="${2:-21}"
            shift 2
            ;;
        *)
            shift
            ;;
    esac
done

vpy="${server_dir}/.venv/bin/python"
py_bin="python3"
if [ -x "${vpy}" ]; then
    py_bin="${vpy}"
fi

if [ -z "${ps3_ip}" ] || [ "${ps3_ip}" = "auto" ]; then
    echo "[deploy] scanning local network for active ps3 ftp server ..."
    ps3_ip="$(cd "${server_dir}" && "${py_bin}" -m app.ps3_scanner --quiet-ip --require-ftp || true)"
    if [ -z "${ps3_ip}" ]; then
        echo "[deploy] error: no ps3 with active ftp found on lan. turn on ps3 or pass --ps3-ip <ip>" >&2
        exit 1
    fi
    echo "[deploy] auto-discovered ps3 at ${ps3_ip}"
fi

mode_low="$(printf '%s' "${mode}" | tr '[:upper:]' '[:lower:]')"
if [ "${mode_low}" = "pkg" ]; then
    local_file="${dist_dir}/spelunkr_ps3.pkg"
    remote_dir="/dev_hdd0/packages"
    remote_name="spelunkr_ps3.pkg"
else
    local_file="${dist_dir}/EBOOT.BIN"
    remote_dir="/dev_hdd0/game/SPELK0001/USRDIR"
    remote_name="EBOOT.BIN"
fi

if [ ! -f "${local_file}" ]; then
    echo "[deploy] error: ${local_file} not found (run scripts/build_ps3.sh first)" >&2
    exit 1
fi

echo "[deploy] uploading ${local_file} -> ftp://${ps3_ip}:${ftp_port}${remote_dir}/${remote_name} ..."
"${py_bin}" - "${ps3_ip}" "${ftp_port}" "${local_file}" "${remote_dir}" "${remote_name}" <<'PY'
import ftplib, pathlib, sys
host, port, src, rdir, rname = sys.argv[1], int(sys.argv[2]), pathlib.Path(sys.argv[3]), sys.argv[4], sys.argv[5]
ftp = ftplib.FTP()
ftp.connect(host, port, timeout=15)
ftp.login("anonymous", "spelunkr@lan")
try:
    ftp.cwd(rdir)
except Exception:
    cur = ""
    for part in [p for p in rdir.split("/") if p]:
        cur += "/" + part
        try:
            ftp.cwd(cur)
        except Exception:
            ftp.mkd(cur)
            ftp.cwd(cur)
with src.open("rb") as fh:
    ftp.storbinary("STOR " + rname, fh, blocksize=65536)
ftp.quit()
print("[deploy] transfer complete.")
PY
