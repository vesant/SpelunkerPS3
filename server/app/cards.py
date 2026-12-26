"""pillow renderer for retro cable-tv station break, up-next, thumbnail, and error cards."""

import io
from typing import Optional
from PIL import Image, ImageDraw

from app.config import settings
from app.platform_utils import load_font


def _parse_hex_color(hex_text: str, fallback: tuple[int, int, int] = (40, 110, 180)) -> tuple[int, int, int]:
    clean = (hex_text or "").strip().lstrip("#")
    if len(clean) == 6:
        try:
            return (int(clean[0:2], 16), int(clean[2:4], 16), int(clean[4:6], 16))
        except ValueError:
            pass
    return fallback


def _wrap_lines(draw: ImageDraw.ImageDraw, text: str, font: object, max_width: int, max_lines: int = 4) -> list[str]:
    words = (text or "").replace("\r", " ").replace("\n", " ").split()
    if not words:
        return []
    lines: list[str] = []
    current = words[0]
    for word in words[1:]:
        trial = f"{current} {word}"
        bbox = draw.textbbox((0, 0), trial, font=font)  # type: ignore[arg-type]
        if (bbox[2] - bbox[0]) <= max_width:
            current = trial
        else:
            lines.append(current)
            current = word
            if len(lines) >= max_lines - 1:
                break
    lines.append(current)
    return lines[:max_lines]


def _encode_baseline_jpeg(img: Image.Image, quality: int = 82) -> bytes:
    buf = io.BytesIO()
    rgb = img.convert("RGB")
    rgb.save(buf, format="JPEG", quality=quality, optimize=False, progressive=False, subsampling=2)
    return buf.getvalue()


def render_station_card_jpeg(
    width: int,
    height: int,
    channel_number: int,
    channel_name: str,
    accent_hex: str,
    heading: str,
    body_text: Optional[str],
    footer_text: str = "SPELUNKR TV",
) -> bytes:
    # render baseline yuvj420p jpeg broadcast card without requiring ffmpeg fontconfig
    accent = _parse_hex_color(accent_hex)
    if body_text is None:
        # black carrier gap around station-break slides matching spelunkr broadcast timing
        blank = Image.new("RGB", (width, height), (8, 10, 14))
        draw_b = ImageDraw.Draw(blank)
        draw_b.rectangle([0, height - 4, width, height], fill=(accent[0] // 3, accent[1] // 3, accent[2] // 3))
        return _encode_baseline_jpeg(blank, quality=80)

    img = Image.new("RGB", (width, height), (14, 18, 26))
    draw = ImageDraw.Draw(img)

    # subtle crt scanline bands and top/bottom broadcast framing bars
    for y_pos in range(0, height, 6):
        draw.line([(0, y_pos), (width, y_pos)], fill=(19, 24, 34), width=1)

    pad_x = max(24, width // 14)
    pad_y = max(20, height // 12)
    draw.rectangle([pad_x, pad_y, width - pad_x, pad_y + 6], fill=accent)
    draw.rectangle([pad_x, height - pad_y - 4, width - pad_x, height - pad_y], fill=accent)

    small_font = load_font(max(13, height // 22), settings.font_path)
    title_font = load_font(max(18, height // 13), settings.font_path)
    label_font = load_font(max(14, height // 19), settings.font_path)

    ch_badge = f"CH {channel_number:02d}  {channel_name.upper()}" if channel_number > 0 else channel_name.upper()
    draw.text((pad_x, pad_y + 14), ch_badge[:44], fill=(180, 198, 220), font=small_font)
    if heading:
        draw.text((pad_x, pad_y + 38), heading.upper()[:40], fill=accent, font=label_font)

    lines = _wrap_lines(draw, body_text, title_font, width - (pad_x * 2), max_lines=4)
    line_h = max(24, height // 10)
    block_h = len(lines) * line_h
    start_y = max(pad_y + 68, (height - block_h) // 2)
    for idx, line in enumerate(lines):
        draw.text((pad_x, start_y + idx * line_h), line, fill=(242, 245, 250), font=title_font)

    draw.text((pad_x, height - pad_y - 24), footer_text, fill=(130, 145, 168), font=small_font)
    return _encode_baseline_jpeg(img, quality=84)


def render_thumb_fallback_jpeg(
    width: int,
    height: int,
    channel_number: int,
    channel_name: str,
    program_title: str,
    accent_hex: str,
) -> bytes:
    # render lightweight fallback thumbnail when archive.org image is unavailable
    accent = _parse_hex_color(accent_hex)
    img = Image.new("RGB", (width, height), (20, 25, 36))
    draw = ImageDraw.Draw(img)
    draw.rectangle([0, 0, width, max(4, height // 14)], fill=accent)
    draw.rectangle([0, height - 3, width, height], fill=accent)

    f_top = load_font(max(10, height // 7), settings.font_path)
    f_body = load_font(max(10, height // 8), settings.font_path)
    badge = f"CH {channel_number:02d}" if channel_number > 0 else "LIVE"
    draw.text((8, 8), f"{badge} {channel_name[:14]}", fill=(235, 240, 248), font=f_top)
    lines = _wrap_lines(draw, program_title or channel_name, f_body, width - 16, max_lines=2)
    y_cur = max(26, height // 2 - 8)
    for line in lines:
        draw.text((8, y_cur), line, fill=(185, 198, 218), font=f_body)
        y_cur += max(12, height // 6)
    return _encode_baseline_jpeg(img, quality=78)
