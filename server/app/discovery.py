"""udp broadcast auto-discovery service and passive ps3 client registry on lan."""

import asyncio
import json
import socket
import threading
import time
from typing import Any, Optional

from app.platform_utils import detect_lan_broadcast, detect_lan_ipv4, get_os_label


discover_prefix = "SPELUNKR_DISCOVER_V1"
here_magic = "SPELUNKR_HERE_V1"


class ps3_registry:
    """thread-safe tracker of ps3 console ipv4 addresses seen via udp or http."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._seen: dict[str, float] = {}

    def record_ps3(self, ip_addr: str) -> None:
        clean = (ip_addr or "").strip()
        if not clean or clean.startswith("127.") or clean == "::1":
            return
        with self._lock:
            self._seen[clean] = time.time()

    def recent_ips(self, max_age_sec: float = 86400.0) -> list[str]:
        cutoff = time.time() - max_age_sec
        with self._lock:
            items = [(ip, ts) for ip, ts in self._seen.items() if ts >= cutoff]
        items.sort(key=lambda pair: pair[1], reverse=True)
        return [ip for ip, _ in items]


known_ps3_registry = ps3_registry()


def build_discovery_reply_payload(http_port: int, peer_ip: Optional[str] = None) -> bytes:
    # build compact json announcement returning the exact lan ipv4 reachable by peer_ip
    lan_ip = detect_lan_ipv4(peer_ip=peer_ip)
    payload = {
        "magic": here_magic,
        "host": lan_ip,
        "port": int(http_port),
        "os": get_os_label(),
        "name": socket.gethostname()[:32],
    }
    return json.dumps(payload, separators=(",", ":")).encode("utf-8")


class _discovery_protocol(asyncio.DatagramProtocol):
    def __init__(self, http_port: int) -> None:
        self.http_port = http_port
        self.transport: Optional[asyncio.DatagramTransport] = None

    def connection_made(self, transport: asyncio.BaseTransport) -> None:
        self.transport = transport  # type: ignore[assignment]

    def datagram_received(self, data: bytes, addr: tuple[str, int]) -> None:
        try:
            text = data.decode("utf-8", errors="ignore").strip()
        except Exception:
            return
        if not text.startswith(discover_prefix):
            return
        peer_ip, peer_port = addr[0], addr[1]
        if "|PS3" in text.upper() or "SPELK" in text.upper():
            known_ps3_registry.record_ps3(peer_ip)
        reply = build_discovery_reply_payload(self.http_port, peer_ip=peer_ip)
        if self.transport is not None:
            try:
                self.transport.sendto(reply, (peer_ip, peer_port))
            except OSError:
                pass


class udp_discovery_service:
    """manages background udp 8787 listener and periodic broadcast beacon."""

    def __init__(self, discovery_port: int, http_port: int, beacon_interval_sec: float = 10.0) -> None:
        self.discovery_port = discovery_port
        self.http_port = http_port
        self.beacon_interval_sec = beacon_interval_sec
        self._transport: Optional[asyncio.DatagramTransport] = None
        self._beacon_task: Optional[asyncio.Task[Any]] = None

    async def start(self) -> bool:
        loop = asyncio.get_running_loop()
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
        try:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            sock.setblocking(False)
            sock.bind(("0.0.0.0", self.discovery_port))
            transport, _ = await loop.create_datagram_endpoint(
                lambda: _discovery_protocol(self.http_port),
                sock=sock,
            )
            self._transport = transport  # type: ignore[assignment]
            if self.beacon_interval_sec > 0:
                self._beacon_task = asyncio.create_task(self._beacon_loop())
            return True
        except OSError:
            sock.close()
            return False

    async def _beacon_loop(self) -> None:
        while True:
            await asyncio.sleep(self.beacon_interval_sec)
            if self._transport is None:
                break
            try:
                lan_ip = detect_lan_ipv4()
                bcast = detect_lan_broadcast(lan_ip)
                msg = build_discovery_reply_payload(self.http_port, peer_ip=None)
                self._transport.sendto(msg, (bcast, self.discovery_port))
            except Exception:
                pass

    async def stop(self) -> None:
        if self._beacon_task is not None:
            self._beacon_task.cancel()
            try:
                await self._beacon_task
            except asyncio.CancelledError:
                pass
            self._beacon_task = None
        if self._transport is not None:
            self._transport.close()
            self._transport = None
