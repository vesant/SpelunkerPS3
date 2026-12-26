"""async client for spelunkr broadcast catalog with 15-minute memory cache and snapshot fallback."""

import asyncio
from dataclasses import dataclass
import json
import re
import time
from typing import Any, Optional
import httpx

from app.config import settings
from app.scheduler import channel_schedule, default_audio_base, map_channel_category


live_base_url = "https://data.spelunkr.tv/"
snapshot_base_url = "https://spelunkr.tv/broadcast/"
_valid_rel_path_re = re.compile(r"^[A-Za-z0-9._/-]+$")


def validate_relative_resource_path(path: str) -> bool:
    # reject absolute, traversal, or malformed broadcast resource paths
    if not path or path.startswith("/") or ".." in path:
        return False
    return bool(_valid_rel_path_re.match(path))


@dataclass
class channel_record:
    """normalized channel metadata paired with its compiled deterministic schedule."""

    channel_id: str
    number: int
    name: str
    description: str
    category: str
    family: str
    color: str
    coming_soon: bool
    audio_overlay: bool
    viewer_count: Optional[int]
    schedule: Optional[channel_schedule]


@dataclass
class catalog_snapshot:
    """cached broadcast catalog state."""

    channels: list[channel_record]
    by_id: dict[str, channel_record]
    categories: list[str]
    using_backup_catalog: bool
    audio_base: str
    generated_at: str
    fetched_epoch: int


def _build_emergency_offline_catalog() -> catalog_snapshot:
    # minimal emergency fallback used only when both upstream hosts are unreachable on cold boot
    epoch_ms = 1767225600000
    pointer = {
        "v": 1,
        "manifest": "manifests/offline-fallback/v1.json",
        "epochMs": epoch_ms,
        "effectiveAtMs": epoch_ms,
        "startIndex": 0,
    }
    manifest = {
        "engine": 5,
        "channel": "offline-fallback",
        "version": 1,
        "items": [
            {
                "id": "Night.Of.The.Living.Dead_1080p",
                "file": "NightOfTheLivingDead_512kb.mp4",
                "title": "Night of the Living Dead (Offline Emergency Feed)",
                "duration": 5743,
                "year": "1968",
            }
        ],
    }
    sched = channel_schedule(
        channel_id="offline-fallback",
        versions=[(pointer, manifest, None, {0: "Emergency fallback feed while spelunkr.tv is unreachable."})],
        channel_desc="Emergency fallback channel",
        audio_base=default_audio_base,
    )
    rec = channel_record(
        channel_id="offline-fallback",
        number=1,
        name="SPELUNKR BACKUP",
        description="Emergency fallback channel while upstream catalog is offline.",
        category="Movies",
        family="film",
        color="#CC5500",
        coming_soon=False,
        audio_overlay=False,
        viewer_count=None,
        schedule=sched,
    )
    return catalog_snapshot(
        channels=[rec],
        by_id={rec.channel_id: rec},
        categories=["Movies"],
        using_backup_catalog=True,
        audio_base=default_audio_base,
        generated_at="",
        fetched_epoch=int(time.time()),
    )


class spelunkr_catalog_service:
    """fetches, validates, and caches spelunkr lineup and channel manifests."""

    def __init__(self) -> None:
        self._snapshot: Optional[catalog_snapshot] = None
        self._resource_cache: dict[str, tuple[Any, bool]] = {}
        self._lock = asyncio.Lock()
        self.last_error: Optional[str] = None
        self.last_refresh_epoch: Optional[int] = None

    async def _fetch_json(
        self,
        client: httpx.AsyncClient,
        rel_path: str,
        prefer_snapshot: bool = False,
        use_cache: bool = True,
    ) -> tuple[Any, bool]:
        if not validate_relative_resource_path(rel_path):
            raise ValueError(f"invalid relative path: {rel_path}")
        if use_cache and rel_path in self._resource_cache:
            return self._resource_cache[rel_path]

        bases = (
            [(snapshot_base_url, True), (live_base_url, False)]
            if prefer_snapshot
            else [(live_base_url, False), (snapshot_base_url, True)]
        )
        headers = {
            "Accept": "application/json",
            "User-Agent": "SpelunkrPS3Server/1.0",
        }
        last_exc: Optional[Exception] = None
        for base_url, is_backup in bases:
            timeout = 15.0 if is_backup else 4.0
            target = f"{base_url}{rel_path}"
            try:
                resp = await client.get(target, headers=headers, timeout=timeout)
                if resp.status_code < 200 or resp.status_code >= 300:
                    raise RuntimeError(f"http {resp.status_code} from {target}")
                body_text = resp.text.lstrip()
                if not body_text or body_text.startswith("<"):
                    raise RuntimeError(f"html challenge or non-json payload from {target}")
                parsed = json.loads(body_text)
                if use_cache:
                    self._resource_cache[rel_path] = (parsed, is_backup)
                return parsed, is_backup
            except asyncio.CancelledError:
                raise
            except Exception as exc:
                last_exc = exc

        raise RuntimeError(f"failed to load {rel_path}: {last_exc}")

    async def get_catalog(self, force_refresh: bool = False) -> catalog_snapshot:
        now_epoch = int(time.time())
        current = self._snapshot
        if (
            not force_refresh
            and current is not None
            and (now_epoch - current.fetched_epoch) < settings.catalog_cache_ttl_sec
        ):
            return current

        async with self._lock:
            now_epoch = int(time.time())
            current = self._snapshot
            if (
                not force_refresh
                and current is not None
                and (now_epoch - current.fetched_epoch) < settings.catalog_cache_ttl_sec
            ):
                return current
            return await self._reload_locked()

    async def _reload_locked(self) -> catalog_snapshot:
        try:
            async with httpx.AsyncClient(follow_redirects=True) as client:
                lineup_data, used_backup = await self._fetch_json(
                    client, "lineup.json", prefer_snapshot=False, use_cache=False
                )
                engine = int(lineup_data.get("engine") or 0)
                if engine < 1 or engine > 5:
                    raise RuntimeError(f"unsupported lineup engine: {engine}")

                raw_audio_base = str(lineup_data.get("audioBase") or "").strip()
                audio_base = raw_audio_base if raw_audio_base.startswith("https://") else default_audio_base

                raw_channels = [
                    ch
                    for ch in (lineup_data.get("channels") or [])
                    if ch.get("debugOnly") is not True and bool(ch.get("versions"))
                ]
                raw_channels.sort(key=lambda c: (int(c.get("dial") or 0), str(c.get("id") or "")))
                if not raw_channels:
                    raise RuntimeError("lineup returned zero playable channels")

                sem = asyncio.Semaphore(8)

                existing_by_id = self._snapshot.by_id if self._snapshot is not None else {}

                async def build_channel(ch_obj: dict[str, Any]) -> Optional[channel_record]:
                    ch_id = str(ch_obj.get("id") or "").strip()
                    if not ch_id:
                        return None
                    coming_soon = bool(ch_obj.get("comingSoon") is True)
                    ch_desc = str(ch_obj.get("description") or "").strip()
                    ch_family = str(ch_obj.get("family") or "").strip()
                    viewer_raw = ch_obj.get("viewer_count", ch_obj.get("viewerCount"))
                    viewer_count = int(viewer_raw) if isinstance(viewer_raw, (int, float)) else None

                    if coming_soon:
                        return channel_record(
                            channel_id=ch_id,
                            number=int(ch_obj.get("dial") or 0),
                            name=str(ch_obj.get("name") or ch_id),
                            description=ch_desc,
                            category=map_channel_category(ch_family),
                            family=ch_family,
                            color=str(ch_obj.get("color") or "#4488CC"),
                            coming_soon=True,
                            audio_overlay=bool(ch_obj.get("audioOverlay") is True),
                            viewer_count=viewer_count,
                            schedule=None,
                        )

                    # reuse existing warmed schedule when channel version pointers are unchanged
                    prev_rec = existing_by_id.get(ch_id)
                    raw_versions = ch_obj.get("versions") or []
                    if prev_rec is not None and prev_rec.schedule is not None:
                        prev_sig = [
                            (
                                int(st.pointer.get("v") or 0),
                                str(st.pointer.get("manifest") or ""),
                                int(st.pointer.get("epochMs") or 0),
                                int(st.pointer.get("effectiveAtMs") or 0),
                                int(st.pointer.get("startIndex") or 0),
                            )
                            for st in prev_rec.schedule._states
                        ]
                        new_sig = sorted(
                            [
                                (
                                    int(p.get("v") or 0),
                                    str(p.get("manifest") or ""),
                                    int(p.get("epochMs") or 0),
                                    int(p.get("effectiveAtMs") or 0),
                                    int(p.get("startIndex") or 0),
                                )
                                for p in raw_versions
                            ],
                            key=lambda t: t[0],
                        )
                        if prev_sig == new_sig:
                            return channel_record(
                                channel_id=ch_id,
                                number=int(ch_obj.get("dial") or 0),
                                name=str(ch_obj.get("name") or ch_id),
                                description=ch_desc,
                                category=map_channel_category(ch_family),
                                family=ch_family,
                                color=str(ch_obj.get("color") or "#4488CC"),
                                coming_soon=False,
                                audio_overlay=prev_rec.audio_overlay,
                                viewer_count=viewer_count,
                                schedule=prev_rec.schedule,
                            )

                    async with sem:
                        version_tuples: list[
                            tuple[dict[str, Any], dict[str, Any], Optional[dict[str, Any]], dict[int, str]]
                        ] = []
                        is_overlay = bool(ch_obj.get("audioOverlay") is True)
                        for ptr in ch_obj.get("versions") or []:
                            man_path = str(ptr.get("manifest") or "")
                            man_data, _ = await self._fetch_json(
                                client, man_path, prefer_snapshot=used_backup, use_cache=True
                            )
                            if man_data.get("audioOverlay") is True:
                                is_overlay = True
                            plat_data: Optional[dict[str, Any]] = None
                            if man_data.get("platform"):
                                plat_data, _ = await self._fetch_json(
                                    client, str(man_data["platform"]), prefer_snapshot=used_backup, use_cache=True
                                )
                            det_map: dict[int, str] = {}
                            det_path = ptr.get("details")
                            if det_path:
                                try:
                                    det_json, _ = await self._fetch_json(
                                        client, str(det_path), prefer_snapshot=used_backup, use_cache=True
                                    )
                                    det_items = det_json.get("items") or []
                                    if isinstance(det_items, list):
                                        for idx_d, d_obj in enumerate(det_items):
                                            if isinstance(d_obj, dict) and d_obj.get("description"):
                                                det_map[idx_d] = str(d_obj["description"]).strip()
                                except Exception:
                                    pass
                            version_tuples.append((ptr, man_data, plat_data, det_map))

                        sched = channel_schedule(
                            channel_id=ch_id,
                            versions=version_tuples,
                            channel_desc=ch_desc,
                            audio_base=audio_base,
                        )
                        return channel_record(
                            channel_id=ch_id,
                            number=int(ch_obj.get("dial") or 0),
                            name=str(ch_obj.get("name") or ch_id),
                            description=ch_desc,
                            category=map_channel_category(ch_family),
                            family=ch_family,
                            color=str(ch_obj.get("color") or "#4488CC"),
                            coming_soon=False,
                            audio_overlay=is_overlay,
                            viewer_count=viewer_count,
                            schedule=sched,
                        )

                results = await asyncio.gather(*(build_channel(c) for c in raw_channels), return_exceptions=True)
                valid_channels: list[channel_record] = []
                for res in results:
                    if isinstance(res, channel_record) and res.schedule is not None:
                        valid_channels.append(res)

                if not valid_channels:
                    raise RuntimeError("all channel manifest loads failed")

                valid_channels.sort(key=lambda c: (c.number, c.channel_id))
                cats_seen: list[str] = []
                for ch in valid_channels:
                    if ch.category not in cats_seen:
                        cats_seen.append(ch.category)

                now_ep = int(time.time())
                snap = catalog_snapshot(
                    channels=valid_channels,
                    by_id={c.channel_id: c for c in valid_channels},
                    categories=cats_seen,
                    using_backup_catalog=used_backup,
                    audio_base=audio_base,
                    generated_at=str(lineup_data.get("generatedAt") or ""),
                    fetched_epoch=now_ep,
                )
                self._snapshot = snap
                self.last_refresh_epoch = now_ep
                self.last_error = None
                return snap
        except Exception as exc:
            self.last_error = str(exc)
            if self._snapshot is not None:
                return self._snapshot
            fallback = _build_emergency_offline_catalog()
            self._snapshot = fallback
            self.last_refresh_epoch = fallback.fetched_epoch
            return fallback


catalog_service = spelunkr_catalog_service()
