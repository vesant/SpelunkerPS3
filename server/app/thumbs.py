"""thumbnail downloader, resizer, and disk cache optimized for ps3 memory limits."""

import io
import re
from typing import Optional
import httpx
from PIL import Image, ImageOps

from app.cards import render_thumb_fallback_jpeg
from app.config import settings
from app.scheduler import archive_thumb_url
from app.spelunkr_client import channel_record


_safe_cache_key_re = re.compile(r"[^A-Za-z0-9._-]+")


def _cache_filename(key: str, width: int, height: int) -> str:
    cleaned = _safe_cache_key_re.sub("_", key)[:96]
    return f"{cleaned}_{width}x{height}.jpg"


async def get_channel_thumbnail_jpeg(channel: channel_record, width: int = 160, height: int = 90) -> bytes:
    # return cached or freshly resized baseline jpeg thumbnail with pillow fallback
    width = max(64, min(640, int(width)))
    height = max(36, min(360, int(height)))
    settings.ensure_dirs()

    prog_id: Optional[str] = None
    prog_title = channel.name
    if channel.schedule is not None:
        airing = channel.schedule.airing_at()
        prog_title = airing.title
        if airing.program and airing.program.get("id"):
            prog_id = str(airing.program["id"])
        elif airing.advertisement and airing.advertisement.get("tape"):
            prog_id = str(airing.advertisement["tape"])
        else:
            upcoming = channel.schedule.upcoming_at(count=1)
            if upcoming and upcoming[0].program and upcoming[0].program.get("id"):
                prog_id = str(upcoming[0].program["id"])

    if prog_id:
        cache_file = settings.thumbs_dir / _cache_filename(prog_id, width, height)
        if cache_file.is_file():
            try:
                return cache_file.read_bytes()
            except OSError:
                pass

        remote_url = archive_thumb_url(prog_id)
        if remote_url:
            try:
                async with httpx.AsyncClient(follow_redirects=True, timeout=6.0) as client:
                    resp = await client.get(remote_url, headers={"User-Agent": "SpelunkrPS3Server/1.0"})
                    if 200 <= resp.status_code < 300 and resp.content:
                        src = Image.open(io.BytesIO(resp.content)).convert("RGB")
                        fitted = ImageOps.fit(src, (width, height), method=Image.Resampling.BILINEAR)
                        out = io.BytesIO()
                        fitted.save(
                            out,
                            format="JPEG",
                            quality=76,
                            optimize=False,
                            progressive=False,
                            subsampling=2,
                        )
                        jpeg_bytes = out.getvalue()
                        try:
                            cache_file.write_bytes(jpeg_bytes)
                        except OSError:
                            pass
                        return jpeg_bytes
            except Exception:
                pass

    return render_thumb_fallback_jpeg(
        width=width,
        height=height,
        channel_number=channel.number,
        channel_name=channel.name,
        program_title=prog_title,
        accent_hex=channel.color,
    )
