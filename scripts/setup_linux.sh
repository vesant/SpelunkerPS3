#!/usr/bin/env bash
# idempotent linux setup wrapper for spelunkr ps3 local environment
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "${script_dir}/.." && pwd)"

if ! command -v python3 >/dev/null 2>&1; then
    echo "[setup] error: python3 (3.11+) is required." >&2
    exit 1
fi

if command -v docker >/dev/null 2>&1; then
    echo "[setup] docker cli detected."
else
    echo "[setup] note: docker cli not found (only required when compiling ps3 .pkg locally)."
fi

exec python3 "${repo_root}/run_spelunkr.py" --setup-only
