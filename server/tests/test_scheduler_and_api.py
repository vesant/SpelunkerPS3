"""unit and integration tests for spelunkr scheduler, platform helpers, and fastapi routes."""

from pathlib import Path
import subprocess
import sys
import time
from typing import Any
from fastapi.testclient import TestClient
import pytest

from app.main import app
from app.platform_utils import (
    detect_lan_ipv4,
    load_font,
    popen_process_group_kwargs,
    resolve_ffmpeg_binary,
    terminate_process_safely,
)
from app.scheduler import (
    archive_media_url,
    archive_page_url,
    archive_thumb_url,
    channel_schedule,
)
from app.spelunkr_client import (
    catalog_service,
    catalog_snapshot,
    channel_record,
    validate_relative_resource_path,
)


def _sample_schedule_with_breaks() -> channel_schedule:
    epoch_ms = 1_795_305_600_000
    pointer = {
        "v": 1,
        "manifest": "manifests/test-ch/v1.json",
        "epochMs": epoch_ms,
        "effectiveAtMs": epoch_ms,
        "startIndex": 0,
    }
    manifest: dict[str, Any] = {
        "engine": 5,
        "channel": "test-ch",
        "version": 1,
        "items": [
            {
                "id": "item_one",
                "title": "First Feature",
                "duration": 100,
                "file": "first.mp4",
                "inS": 12,
                "year": "1984",
            },
            {
                "id": "item_two",
                "title": "Second Feature",
                "duration": 120,
                "file": "second.mp4",
                "year": "1986",
            },
        ],
        "bumps": [
            {"id": "cb1", "slides": [{"text": "You are watching Test Channel"}]},
        ],
        "audio": [
            {"filename": "theme.mp3", "title": "Theme", "artist": "Synth"},
        ],
        "platform": "platform/p1.json",
    }
    platform = {
        "bumps": [
            {"id": "pb1", "slides": [{"text": "Spelunkr TV"}]},
        ]
    }
    return channel_schedule(
        channel_id="test-ch",
        versions=[(pointer, manifest, platform, {0: "First synopsis", 1: "Second synopsis"})],
        channel_desc="Retro test feed",
    )


def test_archive_url_encoding() -> None:
    # verify special characters and inner slashes encode identically to spelunkrcore
    media = archive_media_url("tape #one", "folder/a & b?.mp4")
    page = archive_page_url("tape #one")
    thumb = archive_thumb_url("tape #one")
    assert media == "https://archive.org/download/tape%20%23one/folder%2Fa%20%26%20b%3F.mp4"
    assert page == "https://archive.org/details/tape%20%23one"
    assert thumb == "https://archive.org/services/img/tape%20%23one"


def test_scheduler_trimmed_offset_and_station_break() -> None:
    # verify trimmed media offset, station break insertion, and upcoming filtering
    sched = _sample_schedule_with_breaks()
    epoch_ms = 1_795_305_600_000

    cur = sched.airing_at(epoch_ms + 25_000)
    assert cur.internal_kind == "video"
    assert cur.api_kind == "program"
    assert cur.title == "First Feature"
    assert cur.description == "First synopsis"
    assert abs(cur.offset_sec - 25.0) < 1e-6
    assert abs(cur.media_offset_sec - 37.0) < 1e-6
    assert abs(cur.progress - 0.25) < 1e-4

    # right after 100s item_one finishes, a station break begins
    brk = sched.airing_at(epoch_ms + 101_000)
    assert brk.internal_kind == "bump"
    assert brk.api_kind == "break"
    assert brk.current_slide is None

    # at 100s + 4.0s (past 3.5s intro black gap), first slide and bumper audio are active
    brk_mid = sched.airing_at(epoch_ms + 104_000)
    assert brk_mid.internal_kind == "bump"
    assert brk_mid.current_slide == "You are watching Test Channel"
    assert brk_mid.audio is not None
    assert brk_mid.audio.url.endswith("theme.mp3")

    # upcoming excludes current program and station break interstitials
    upcoming = sched.upcoming_at(epoch_ms + 25_000, count=2)
    assert len(upcoming) == 2
    assert upcoming[0].title == "Second Feature"
    assert all(u.internal_kind == "video" for u in upcoming)


def test_scheduler_rejects_zero_duration() -> None:
    # ensure invalid zero-duration manifest item raises valueerror instead of looping
    pointer = {"v": 1, "manifest": "manifests/bad/v1.json", "epochMs": 1000, "effectiveAtMs": 1000}
    bad_manifest = {
        "engine": 5,
        "channel": "bad",
        "version": 1,
        "items": [{"id": "broken", "title": "Broken", "duration": 0}],
    }
    with pytest.raises(ValueError):
        channel_schedule("bad", [(pointer, bad_manifest, None, {})])


def test_relative_path_validation() -> None:
    assert validate_relative_resource_path("manifests/holiday-spirit/v45.json") is True
    assert validate_relative_resource_path("/etc/passwd") is False
    assert validate_relative_resource_path("../secret.json") is False
    assert validate_relative_resource_path("") is False


def test_platform_utils_font_ffmpeg_and_process_stop() -> None:
    # verify portable font loader, lan ip helper, and safe child termination
    font_obj = load_font(18, configured_path=str(Path("nonexistent_font_12345.ttf")))
    assert font_obj is not None

    lan_ip = detect_lan_ipv4()
    assert isinstance(lan_ip, str) and len(lan_ip) >= 7

    ff = resolve_ffmpeg_binary()
    assert ff is None or Path(ff).is_file()

    sleeper = subprocess.Popen(
        [sys.executable, "-c", "import time; time.sleep(30)"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        **popen_process_group_kwargs(),
    )
    t0 = time.monotonic()
    terminate_process_safely(sleeper, timeout_sec=1.0)
    elapsed = time.monotonic() - t0
    assert sleeper.poll() is not None
    assert elapsed < 4.0


def test_api_health_and_catalog_endpoints(monkeypatch: pytest.MonkeyPatch) -> None:
    # verify /api/health, /api/catalog, /api/channels/{id}/now, and /api/channels/{id}/thumb
    sched = _sample_schedule_with_breaks()
    rec = channel_record(
        channel_id="test-ch",
        number=7,
        name="TEST RETRO",
        description="Retro test feed",
        category="Rewind",
        family="rewind",
        color="#3388DD",
        coming_soon=False,
        audio_overlay=False,
        viewer_count=None,
        schedule=sched,
    )
    fake_snap = catalog_snapshot(
        channels=[rec],
        by_id={"test-ch": rec},
        categories=["Rewind"],
        using_backup_catalog=False,
        audio_base="https://audio.spelunkr.tv/bumps/",
        generated_at="2026-12-26T00:00:00Z",
        fetched_epoch=int(time.time()),
    )

    async def fake_get_catalog(force_refresh: bool = False) -> catalog_snapshot:
        _ = force_refresh
        return fake_snap

    monkeypatch.setattr(catalog_service, "get_catalog", fake_get_catalog)

    with TestClient(app) as client:
        r_health = client.get("/api/health", headers={"User-Agent": "SpelunkrPS3/1.0"})
        assert r_health.status_code == 200
        h_json = r_health.json()
        assert h_json["ok"] is True
        assert h_json["channels_count"] == 1
        assert h_json["os"] in ("windows", "linux", "macos")

        r_cat = client.get("/api/catalog")
        assert r_cat.status_code == 200
        c_json = r_cat.json()
        assert len(c_json["channels"]) == 1
        ch0 = c_json["channels"][0]
        assert ch0["id"] == "test-ch"
        assert ch0["number"] == 7
        assert ch0["thumb_url"] == "/api/channels/test-ch/thumb"
        assert "title" in ch0["now"]

        r_filtered = client.get("/api/catalog?q=nonexistent_xyz")
        assert r_filtered.status_code == 200
        assert r_filtered.json()["channels"] == []

        r_now = client.get("/api/channels/test-ch/now")
        assert r_now.status_code == 200
        assert r_now.json()["id"] == "test-ch"

        r_thumb = client.get("/api/channels/test-ch/thumb?w=160&h=90")
        assert r_thumb.status_code == 200
        assert r_thumb.headers["content-type"].startswith("image/jpeg")
        assert r_thumb.content[:2] == b"\xff\xd8"
