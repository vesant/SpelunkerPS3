"""fastapi application serving normalized spelunkr guide, thumbnails, spkf stream, and ps3 discovery."""

import asyncio
from contextlib import asynccontextmanager
import time
from typing import Any, AsyncIterator, Optional
from pathlib import Path
import re
from fastapi import FastAPI, HTTPException, Query, Request, Response
from fastapi.responses import FileResponse, StreamingResponse

from app.config import settings
from app.discovery import known_ps3_registry, udp_discovery_service
from app.platform_utils import detect_lan_ipv4, get_os_label, resolve_ffmpeg_binary
from app.ps3_scanner import discover_ps3_consoles
from app.scheduler import airing_result
from app.spelunkr_client import catalog_service, channel_record
from app.streamer import ffmpeg_tracker, stream_channel_spkf
from app.thumbs import get_channel_thumbnail_jpeg


def _record_client_if_ps3(request: Request) -> None:
    ua = (request.headers.get("user-agent") or "").lower()
    if ("spelunkrps3" in ua or "ps3" in ua or "playstation" in ua) and request.client:
        known_ps3_registry.record_ps3(request.client.host)


def _serialize_now_block(airing: airing_result) -> dict[str, Any]:
    start_ep = int(round(airing.start_ms / 1000.0))
    end_ep = int(round(airing.end_ms / 1000.0))
    dur_ep = max(1, end_ep - start_ep)
    elap_ep = max(0, min(dur_ep, int(round(airing.offset_sec))))
    return {
        "title": airing.title,
        "description": airing.description,
        "start_epoch": start_ep,
        "end_epoch": end_ep,
        "duration_sec": dur_ep,
        "elapsed_sec": elap_ep,
        "progress": round(airing.progress, 4),
        "kind": airing.api_kind,
    }


def _serialize_next_block(airing: Optional[airing_result], fallback_name: str) -> dict[str, Any]:
    if airing is None:
        now_ep = int(time.time())
        return {
            "title": fallback_name,
            "description": "",
            "start_epoch": now_ep,
            "end_epoch": now_ep + 1800,
        }
    return {
        "title": airing.title,
        "description": airing.description,
        "start_epoch": int(round(airing.start_ms / 1000.0)),
        "end_epoch": int(round(airing.end_ms / 1000.0)),
    }


async def _warm_catalog_and_schedules() -> None:
    snap = await catalog_service.get_catalog(force_refresh=False)
    now_ms = int(round(time.time() * 1000.0))

    def _warm_all() -> None:
        for ch in snap.channels:
            if ch.schedule is not None:
                ch.schedule.airing_at(now_ms)
                ch.schedule.upcoming_at(now_ms, count=1)

    await asyncio.to_thread(_warm_all)


@asynccontextmanager
async def _app_lifespan(_app: FastAPI) -> AsyncIterator[None]:
    settings.ensure_dirs()
    discovery = udp_discovery_service(
        discovery_port=settings.discovery_port,
        http_port=settings.port,
    )
    await discovery.start()
    warm_task = asyncio.create_task(_warm_catalog_and_schedules())
    try:
        yield
    finally:
        if not warm_task.done():
            warm_task.cancel()
        await discovery.stop()
        ffmpeg_tracker.stop_all()


app = FastAPI(
    title="spelunkr ps3 local server",
    version="1.0.0",
    lifespan=_app_lifespan,
)


@app.get("/api/health")
async def api_health(request: Request) -> dict[str, Any]:
    _record_client_if_ps3(request)
    snap = await catalog_service.get_catalog(force_refresh=False)
    peer_ip = request.client.host if request.client else None
    return {
        "ok": True,
        "os": get_os_label(),
        "server_lan_ip": detect_lan_ipv4(peer_ip=peer_ip),
        "server_port": settings.port,
        "server_time_epoch": int(time.time()),
        "channels_count": len(snap.channels),
        "using_backup_catalog": snap.using_backup_catalog,
        "ffmpeg_available": resolve_ffmpeg_binary(settings.ffmpeg_path) is not None,
        "active_streams": ffmpeg_tracker.active_count(),
        "known_ps3_ips": known_ps3_registry.recent_ips(),
        "last_refresh_epoch": catalog_service.last_refresh_epoch,
        "last_error": catalog_service.last_error,
    }


@app.get("/api/ps3/discover")
async def api_ps3_discover() -> dict[str, Any]:
    return await discover_ps3_consoles()


@app.get("/api/catalog")
async def api_catalog(
    request: Request,
    refresh: int = Query(default=0, ge=0, le=1),
    q: str = Query(default=""),
    category: str = Query(default=""),
) -> dict[str, Any]:
    _record_client_if_ps3(request)
    snap = await catalog_service.get_catalog(force_refresh=(refresh == 1))
    now_ms = int(round(time.time() * 1000.0))
    now_epoch = int(now_ms // 1000)

    q_norm = q.strip().lower()
    cat_norm = category.strip().lower()

    def _build_catalog_items() -> list[dict[str, Any]]:
        out: list[dict[str, Any]] = []
        for ch in snap.channels:
            if ch.schedule is None:
                continue
            if cat_norm and cat_norm not in ("all", "todos") and ch.category.lower() != cat_norm:
                continue

            cur_airing = ch.schedule.airing_at(now_ms)
            upcoming = ch.schedule.upcoming_at(now_ms, count=1)
            nxt_airing = upcoming[0] if upcoming else None

            if q_norm:
                haystack = " ".join(
                    [
                        str(ch.number),
                        ch.name,
                        ch.description,
                        ch.category,
                        cur_airing.title,
                        cur_airing.description,
                        nxt_airing.title if nxt_airing else "",
                    ]
                ).lower()
                if q_norm not in haystack:
                    continue

            out.append(
                {
                    "id": ch.channel_id,
                    "number": ch.number,
                    "name": ch.name,
                    "category": ch.category,
                    "color": ch.color,
                    "viewer_count": ch.viewer_count,
                    "now": _serialize_now_block(cur_airing),
                    "next": _serialize_next_block(nxt_airing, ch.name),
                    "thumb_url": f"/api/channels/{ch.channel_id}/thumb",
                }
            )
        return out

    items_out = await asyncio.to_thread(_build_catalog_items)

    return {
        "server_time_epoch": now_epoch,
        "using_backup_catalog": snap.using_backup_catalog,
        "categories": snap.categories,
        "channels": items_out,
    }


async def _find_channel_or_404(channel_id: str) -> channel_record:
    snap = await catalog_service.get_catalog(force_refresh=False)
    ch = snap.by_id.get(channel_id)
    if ch is None:
        # also allow lookup by numeric dial number string
        if channel_id.isdigit():
            dial = int(channel_id)
            ch = next((item for item in snap.channels if item.number == dial), None)
    if ch is None or ch.schedule is None:
        raise HTTPException(status_code=404, detail=f"channel not found: {channel_id}")
    return ch


@app.get("/api/channels/{channel_id}/now")
async def api_channel_now(channel_id: str, request: Request) -> dict[str, Any]:
    _record_client_if_ps3(request)
    ch = await _find_channel_or_404(channel_id)
    assert ch.schedule is not None
    now_ms = int(round(time.time() * 1000.0))
    cur = ch.schedule.airing_at(now_ms)
    upcoming_list = ch.schedule.upcoming_at(now_ms, count=6)
    nxt = upcoming_list[0] if upcoming_list else None

    overlay_info: Optional[dict[str, Any]] = None
    if cur.has_audio_overlay and cur.audio is not None:
        overlay_info = {
            "active": True,
            "title": cur.audio.title,
            "artist": cur.audio.artist,
            "offset_sec": round(cur.audio.offset, 2),
        }

    return {
        "id": ch.channel_id,
        "number": ch.number,
        "name": ch.name,
        "category": ch.category,
        "description": ch.description,
        "server_time_epoch": int(now_ms // 1000),
        "now": _serialize_now_block(cur),
        "next": _serialize_next_block(nxt, ch.name),
        "upcoming": [_serialize_next_block(u, ch.name) for u in upcoming_list],
        "has_audio_overlay": cur.has_audio_overlay,
        "audio_overlay": overlay_info,
        "error": None if (cur.media_url or cur.internal_kind in ("bump", "up_next")) else "media url missing",
    }


@app.get("/api/channels/{channel_id}/thumb")
async def api_channel_thumb(
    channel_id: str,
    request: Request,
    w: int = Query(default=160, ge=64, le=640),
    h: int = Query(default=90, ge=36, le=360),
) -> Response:
    _record_client_if_ps3(request)
    ch = await _find_channel_or_404(channel_id)
    jpeg = await get_channel_thumbnail_jpeg(ch, width=w, height=h)
    return Response(
        content=jpeg,
        media_type="image/jpeg",
        headers={"Cache-Control": "public, max-age=120"},
    )


@app.get("/api/channels/{channel_id}/stream")
async def api_channel_stream(
    channel_id: str,
    request: Request,
    start: str = Query(default="live"),
    w: int = Query(default=settings.default_video_w, ge=160, le=1280),
    h: int = Query(default=settings.default_video_h, ge=120, le=720),
    fps: int = Query(default=settings.default_video_fps, ge=10, le=60),
    q: int = Query(default=settings.default_video_q, ge=2, le=20),
    max_blocks: int = Query(default=0, ge=0, le=10),
) -> StreamingResponse:
    _ = start
    _record_client_if_ps3(request)
    ch = await _find_channel_or_404(channel_id)
    generator = stream_channel_spkf(
        channel=ch,
        width=w,
        height=h,
        fps=fps,
        quality=q,
        max_blocks=max_blocks,
    )
    return StreamingResponse(
        generator,
        media_type="application/octet-stream",
        headers={
            "Cache-Control": "no-store, no-cache, must-revalidate",
            "Pragma": "no-cache",
            "Connection": "close",
        },
    )


def _read_app_version_string() -> str:
    state_h = Path(__file__).resolve().parent.parent.parent / "ps3" / "source" / "core" / "state.h"
    if state_h.is_file():
        try:
            txt = state_h.read_text(encoding="ascii", errors="ignore")
            m = re.search(r'#define\s+SPELUNKR_APP_VERSION\s+"([^"]+)"', txt)
            if m:
                return m.group(1)
        except OSError:
            pass
    return "0.00"


@app.get("/api/app/version")
async def api_app_version() -> dict[str, Any]:
    dist_dir = Path(__file__).resolve().parent.parent.parent / "dist"
    eboot_path = dist_dir / "EBOOT.BIN"
    pkg_path = dist_dir / "spelunkr_ps3.pkg"
    return {
        "version": _read_app_version_string(),
        "eboot_available": eboot_path.is_file(),
        "eboot_size": eboot_path.stat().st_size if eboot_path.is_file() else 0,
        "pkg_available": pkg_path.is_file(),
        "pkg_size": pkg_path.stat().st_size if pkg_path.is_file() else 0,
    }


@app.get("/api/app/eboot")
async def api_app_eboot() -> FileResponse:
    eboot_path = Path(__file__).resolve().parent.parent.parent / "dist" / "EBOOT.BIN"
    if not eboot_path.is_file():
        raise HTTPException(status_code=404, detail="dist/EBOOT.BIN not found")
    return FileResponse(
        path=str(eboot_path),
        media_type="application/octet-stream",
        filename="EBOOT.BIN",
    )


@app.get("/api/app/pkg")
async def api_app_pkg() -> FileResponse:
    pkg_path = Path(__file__).resolve().parent.parent.parent / "dist" / "spelunkr_ps3.pkg"
    if not pkg_path.is_file():
        raise HTTPException(status_code=404, detail="dist/spelunkr_ps3.pkg not found")
    return FileResponse(
        path=str(pkg_path),
        media_type="application/octet-stream",
        filename="spelunkr_ps3.pkg",
    )
