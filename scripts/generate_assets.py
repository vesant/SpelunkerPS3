"""generates original geometric retro-tv xmb artwork for ps3 (icon0.png and pic1.png)."""

from pathlib import Path
import sys
from PIL import Image, ImageDraw

repo_root = Path(__file__).resolve().parent.parent
server_root = repo_root / "server"
if str(server_root) not in sys.path:
    sys.path.insert(0, str(server_root))

from app.platform_utils import load_font  # noqa: E402


def _draw_retro_tv_icon(width: int = 320, height: int = 176) -> Image.Image:
    # render 320x176 geometric retro crt television badge for ps3 xmb
    img = Image.new("RGBA", (width, height), (12, 16, 26, 255))
    draw = ImageDraw.Draw(img)

    # background grid stripes
    for y_pos in range(0, height, 8):
        draw.line([(0, y_pos), (width, y_pos)], fill=(18, 24, 38, 255), width=1)
    for x_pos in range(0, width, 16):
        draw.line([(x_pos, 0), (x_pos, height)], fill=(16, 22, 34, 255), width=1)

    # retro color test bars strip at left
    bars = [
        (235, 185, 45),
        (55, 195, 210),
        (70, 190, 105),
        (215, 75, 165),
        (225, 70, 65),
        (55, 110, 225),
    ]
    bar_w = 8
    for idx, col in enumerate(bars):
        x0 = 14 + idx * bar_w
        draw.rectangle([x0, 18, x0 + bar_w - 1, height - 18], fill=(*col, 255))

    # crt cabinet silhouette
    cab_x0, cab_y0, cab_x1, cab_y1 = 76, 18, 304, 158
    draw.rounded_rectangle([cab_x0, cab_y0, cab_x1, cab_y1], radius=14, fill=(32, 38, 52, 255), outline=(92, 178, 245, 255), width=2)
    scr_x0, scr_y0, scr_x1, scr_y1 = 88, 28, 268, 146
    draw.rounded_rectangle([scr_x0, scr_y0, scr_x1, scr_y1], radius=10, fill=(15, 24, 40, 255), outline=(55, 130, 195, 255), width=2)

    # rotary tuner dials on right bezel
    draw.ellipse([276, 42, 296, 62], fill=(22, 26, 36, 255), outline=(235, 185, 45, 255), width=2)
    draw.ellipse([276, 74, 296, 94], fill=(22, 26, 36, 255), outline=(92, 178, 245, 255), width=2)
    for grill_y in range(110, 142, 5):
        draw.line([(276, grill_y), (296, grill_y)], fill=(70, 82, 104, 255), width=2)

    f_main = load_font(23)
    f_sub = load_font(13)
    draw.text((102, 52), "SPELUNKR", fill=(242, 246, 255, 255), font=f_main)
    draw.text((102, 84), "LIVE ARCHIVE TV", fill=(92, 195, 245, 255), font=f_sub)
    draw.rectangle([102, 112, 252, 116], fill=(235, 185, 45, 255))
    draw.text((102, 121), "PS3 EDITION", fill=(180, 194, 216, 255), font=f_sub)
    return img


def _draw_retro_tv_backdrop(width: int = 1920, height: int = 1080) -> Image.Image:
    # render 1920x1080 clean geometric xmb background avoiding left xmb icon clutter
    img = Image.new("RGBA", (width, height), (10, 14, 22, 255))
    draw = ImageDraw.Draw(img)

    for y_pos in range(0, height, 12):
        shade = 13 + (y_pos * 10 // height)
        draw.line([(0, y_pos), (width, y_pos)], fill=(shade, shade + 4, shade + 14, 255), width=2)

    # geometric broadcast horizon lines on right half for xmb legibility
    accent_cols = [
        (235, 185, 45, 220),
        (55, 195, 210, 220),
        (215, 75, 165, 220),
        (55, 110, 225, 220),
    ]
    for idx, col in enumerate(accent_cols):
        y_bar = 720 + idx * 18
        draw.rectangle([940, y_bar, 1780, y_bar + 8], fill=col)

    draw.rounded_rectangle(
        [940, 240, 1780, 690],
        radius=28,
        fill=(16, 22, 36, 235),
        outline=(78, 165, 235, 255),
        width=4,
    )

    f_huge = load_font(76)
    f_med = load_font(32)
    f_small = load_font(24)
    draw.text((1000, 310), "SPELUNKR TV", fill=(244, 248, 255, 255), font=f_huge)
    draw.text((1004, 415), "24/7 SYNCHRONIZED ARCHIVE BROADCAST", fill=(92, 198, 245, 255), font=f_med)
    draw.text((1004, 485), "AUTO-DISCOVERY LAN STREAMING FOR PLAYSTATION 3", fill=(186, 200, 222, 255), font=f_small)
    draw.text((1004, 595), "PRESS X TO TUNE IN", fill=(235, 185, 45, 255), font=f_med)
    return img


def main() -> int:
    ps3_dir = repo_root / "ps3"
    ps3_dir.mkdir(parents=True, exist_ok=True)
    icon_path = ps3_dir / "ICON0.PNG"
    pic_path = ps3_dir / "PIC1.PNG"

    _draw_retro_tv_icon(320, 176).save(icon_path, format="PNG")
    _draw_retro_tv_backdrop(1920, 1080).save(pic_path, format="PNG")
    print(f"[assets] generated {icon_path} and {pic_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
