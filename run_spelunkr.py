"""zero-config bootstrapper that installs missing dependencies, configures firewall, and runs server."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys


repo_root = Path(__file__).resolve().parent
server_dir = repo_root / "server"
venv_dir = server_dir / ".venv"


def _venv_python_path() -> Path:
    if os.name == "nt":
        return venv_dir / "Scripts" / "python.exe"
    return venv_dir / "bin" / "python"


def _ensure_venv_and_requirements() -> Path:
    vpy = _venv_python_path()
    if not vpy.is_file():
        print("[setup] creating python virtual environment in server/.venv ...")
        subprocess.run([sys.executable, "-m", "venv", str(venv_dir)], check=True)

    req_file = server_dir / "requirements.txt"
    req_hash = hashlib.sha256(req_file.read_bytes()).hexdigest()
    stamp_file = venv_dir / ".requirements.sha256"
    current_hash = stamp_file.read_text(encoding="ascii").strip() if stamp_file.is_file() else ""

    if current_hash != req_hash:
        print("[setup] installing python dependencies into server/.venv ...")
        subprocess.run(
            [str(vpy), "-m", "pip", "install", "--disable-pip-version-check", "-r", str(req_file)],
            check=True,
        )
        stamp_file.write_text(req_hash + "\n", encoding="ascii")
    return vpy


def _ensure_env_file() -> None:
    target_env = server_dir / ".env"
    example_env = server_dir / ".env.example"
    if not target_env.exists() and example_env.is_file():
        shutil.copyfile(example_env, target_env)
        print("[setup] initialized server/.env from .env.example")


def _ensure_ps3_assets(vpy: Path) -> None:
    icon_file = repo_root / "ps3" / "ICON0.PNG"
    pic_file = repo_root / "ps3" / "PIC1.PNG"
    gen_script = repo_root / "scripts" / "generate_assets.py"
    if (not icon_file.is_file() or not pic_file.is_file()) and gen_script.is_file():
        print("[setup] generating ps3 xmb artwork assets ...")
        subprocess.run([str(vpy), str(gen_script)], check=False)


def _run_in_venv_bootstrap(vpy: Path, auto_elevate: bool, scan_ps3: bool) -> int:
    # run platform checks using the virtualenv where dotenv and pillow exist
    helper_code = (
        "import asyncio, json, sys\n"
        "from app.config import settings\n"
        "from app.platform_utils import detect_lan_ipv4, ensure_ffmpeg_installed, ensure_firewall_rules\n"
        "from app.ps3_scanner import discover_ps3_consoles\n"
        "ff = ensure_ffmpeg_installed(settings.ffmpeg_path)\n"
        f"fw = ensure_firewall_rules(port=settings.port, auto_elevate={bool(auto_elevate)!r})\n"
        "lan_ip = detect_lan_ipv4()\n"
        "ps3_info = asyncio.run(discover_ps3_consoles(subnet_ip=lan_ip, timeout_sec=0.35)) "
        f"if {bool(scan_ps3)!r} else {{'primary_ps3_ip': None, 'found': []}}\n"
        "print(json.dumps({'ffmpeg': ff, 'firewall': fw, 'lan_ip': lan_ip, 'port': settings.port, 'ps3': ps3_info}))\n"
    )
    proc = subprocess.run(
        [str(vpy), "-c", helper_code],
        cwd=str(server_dir),
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        sys.stderr.write(proc.stderr)
        return proc.returncode

    lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
    if lines:
        import json
        info = json.loads(lines[-1])
        ff_bin = info.get("ffmpeg")
        fw = info.get("firewall", {})
        lan_ip = info.get("lan_ip")
        port = info.get("port", 8787)
        ps3 = info.get("ps3", {})

        print(f"[ready] server lan address : http://{lan_ip}:{port}")
        print(f"[ready] udp auto-discovery : 0.0.0.0:{port}/udp (ps3 finds this pc automatically)")
        print(f"[ready] ffmpeg binary      : {ff_bin or 'NOT FOUND (install ffmpeg to enable video transcoding)'}")
        print(
            f"[ready] firewall (port {port}): tcp={'ok' if fw.get('tcp_allowed') else 'check'} "
            f"udp={'ok' if fw.get('udp_allowed') else 'check'} "
            f"private_net={'ok' if fw.get('network_private') else 'public'}"
        )
        primary_ps3 = ps3.get("primary_ps3_ip")
        if primary_ps3:
            print(f"[ready] detected ps3 on lan: {primary_ps3}")
        elif scan_ps3:
            print("[ready] detected ps3 on lan: none active yet (will auto-link as soon as ps3 opens app)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="bootstrap and start spelunkr ps3 local server")
    parser.add_argument("--setup-only", action="store_true", help="prepare environment and exit")
    parser.add_argument("--no-elevate", action="store_true", help="do not prompt uac elevation for firewall")
    parser.add_argument("--no-ps3-scan", action="store_true", help="skip initial lan scan for ps3")
    parser.add_argument("--host", default="", help="override bind host")
    parser.add_argument("--port", type=int, default=0, help="override bind port")
    args = parser.parse_args()

    vpy = _ensure_venv_and_requirements()
    _ensure_env_file()
    _ensure_ps3_assets(vpy)

    rc = _run_in_venv_bootstrap(
        vpy=vpy,
        auto_elevate=not args.no_elevate,
        scan_ps3=not args.no_ps3_scan,
    )
    if rc != 0:
        return rc
    if args.setup_only:
        print("[setup] environment preparation complete.")
        return 0

    env = dict(os.environ)
    if args.host:
        env["SPELUNKR_HOST"] = args.host
    if args.port > 0:
        env["SPELUNKR_PORT"] = str(args.port)

    uvicorn_cmd = [
        str(vpy),
        "-m",
        "uvicorn",
        "app.main:app",
        "--host",
        env.get("SPELUNKR_HOST", "0.0.0.0"),
        "--port",
        env.get("SPELUNKR_PORT", "8787"),
    ]
    return subprocess.call(uvicorn_cmd, cwd=str(server_dir), env=env)


if __name__ == "__main__":
    raise SystemExit(main())
