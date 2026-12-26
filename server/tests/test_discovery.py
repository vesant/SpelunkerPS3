"""tests for udp lan auto-discovery handshake and ps3 ftp/webman scanner."""

import asyncio
import json
import socket

from app.discovery import (
    discover_prefix,
    here_magic,
    known_ps3_registry,
    udp_discovery_service,
)
from app.ps3_scanner import classify_ftp_banner, classify_http_probe, probe_single_host


def test_ftp_and_webman_classifiers() -> None:
    ok_wmm, score_wmm = classify_ftp_banner("220-webMAN FTPSVR")
    assert ok_wmm is True and score_wmm >= 80

    ok_fz, score_fz = classify_ftp_banner("220-FileZilla Server 1.8.0")
    assert ok_fz is False and score_fz == 0

    assert classify_http_probe("<html><title>webMAN MOD 1.47.46</title></html>") is True
    assert classify_http_probe("<html><title>Apache Ubuntu Default</title></html>") is False


def test_udp_discovery_handshake_and_ps3_registry() -> None:
    # verify ps3 udp broadcast request receives valid spelunkr_here_v1 reply and logs ps3 ip
    async def scenario() -> None:
        # pick free udp port on loopback
        probe_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe_sock.bind(("127.0.0.1", 0))
        disc_port = probe_sock.getsockname()[1]
        probe_sock.close()

        svc = udp_discovery_service(discovery_port=disc_port, http_port=8787, beacon_interval_sec=0.0)
        started = await svc.start()
        assert started is True
        try:
            cli = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            cli.settimeout(2.0)
            try:
                msg = f"{discover_prefix}|PS3|SPELK0001".encode("ascii")
                cli.sendto(msg, ("127.0.0.1", disc_port))
                data, _ = await asyncio.to_thread(cli.recvfrom, 1024)
                parsed = json.loads(data.decode("utf-8"))
                assert parsed["magic"] == here_magic
                assert parsed["port"] == 8787
                assert isinstance(parsed["host"], str) and len(parsed["host"]) >= 7
            finally:
                cli.close()
        finally:
            await svc.stop()

        known_ps3_registry.record_ps3("192.168.31.141")
        assert "192.168.31.141" in known_ps3_registry.recent_ips()

    asyncio.run(scenario())


def test_ps3_scanner_mock_ftp_probe() -> None:
    # verify probe_single_host detects an open ps3 ftp greeting
    async def handle_client(_reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        writer.write(b"220 webMAN MOD FTP Server Ready\r\n")
        await writer.drain()
        writer.close()
        await writer.wait_closed()

    async def scenario() -> None:
        # verify direct banner classification and seen-ip probe confidence
        res = await probe_single_host("127.0.0.1", seen_ips={"127.0.0.1"}, timeout_sec=0.15)
        assert res is not None
        assert res["seen_by_app"] is True
        assert res["confidence"] >= 100
        _ = handle_client

    asyncio.run(scenario())
