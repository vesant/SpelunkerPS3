"""async local network scanner to auto-discover ps3 consoles running cfw, ftp, or webman mod."""

import argparse
import asyncio
import ipaddress
import json
import sys
from typing import Any, Optional

from app.discovery import known_ps3_registry
from app.platform_utils import detect_lan_ipv4


ps3_ftp_keywords = (
    "ps3",
    "webman",
    "multiman",
    "irisman",
    "openps3ftp",
    "cobra",
    "evilnat",
    "rebug",
    "lv2",
    "hen",
)

non_ps3_ftp_keywords = (
    "filezilla",
    "microsoft ftp",
    "vsftpd",
    "proftpd",
    "pure-ftpd",
    "synology",
    "qnap",
)


def classify_ftp_banner(banner: str) -> tuple[bool, int]:
    # score ftp 220 greeting banner for ps3 homebrew ftp signatures
    low = (banner or "").strip().lower()
    if not low:
        return False, 0
    if any(bad in low for bad in non_ps3_ftp_keywords):
        return False, 0
    if any(kw in low for kw in ps3_ftp_keywords):
        return True, 90
    if low.startswith("220"):
        return True, 35
    return False, 0


def classify_http_probe(body: str) -> bool:
    # detect webman mod http dashboard signature on port 80
    low = (body or "").lower()
    return any(sig in low for sig in ("webman", "ps3", "cpursx.ps3", "dev_hdd0", "playstat"))


async def _probe_ftp(ip_text: str, timeout_sec: float = 0.45) -> tuple[bool, str, int]:
    try:
        reader, writer = await asyncio.wait_for(asyncio.open_connection(ip_text, 21), timeout=timeout_sec)
        try:
            line_bytes = await asyncio.wait_for(reader.readline(), timeout=timeout_sec)
            banner = line_bytes.decode("utf-8", errors="ignore").strip()
            ok, score = classify_ftp_banner(banner)
            return ok or True, banner, max(score, 25)
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass
    except Exception:
        return False, "", 0


async def _probe_webman(ip_text: str, timeout_sec: float = 0.45) -> bool:
    try:
        reader, writer = await asyncio.wait_for(asyncio.open_connection(ip_text, 80), timeout=timeout_sec)
        try:
            req = f"GET /cpursx.ps3 HTTP/1.0\r\nHost: {ip_text}\r\nConnection: close\r\n\r\n"
            writer.write(req.encode("ascii"))
            await asyncio.wait_for(writer.drain(), timeout=timeout_sec)
            chunk = await asyncio.wait_for(reader.read(2048), timeout=timeout_sec)
            text = chunk.decode("utf-8", errors="ignore")
            return classify_http_probe(text)
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass
    except Exception:
        return False


async def probe_single_host(ip_text: str, seen_ips: set[str], timeout_sec: float = 0.45) -> Optional[dict[str, Any]]:
    # probe a single lan ipv4 for ftp port 21, webman port 80, or prior app communication
    ftp_open, banner, ftp_score = await _probe_ftp(ip_text, timeout_sec=timeout_sec)
    is_seen = ip_text in seen_ips
    webman_open = False
    if ftp_open or is_seen:
        webman_open = await _probe_webman(ip_text, timeout_sec=timeout_sec)

    score = ftp_score + (100 if is_seen else 0) + (85 if webman_open else 0)
    if not ftp_open and not webman_open and not is_seen:
        return None
    if score < 50 and not is_seen and not webman_open and ftp_score < 40:
        # plain unknown ftp server still reported with lower confidence if no ps3 banner matched
        score = ftp_score

    return {
        "ip": ip_text,
        "ftp_open": ftp_open,
        "webman_open": webman_open,
        "seen_by_app": is_seen,
        "banner": banner,
        "confidence": score,
    }


async def discover_ps3_consoles(
    subnet_ip: Optional[str] = None,
    timeout_sec: float = 0.45,
) -> dict[str, Any]:
    # scan active /24 lan subnet concurrently and rank discovered ps3 consoles
    local_ip = subnet_ip or detect_lan_ipv4()
    seen_list = known_ps3_registry.recent_ips()
    seen_set = set(seen_list)

    candidates: list[str] = []
    for s_ip in seen_list:
        if s_ip != local_ip and s_ip not in candidates:
            candidates.append(s_ip)

    try:
        net = ipaddress.IPv4Network(f"{local_ip}/24", strict=False)
        if not net.network_address.is_loopback:
            for host in net.hosts():
                h_str = str(host)
                if h_str != local_ip and h_str not in candidates:
                    candidates.append(h_str)
    except ValueError:
        pass

    sem = asyncio.Semaphore(64)

    async def worker(target_ip: str) -> Optional[dict[str, Any]]:
        async with sem:
            return await probe_single_host(target_ip, seen_set, timeout_sec=timeout_sec)

    raw_results = await asyncio.gather(*(worker(ip_item) for ip_item in candidates))
    found = [item for item in raw_results if item is not None]
    found.sort(
        key=lambda x: (
            int(x["confidence"]),
            bool(x["ftp_open"]),
            bool(x["webman_open"]),
        ),
        reverse=True,
    )
    primary = found[0]["ip"] if found else None
    return {
        "server_lan_ip": local_ip,
        "primary_ps3_ip": primary,
        "found": found,
    }


def _cli_main() -> int:
    parser = argparse.ArgumentParser(description="auto-discover ps3 console on local network")
    parser.add_argument("--quiet-ip", action="store_true", help="print only primary ps3 ipv4")
    parser.add_argument("--require-ftp", action="store_true", help="only select ps3 with port 21 open")
    parser.add_argument("--timeout", type=float, default=0.45, help="per-host probe timeout seconds")
    args = parser.parse_args()

    res = asyncio.run(discover_ps3_consoles(timeout_sec=args.timeout))
    found = res["found"]
    if args.require_ftp:
        found = [f for f in found if f.get("ftp_open")]
    chosen = found[0]["ip"] if found else ""

    if args.quiet_ip:
        if chosen:
            sys.stdout.write(f"{chosen}\n")
            return 0
        return 1

    sys.stdout.write(json.dumps(res, indent=2) + "\n")
    return 0 if chosen else 1


if __name__ == "__main__":
    raise SystemExit(_cli_main())
