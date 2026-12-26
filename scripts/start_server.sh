#!/usr/bin/env bash
# starts spelunkr ps3 local server on 0.0.0.0:8787 with auto-bootstrap and udp discovery
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "${script_dir}/.." && pwd)"

vpy="${repo_root}/server/.venv/bin/python"
if [ -x "${vpy}" ]; then
    py_bin="${vpy}"
else
    py_bin="python3"
fi

exec "${py_bin}" "${repo_root}/run_spelunkr.py" "$@"
