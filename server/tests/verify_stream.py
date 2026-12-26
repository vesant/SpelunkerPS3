"""cli verifier that opens a live spkf channel stream, checks jpeg/pcm frames, and confirms ffmpeg exit."""

import argparse
import asyncio
import io
import json
from pathlib import Path
import struct
import sys
import time
from PIL import Image

server_root = Path(__file__).resolve().parent.parent
if str(server_root) not in sys.path:
    sys.path.insert(0, str(server_root))

from app.spelunkr_client import catalog_service  # noqa: E402
from app.streamer import (  # noqa: E402
    ffmpeg_tracker,
    pkt_audio_pcm,
    pkt_error,
    pkt_metadata,
    pkt_video_jpeg,
    spkf_magic,
    stream_channel_spkf,
)


async def verify_live_spkf_pipeline(
    channel_query: str = "",
    target_video_frames: int = 8,
    target_audio_packets: int = 4,
    width: int = 640,
    height: int = 360,
    fps: int = 25,
    quality: int = 6,
) -> int:
    print("[verify] loading live spelunkr catalog ...")
    snap = await catalog_service.get_catalog(force_refresh=False)
    print(
        f"[verify] loaded {len(snap.channels)} channels "
        f"(using_backup_catalog={snap.using_backup_catalog})"
    )

    chosen = None
    if channel_query:
        chosen = snap.by_id.get(channel_query)
    if chosen is None:
        # pick first channel currently airing a video program for end-to-end ffmpeg transcode proof
        now_ms = int(round(time.time() * 1000.0))
        for ch in snap.channels:
            if ch.schedule is None:
                continue
            air = ch.schedule.airing_at(now_ms)
            if air.internal_kind == "video" and air.media_url and air.remaining_sec > 20.0:
                chosen = ch
                break
    if chosen is None and snap.channels:
        chosen = snap.channels[0]
    if chosen is None:
        print("[verify] error: no channel available in catalog")
        return 1

    assert chosen.schedule is not None
    cur_air = chosen.schedule.airing_at()
    print(
        f"[verify] testing channel #{chosen.number} '{chosen.channel_id}' ({chosen.name}) -> "
        f"airing='{cur_air.title}' kind={cur_air.api_kind} offset={cur_air.media_offset_sec:.1f}s"
    )

    buf = bytearray()
    video_count = 0
    audio_count = 0
    meta_count = 0
    first_jpeg_dims = (0, 0)

    agen = stream_channel_spkf(
        channel=chosen,
        width=width,
        height=height,
        fps=fps,
        quality=quality,
    )
    try:
        async for chunk in agen:
            buf.extend(chunk)
            while len(buf) >= 16:
                magic, ptype, _flags, _res, _pts, plen = struct.unpack(">4sBBHII", buf[:16])
                if magic != spkf_magic:
                    print(f"[verify] invalid packet magic: {magic!r}")
                    return 1
                if len(buf) < 16 + plen:
                    break
                payload = bytes(buf[16 : 16 + plen])
                del buf[: 16 + plen]

                if ptype == pkt_metadata:
                    meta_obj = json.loads(payload.decode("utf-8"))
                    meta_count += 1
                    print(f"[verify] metadata packet: title='{meta_obj.get('title')}' kind={meta_obj.get('kind')}")
                elif ptype == pkt_video_jpeg:
                    if payload[:2] != b"\xff\xd8" or payload[-2:] != b"\xff\xd9":
                        print("[verify] invalid jpeg markers in video frame")
                        return 1
                    img = Image.open(io.BytesIO(payload))
                    img.load()
                    if img.info.get("progressive"):
                        print("[verify] error: progressive jpeg detected (must be baseline)")
                        return 1
                    first_jpeg_dims = img.size
                    video_count += 1
                elif ptype == pkt_audio_pcm:
                    if len(payload) == 0 or (len(payload) % 4) != 0:
                        print(f"[verify] invalid pcm payload size: {len(payload)}")
                        return 1
                    audio_count += 1
                elif ptype == pkt_error:
                    err_text = payload.decode("utf-8", errors="replace")
                    print(f"[verify] stream reported upstream error packet: {err_text}")
                    return 1

            if video_count >= target_video_frames and audio_count >= target_audio_packets and meta_count >= 1:
                break
    finally:
        await agen.aclose()

    await asyncio.sleep(0.4)
    lingering = ffmpeg_tracker.active_count()
    print(
        f"[verify] summary: meta={meta_count} video_frames={video_count} ({first_jpeg_dims[0]}x{first_jpeg_dims[1]}) "
        f"audio_blocks={audio_count} lingering_ffmpeg={lingering}"
    )

    if meta_count < 1 or video_count < target_video_frames or audio_count < target_audio_packets:
        print("[verify] failed: insufficient packets received")
        return 1
    if first_jpeg_dims != (width, height):
        print(f"[verify] failed: unexpected frame dimensions {first_jpeg_dims}")
        return 1
    if lingering != 0:
        print(f"[verify] failed: {lingering} lingering ffmpeg subprocess(es)")
        return 1

    print("[verify] ok: spkf stream and clean ffmpeg shutdown verified.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="verify live spkf stream and ffmpeg cleanup")
    parser.add_argument("--channel", default="", help="optional channel id")
    parser.add_argument("--frames", type=int, default=8, help="minimum video frames to read")
    parser.add_argument("--audio", type=int, default=4, help="minimum audio packets to read")
    args = parser.parse_args()
    return asyncio.run(
        verify_live_spkf_pipeline(
            channel_query=args.channel,
            target_video_frames=args.frames,
            target_audio_packets=args.audio,
        )
    )


if __name__ == "__main__":
    raise SystemExit(main())
