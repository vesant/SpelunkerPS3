"""cross-platform server configuration loaded from environment and .env file."""

import os
from pathlib import Path
from dotenv import load_dotenv


server_dir = Path(__file__).resolve().parent.parent
env_file = server_dir / ".env"
if env_file.exists():
    load_dotenv(dotenv_path=env_file)


def _int_env(name: str, default: int, minimum: int, maximum: int) -> int:
    # parse integer env var safely within bounds
    raw = os.environ.get(name, "").strip()
    if not raw:
        return default
    try:
        val = int(raw)
    except ValueError:
        return default
    return max(minimum, min(maximum, val))


class server_settings:
    """holds runtime configuration using portable pathlib paths."""

    def __init__(self) -> None:
        self.host: str = os.environ.get("SPELUNKR_HOST", "0.0.0.0").strip() or "0.0.0.0"
        self.port: int = _int_env("SPELUNKR_PORT", 8787, 1, 65535)
        self.discovery_port: int = _int_env("SPELUNKR_DISCOVERY_PORT", self.port, 1, 65535)
        self.ps3_ip: str = os.environ.get("PS3_IP", "auto").strip() or "auto"
        self.ffmpeg_path: str = os.environ.get("FFMPEG_PATH", "").strip()
        self.font_path: str = os.environ.get("FONT_PATH", "").strip()

        raw_cache = os.environ.get("CACHE_DIR", ".cache").strip() or ".cache"
        cache_candidate = Path(raw_cache)
        if not cache_candidate.is_absolute():
            cache_candidate = server_dir / cache_candidate
        self.cache_dir: Path = cache_candidate.resolve()
        self.thumbs_dir: Path = self.cache_dir / "thumbs"

        self.default_video_w: int = _int_env("DEFAULT_VIDEO_W", 640, 160, 1920)
        self.default_video_h: int = _int_env("DEFAULT_VIDEO_H", 360, 120, 1080)
        self.default_video_fps: int = _int_env("DEFAULT_VIDEO_FPS", 25, 10, 60)
        self.default_video_q: int = _int_env("DEFAULT_VIDEO_Q", 6, 2, 20)
        self.catalog_cache_ttl_sec: int = _int_env("CATALOG_CACHE_TTL_SEC", 900, 30, 86400)

    def ensure_dirs(self) -> None:
        # create cache folders if missing
        self.cache_dir.mkdir(parents=True, exist_ok=True)
        self.thumbs_dir.mkdir(parents=True, exist_ok=True)


settings = server_settings()
