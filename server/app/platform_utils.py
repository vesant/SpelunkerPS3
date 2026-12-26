"""portable helpers for ffmpeg lookup, fonts, lan ip detection, firewall, and process cleanup."""

import ipaddress
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
from typing import Any, Optional
from PIL import ImageFont


def get_os_label() -> str:
    # return normalized os identifier for api responses and discovery
    if os.name == "nt" or sys.platform.startswith("win"):
        return "windows"
    if sys.platform.startswith("linux"):
        return "linux"
    if sys.platform == "darwin":
        return "macos"
    return sys.platform.lower()


def is_process_elevated() -> bool:
    # check administrator or root privileges across windows and posix
    if os.name == "nt":
        try:
            import ctypes
            return bool(ctypes.windll.shell32.IsUserAnAdmin())
        except Exception:
            return False
    geteuid = getattr(os, "geteuid", None)
    if callable(geteuid):
        return geteuid() == 0
    return False


def refresh_windows_env_path() -> None:
    # reload machine and user path entries on windows without restarting shell
    if os.name != "nt":
        return
    try:
        proc = subprocess.run(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                "[Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')",
            ],
            capture_output=True,
            text=True,
            timeout=8,
            check=False,
        )
        combined = proc.stdout.strip()
        if combined:
            os.environ["PATH"] = combined
    except Exception:
        pass


def resolve_ffmpeg_binary(configured_path: str = "") -> Optional[str]:
    # locate ffmpeg binary from explicit setting, path, or standard package locations
    if configured_path:
        candidate = Path(configured_path)
        if candidate.is_file():
            return str(candidate)
        found_cfg = shutil.which(configured_path)
        if found_cfg:
            return found_cfg

    found = shutil.which("ffmpeg")
    if found:
        return found

    if os.name == "nt":
        refresh_windows_env_path()
        found = shutil.which("ffmpeg")
        if found:
            return found

        roots: list[Path] = []
        prog_files = os.environ.get("ProgramFiles")
        local_app = os.environ.get("LOCALAPPDATA")
        if prog_files:
            roots.append(Path(prog_files) / "WinGet" / "Links")
            roots.append(Path(prog_files) / "WinGet" / "Packages")
        if local_app:
            roots.append(Path(local_app) / "Microsoft" / "WinGet" / "Links")
            roots.append(Path(local_app) / "Microsoft" / "WinGet" / "Packages")

        for root in roots:
            if not root.exists():
                continue
            direct = root / "ffmpeg.exe"
            if direct.is_file():
                return str(direct)
            for match in root.rglob("ffmpeg.exe"):
                if match.is_file():
                    return str(match)

    return None


def ensure_ffmpeg_installed(configured_path: str = "") -> Optional[str]:
    # verify ffmpeg and attempt non-interactive installation if missing
    existing = resolve_ffmpeg_binary(configured_path)
    if existing:
        return existing

    if os.name == "nt":
        winget = shutil.which("winget")
        if winget:
            args = [
                winget,
                "install",
                "--exact",
                "--id",
                "Gyan.FFmpeg",
                "--source",
                "winget",
                "--silent",
                "--accept-package-agreements",
                "--accept-source-agreements",
            ]
            if is_process_elevated():
                args.extend(["--scope", "machine"])
            try:
                subprocess.run(args, check=False, timeout=240)
            except Exception:
                pass
            refresh_windows_env_path()
            return resolve_ffmpeg_binary(configured_path)
    elif sys.platform.startswith("linux"):
        managers = [
            (["apt-get", "update"], ["apt-get", "install", "-y", "ffmpeg"]),
            ([], ["dnf", "install", "-y", "ffmpeg"]),
            ([], ["pacman", "-Sy", "--noconfirm", "ffmpeg"]),
        ]
        prefix: list[str] = []
        if not is_process_elevated():
            sudo_bin = shutil.which("sudo")
            if sudo_bin:
                prefix = [sudo_bin, "-n"]
            else:
                return None
        for pre_cmd, install_cmd in managers:
            if not shutil.which(install_cmd[0]):
                continue
            try:
                if pre_cmd:
                    subprocess.run(prefix + pre_cmd, check=False, timeout=90)
                subprocess.run(prefix + install_cmd, check=False, timeout=180)
            except Exception:
                pass
            found = resolve_ffmpeg_binary(configured_path)
            if found:
                return found

    return resolve_ffmpeg_binary(configured_path)


def candidate_font_paths(configured_path: str = "") -> list[Path]:
    # build ordered list of candidate truetype font paths without hardcoded separators
    candidates: list[Path] = []
    if configured_path:
        candidates.append(Path(configured_path))

    if os.name == "nt":
        sys_root = os.environ.get("SystemRoot") or os.environ.get("WINDIR")
        if sys_root:
            fonts_dir = Path(sys_root) / "Fonts"
            for name in ("arial.ttf", "segoeui.ttf", "consola.ttf", "tahoma.ttf"):
                candidates.append(fonts_dir / name)

    posix_root = Path(os.sep)
    linux_tuples = [
        ("usr", "share", "fonts", "truetype", "dejavu", "DejaVuSans.ttf"),
        ("usr", "share", "fonts", "truetype", "liberation", "LiberationSans-Regular.ttf"),
        ("usr", "share", "fonts", "TTF", "DejaVuSans.ttf"),
        ("usr", "share", "fonts", "noto", "NotoSans-Regular.ttf"),
        ("usr", "share", "fonts", "dejavu-sans-fonts", "DejaVuSans.ttf"),
    ]
    for parts in linux_tuples:
        candidates.append(posix_root.joinpath(*parts))

    return candidates


def resolve_font_path(configured_path: str = "") -> Optional[Path]:
    # return first existing font file path or none
    for path in candidate_font_paths(configured_path):
        try:
            if path.is_file():
                return path
        except OSError:
            continue
    return None


def load_font(size: int, configured_path: str = "") -> Any:
    # load truetype font at given pixel size with safe default bitmap fallback
    font_file = resolve_font_path(configured_path)
    if font_file is not None:
        try:
            return ImageFont.truetype(str(font_file), size=size)
        except Exception:
            pass
    try:
        return ImageFont.load_default(size=size)
    except TypeError:
        return ImageFont.load_default()


def _is_usable_lan_ip(ip_text: str) -> bool:
    # filter out loopback, link-local, and unspecified ipv4 addresses
    try:
        addr = ipaddress.IPv4Address(ip_text)
    except ValueError:
        return False
    if addr.is_loopback or addr.is_link_local or addr.is_unspecified or addr.is_multicast:
        return False
    return True


def detect_lan_ipv4(peer_ip: Optional[str] = None) -> str:
    # determine primary physical lan ipv4 reachable by ps3 clients
    targets: list[str] = []
    if peer_ip and _is_usable_lan_ip(peer_ip):
        targets.append(peer_ip)
    targets.extend(["192.168.1.1", "8.8.8.8", "1.1.1.1"])

    for target in targets:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.connect((target, 80))
            local_ip = sock.getsockname()[0]
            if _is_usable_lan_ip(local_ip):
                return local_ip
        except OSError:
            pass
        finally:
            sock.close()

    try:
        host_ips = socket.gethostbyname_ex(socket.gethostname())[2]
        preferred: list[str] = []
        fallback: list[str] = []
        for ip_item in host_ips:
            if not _is_usable_lan_ip(ip_item):
                continue
            if ip_item.startswith("192.168.") or ip_item.startswith("10."):
                preferred.append(ip_item)
            else:
                fallback.append(ip_item)
        if preferred:
            return preferred[0]
        if fallback:
            return fallback[0]
    except OSError:
        pass

    return "127.0.0.1"


def detect_lan_broadcast(lan_ip: Optional[str] = None) -> str:
    # derive /24 subnet broadcast address from detected lan ipv4
    ip_val = lan_ip or detect_lan_ipv4()
    try:
        net = ipaddress.IPv4Network(f"{ip_val}/24", strict=False)
        if not net.network_address.is_loopback:
            return str(net.broadcast_address)
    except ValueError:
        pass
    return "255.255.255.255"


def check_firewall_status(port: int = 8787) -> dict[str, Any]:
    # inspect current tcp and udp firewall allowance without modifying system state
    result: dict[str, Any] = {
        "os": get_os_label(),
        "port": port,
        "tcp_allowed": True,
        "udp_allowed": True,
        "network_private": True,
        "details": "not applicable",
    }
    if os.name == "nt":
        ps_check = (
            f"$tcp = [bool](Get-NetFirewallRule -DisplayName 'Spelunkr PS3 Server TCP {port}' -ErrorAction SilentlyContinue | Where-Object Enabled -eq 'True'); "
            f"if (-not $tcp) {{ $tcp = [bool](Get-NetFirewallPortFilter -Protocol TCP -ErrorAction SilentlyContinue | "
            f"Where-Object LocalPort -eq '{port}' | Get-NetFirewallRule -ErrorAction SilentlyContinue | "
            f"Where-Object {{ $_.Enabled -eq 'True' -and $_.Direction -eq 'Inbound' -and $_.Action -eq 'Allow' }}) }}; "
            f"$udp = [bool](Get-NetFirewallRule -DisplayName 'Spelunkr PS3 Discovery UDP {port}' -ErrorAction SilentlyContinue | Where-Object Enabled -eq 'True'); "
            f"if (-not $udp) {{ $udp = [bool](Get-NetFirewallPortFilter -Protocol UDP -ErrorAction SilentlyContinue | "
            f"Where-Object LocalPort -eq '{port}' | Get-NetFirewallRule -ErrorAction SilentlyContinue | "
            f"Where-Object {{ $_.Enabled -eq 'True' -and $_.Direction -eq 'Inbound' -and $_.Action -eq 'Allow' }}) }}; "
            f"$prof = Get-NetConnectionProfile -ErrorAction SilentlyContinue | "
            f"Where-Object {{ $_.IPv4Connectivity -ne 'Disconnected' -and $_.InterfaceAlias -notmatch 'vEthernet|WSL|Docker|Loopback' }}; "
            f"$priv = if ($prof) {{ [bool]($prof | Where-Object NetworkCategory -eq 'Private') }} else {{ $true }}; "
            f"Write-Output \"$tcp|$udp|$priv\""
        )
        try:
            proc = subprocess.run(
                ["powershell", "-NoProfile", "-Command", ps_check],
                capture_output=True,
                text=True,
                timeout=12,
                check=False,
            )
            parts = proc.stdout.strip().splitlines()[-1].split("|") if proc.stdout.strip() else []
            if len(parts) == 3:
                result["tcp_allowed"] = parts[0].strip().lower() == "true"
                result["udp_allowed"] = parts[1].strip().lower() == "true"
                result["network_private"] = parts[2].strip().lower() == "true"
                result["details"] = "checked via windows defender firewall"
        except Exception as exc:
            result["details"] = f"check error: {exc}"
    elif sys.platform.startswith("linux"):
        ufw = shutil.which("ufw")
        if ufw and is_process_elevated():
            try:
                proc = subprocess.run([ufw, "status"], capture_output=True, text=True, timeout=6, check=False)
                out = proc.stdout.lower()
                if "status: active" in out:
                    result["tcp_allowed"] = f"{port}/tcp" in out or f"{port} " in out
                    result["udp_allowed"] = f"{port}/udp" in out or f"{port} " in out
                    result["details"] = "checked via ufw"
            except Exception:
                pass
    return result


def ensure_firewall_rules(port: int = 8787, auto_elevate: bool = True) -> dict[str, Any]:
    # ensure tcp and udp port rules exist idempotently without duplicating existing rules
    status = check_firewall_status(port=port)
    if status["tcp_allowed"] and status["udp_allowed"] and status["network_private"]:
        status["changed"] = False
        return status

    if os.name == "nt":
        ps_apply = (
            "$profs = Get-NetConnectionProfile -ErrorAction SilentlyContinue | "
            "Where-Object { $_.NetworkCategory -eq 'Public' -and $_.DomainAuthenticationKind -eq 'None' -and "
            "$_.InterfaceAlias -notmatch 'vEthernet|WSL|Docker|VPN|Loopback' }; "
            "foreach ($p in $profs) { Set-NetConnectionProfile -InterfaceIndex $p.InterfaceIndex -NetworkCategory Private -ErrorAction SilentlyContinue }; "
            f"$tcp = Get-NetFirewallPortFilter -Protocol TCP -ErrorAction SilentlyContinue | Where-Object LocalPort -eq '{port}' | "
            "Get-NetFirewallRule -ErrorAction SilentlyContinue | Where-Object { $_.Enabled -eq 'True' -and $_.Direction -eq 'Inbound' -and $_.Action -eq 'Allow' }; "
            f"if (-not $tcp) {{ New-NetFirewallRule -Name 'Spelunkr-PS3-Server-TCP-{port}' -DisplayName 'Spelunkr PS3 Server TCP {port}' "
            f"-Direction Inbound -Action Allow -Protocol TCP -LocalPort {port} -Profile Private -Enabled True | Out-Null }}; "
            f"$udp = Get-NetFirewallPortFilter -Protocol UDP -ErrorAction SilentlyContinue | Where-Object LocalPort -eq '{port}' | "
            "Get-NetFirewallRule -ErrorAction SilentlyContinue | Where-Object { $_.Enabled -eq 'True' -and $_.Direction -eq 'Inbound' -and $_.Action -eq 'Allow' }; "
            f"if (-not $udp) {{ New-NetFirewallRule -Name 'Spelunkr-PS3-Discovery-UDP-{port}' -DisplayName 'Spelunkr PS3 Discovery UDP {port}' "
            f"-Direction Inbound -Action Allow -Protocol UDP -LocalPort {port} -Profile Private -Enabled True | Out-Null }}"
        )
        try:
            if is_process_elevated():
                subprocess.run(["powershell", "-NoProfile", "-Command", ps_apply], check=False, timeout=20)
            elif auto_elevate:
                elevate_cmd = (
                    "Start-Process powershell -Verb RunAs -Wait -WindowStyle Hidden "
                    f"-ArgumentList @('-NoProfile','-Command',\"{ps_apply.replace('\"', '`\"')}\")"
                )
                subprocess.run(["powershell", "-NoProfile", "-Command", elevate_cmd], check=False, timeout=45)
        except Exception:
            pass
        updated = check_firewall_status(port=port)
        updated["changed"] = True
        return updated

    if sys.platform.startswith("linux"):
        prefix: list[str] = []
        if not is_process_elevated():
            sudo_bin = shutil.which("sudo")
            if sudo_bin:
                prefix = [sudo_bin, "-n"]
            else:
                status["changed"] = False
                return status
        ufw = shutil.which("ufw")
        firewall_cmd = shutil.which("firewall-cmd")
        try:
            if ufw:
                subprocess.run(prefix + [ufw, "allow", f"{port}/tcp"], check=False, timeout=10)
                subprocess.run(prefix + [ufw, "allow", f"{port}/udp"], check=False, timeout=10)
            elif firewall_cmd:
                subprocess.run(prefix + [firewall_cmd, "--add-port", f"{port}/tcp", "--permanent"], check=False, timeout=10)
                subprocess.run(prefix + [firewall_cmd, "--add-port", f"{port}/udp", "--permanent"], check=False, timeout=10)
                subprocess.run(prefix + [firewall_cmd, "--reload"], check=False, timeout=10)
        except Exception:
            pass
        updated = check_firewall_status(port=port)
        updated["changed"] = True
        return updated

    status["changed"] = False
    return status


def popen_process_group_kwargs() -> dict[str, Any]:
    # return cross-platform subprocess isolation kwargs without shell=true
    if os.name == "nt":
        flag = getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)
        return {"creationflags": flag} if flag else {}
    return {"start_new_session": True}


def terminate_process_safely(proc: Optional[subprocess.Popen[Any]], timeout_sec: float = 2.0) -> None:
    # cleanly terminate child process and force kill on timeout without zombies
    if proc is None:
        return
    try:
        if proc.stdin and not proc.stdin.closed:
            try:
                proc.stdin.close()
            except Exception:
                pass
        if proc.poll() is None:
            try:
                proc.terminate()
            except Exception:
                pass
            try:
                proc.wait(timeout=timeout_sec)
            except subprocess.TimeoutExpired:
                try:
                    proc.kill()
                except Exception:
                    pass
                try:
                    proc.wait(timeout=1.5)
                except Exception:
                    pass
    finally:
        for stream in (proc.stdout, proc.stderr):
            if stream is not None and not stream.closed:
                try:
                    stream.close()
                except Exception:
                    pass
