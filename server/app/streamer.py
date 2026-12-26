"""continuous spkf binary streamer wrapping ffmpeg transcoding and pillow interstitial cards."""

import array
import asyncio
import json
import struct
import subprocess
import sys
import threading
import time
from typing import Any, AsyncIterator, Optional

from app.cards import render_station_card_jpeg
from app.config import settings
from app.platform_utils import (
    popen_process_group_kwargs,
    resolve_ffmpeg_binary,
    terminate_process_safely,
)
from app.scheduler import airing_result
from app.spelunkr_client import channel_record


spkf_magic = b"SPKF"
pkt_video_jpeg = 0x01
pkt_audio_pcm = 0x02
pkt_metadata = 0x03
pkt_error = 0xFF

pcm_sample_rate = 48000
pcm_channels = 2
pcm_bytes_per_frame = 4
pcm_chunk_frames = 2048
pcm_chunk_bytes = pcm_chunk_frames * pcm_bytes_per_frame
pcm_chunk_ms = (pcm_chunk_frames * 1000.0) / float(pcm_sample_rate)
silent_pcm_chunk = b"\x00" * pcm_chunk_bytes


def pack_spkf_packet(pkt_type: int, pts_ms: int, payload: bytes, flags: int = 0) -> bytes:
    # build 16-byte big-endian spkf packet header followed by raw payload
    clamped_pts = max(0, int(pts_ms)) & 0xFFFFFFFF
    header = struct.pack(">4sBBHII", spkf_magic, pkt_type & 0xFF, flags & 0xFF, 0, clamped_pts, len(payload))
    return header + payload


def _pcm_le_to_be(raw_le: bytes) -> bytes:
    usable = len(raw_le) - (len(raw_le) % 2)
    if usable <= 0:
        return b""
    samples = array.array("h")
    samples.frombytes(raw_le[:usable])
    if sys.byteorder == "little":
        samples.byteswap()
    return samples.tobytes()


class active_process_tracker:
    """tracks all running ffmpeg subprocesses for guaranteed shutdown cleanup."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._procs: set[subprocess.Popen[Any]] = set()

    def register(self, proc: subprocess.Popen[Any]) -> None:
        with self._lock:
            self._procs.add(proc)

    def unregister_and_stop(self, proc: Optional[subprocess.Popen[Any]]) -> None:
        if proc is None:
            return
        with self._lock:
            self._procs.discard(proc)
        terminate_process_safely(proc)

    def stop_all(self) -> None:
        with self._lock:
            procs = list(self._procs)
            self._procs.clear()
        for proc in procs:
            terminate_process_safely(proc)

    def active_count(self) -> int:
        with self._lock:
            alive = {p for p in self._procs if p.poll() is None}
            self._procs = alive
            return len(alive)


ffmpeg_tracker = active_process_tracker()


def _read_exact(stream: Any, length: int) -> Optional[bytes]:
    if length == 0:
        return b""
    chunks: list[bytes] = []
    remaining = length
    while remaining > 0:
        piece = stream.read(remaining)
        if not piece:
            return None
        chunks.append(piece)
        remaining -= len(piece)
    return b"".join(chunks)


def _avi_pipe_reader_worker(
    proc: subprocess.Popen[Any],
    loop: asyncio.AbstractEventLoop,
    out_queue: asyncio.Queue[Optional[tuple[str, bytes]]],
    stop_event: threading.Event,
) -> None:
    # parse riff avi stream chunks (00dc mjpeg and 01wb pcm_s16le) from ffmpeg stdout
    stdout = proc.stdout
    try:
        if stdout is None:
            return
        riff_hdr = _read_exact(stdout, 12)
        if not riff_hdr or riff_hdr[:4] != b"RIFF":
            return

        while not stop_event.is_set():
            tag_and_size = _read_exact(stdout, 8)
            if not tag_and_size:
                break
            fourcc = tag_and_size[:4]
            size = struct.unpack("<I", tag_and_size[4:8])[0]

            if fourcc in (b"LIST", b"RIFF"):
                form_type = _read_exact(stdout, 4)
                if not form_type:
                    break
                continue

            if size > 4_194_304:
                break
            payload = _read_exact(stdout, size)
            if payload is None:
                break
            if size & 1:
                _read_exact(stdout, 1)

            if fourcc.endswith(b"dc") or fourcc.endswith(b"db"):
                if len(payload) >= 4 and payload[:2] == b"\xff\xd8":
                    loop.call_soon_threadsafe(out_queue.put_nowait, ("video", payload))
            elif fourcc.endswith(b"wb"):
                if payload:
                    be_bytes = _pcm_le_to_be(payload)
                    if be_bytes:
                        loop.call_soon_threadsafe(out_queue.put_nowait, ("audio", be_bytes))
    except Exception:
        pass
    finally:
        try:
            loop.call_soon_threadsafe(out_queue.put_nowait, None)
        except RuntimeError:
            pass


def _raw_audio_reader_worker(
    proc: subprocess.Popen[Any],
    loop: asyncio.AbstractEventLoop,
    out_queue: asyncio.Queue[Optional[bytes]],
    stop_event: threading.Event,
) -> None:
    # read raw s16be 48 khz stereo pcm blocks for station-break bumper music
    stdout = proc.stdout
    try:
        if stdout is None:
            return
        while not stop_event.is_set():
            block = stdout.read(pcm_chunk_bytes)
            if not block:
                break
            loop.call_soon_threadsafe(out_queue.put_nowait, block)
    except Exception:
        pass
    finally:
        try:
            loop.call_soon_threadsafe(out_queue.put_nowait, None)
        except RuntimeError:
            pass


def _build_metadata_packet(channel: channel_record, airing: airing_result, next_title: str, pts_ms: int) -> bytes:
    audio_label = ""
    if airing.audio is not None and (airing.audio.title or airing.audio.artist):
        audio_label = f"{airing.audio.artist} - {airing.audio.title}".strip(" -")
    meta = {
        "channel_id": channel.channel_id,
        "channel_number": channel.number,
        "channel_name": channel.name,
        "title": airing.title,
        "next_title": next_title,
        "elapsed_sec": int(round(airing.offset_sec)),
        "duration_sec": int(round(airing.duration_sec)),
        "kind": airing.api_kind,
        "has_audio_overlay": airing.has_audio_overlay,
        "audio_label": audio_label,
        "server_time_epoch": int(time.time()),
    }
    raw = json.dumps(meta, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
    return pack_spkf_packet(pkt_metadata, pts_ms, raw, flags=1)


def _build_ffmpeg_media_cmd(
    ffmpeg_bin: str,
    airing: airing_result,
    duration_limit: float,
    width: int,
    height: int,
    fps: int,
    quality: int,
) -> list[str]:
    # build portable argument list without shell=true for video, ad, or slideshow overlay
    vf_chain = (
        f"scale={width}:{height}:force_original_aspect_ratio=decrease,"
        f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:color=black,"
        f"fps={fps}"
    )
    cmd = [
        ffmpeg_bin,
        "-hide_banner",
        "-loglevel",
        "error",
        "-nostdin",
        "-fflags",
        "+genpts+discardcorrupt",
        "-re",
    ]
    if airing.media_url and airing.media_url.startswith(("http://", "https://")):
        cmd.extend(
            [
                "-reconnect",
                "1",
                "-reconnect_streamed",
                "1",
                "-reconnect_delay_max",
                "3",
                "-rw_timeout",
                "12000000",
            ]
        )
    if airing.media_offset_sec > 0.05:
        cmd.extend(["-ss", f"{airing.media_offset_sec:.3f}"])
    cmd.extend(["-i", airing.media_url or ""])

    use_overlay_audio = bool(airing.has_audio_overlay and airing.audio is not None and airing.audio.url)
    if use_overlay_audio and airing.audio is not None:
        if airing.audio.url.startswith(("http://", "https://")):
            cmd.extend(
                [
                    "-reconnect",
                    "1",
                    "-reconnect_streamed",
                    "1",
                    "-reconnect_delay_max",
                    "3",
                    "-rw_timeout",
                    "12000000",
                ]
            )
        if airing.audio.offset > 0.05:
            cmd.extend(["-ss", f"{airing.audio.offset:.3f}"])
        cmd.extend(["-i", airing.audio.url])
        cmd.extend(["-map", "0:v:0", "-map", "1:a:0?"])
    else:
        cmd.extend(["-map", "0:v:0", "-map", "0:a:0?"])

    cmd.extend(
        [
            "-t",
            f"{max(0.5, duration_limit):.3f}",
            "-vf",
            vf_chain,
            "-c:v",
            "mjpeg",
            "-pix_fmt",
            "yuvj420p",
            "-q:v",
            str(quality),
            "-c:a",
            "pcm_s16le",
            "-ar",
            str(pcm_sample_rate),
            "-ac",
            str(pcm_channels),
        ]
    )
    if airing.ad_gain_db is not None and abs(airing.ad_gain_db) > 0.05:
        cmd.extend(["-af", f"volume={airing.ad_gain_db:.2f}dB"])
    cmd.extend(["-f", "avi", "pipe:1"])
    return cmd


async def stream_channel_spkf(
    channel: channel_record,
    width: int,
    height: int,
    fps: int,
    quality: int,
    max_blocks: int = 0,
) -> AsyncIterator[bytes]:
    # continuously stream live scheduled blocks over a single spkf byte stream
    ffmpeg_bin = resolve_ffmpeg_binary(settings.ffmpeg_path)
    if not ffmpeg_bin:
        yield pack_spkf_packet(pkt_error, 0, b"ffmpeg not found on server")
        return
    if channel.schedule is None:
        yield pack_spkf_packet(pkt_error, 0, b"channel schedule unavailable")
        return

    stream_t0 = time.monotonic()
    video_pts_ms = 0.0
    audio_pts_ms = 0.0
    frame_step_ms = 1000.0 / float(max(1, fps))
    blocks_emitted = 0
    consecutive_errors = 0

    while True:
        if max_blocks > 0 and blocks_emitted >= max_blocks:
            break
        blocks_emitted += 1

        now_ms = int(round(time.time() * 1000.0))
        airing = channel.schedule.airing_at(now_ms)
        upcoming = channel.schedule.upcoming_at(now_ms, count=1)
        next_title = upcoming[0].title if upcoming else channel.name

        base_pts = int(round(max(video_pts_ms, audio_pts_ms)))
        video_pts_ms = float(base_pts)
        audio_pts_ms = float(base_pts)
        yield _build_metadata_packet(channel, airing, next_title, base_pts)

        remaining_sec = max(0.4, airing.remaining_sec)

        if airing.internal_kind in ("video", "ad") and airing.media_url:
            if airing.has_audio_overlay and airing.audio is not None:
                # refresh overlay track boundaries cleanly if music track finishes before silent film ends
                pass
            cmd = _build_ffmpeg_media_cmd(
                ffmpeg_bin=ffmpeg_bin,
                airing=airing,
                duration_limit=remaining_sec,
                width=width,
                height=height,
                fps=fps,
                quality=quality,
            )
            proc: Optional[subprocess.Popen[Any]] = None
            stop_evt = threading.Event()
            queue: asyncio.Queue[Optional[tuple[str, bytes]]] = asyncio.Queue()
            loop = asyncio.get_running_loop()
            got_video = False
            got_audio = False
            pcm_buf = bytearray()

            try:
                # redirect stderr to devnull so os pipe buffer never fills and deadlocks ffmpeg
                proc = subprocess.Popen(
                    cmd,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    bufsize=65536,
                    **popen_process_group_kwargs(),
                )
                ffmpeg_tracker.register(proc)
                reader_thread = threading.Thread(
                    target=_avi_pipe_reader_worker,
                    args=(proc, loop, queue, stop_evt),
                    daemon=True,
                )
                reader_thread.start()

                while True:
                    try:
                        item = await asyncio.wait_for(queue.get(), timeout=14.0)
                    except asyncio.TimeoutError:
                        break
                    if item is None:
                        break
                    consecutive_errors = 0
                    kind_tag, data = item
                    if kind_tag == "video":
                        got_video = True
                        yield pack_spkf_packet(pkt_video_jpeg, int(round(video_pts_ms)), data)
                        video_pts_ms += frame_step_ms
                        # synthesize silent pcm when source movie has no audio stream so ps3 clock advances
                        while not got_audio and (audio_pts_ms + pcm_chunk_ms) <= video_pts_ms:
                            yield pack_spkf_packet(pkt_audio_pcm, int(round(audio_pts_ms)), silent_pcm_chunk)
                            audio_pts_ms += pcm_chunk_ms
                    elif kind_tag == "audio":
                        got_audio = True
                        pcm_buf.extend(data)
                        while len(pcm_buf) >= pcm_chunk_bytes:
                            chunk = bytes(pcm_buf[:pcm_chunk_bytes])
                            del pcm_buf[:pcm_chunk_bytes]
                            yield pack_spkf_packet(pkt_audio_pcm, int(round(audio_pts_ms)), chunk)
                            audio_pts_ms += pcm_chunk_ms

                if pcm_buf:
                    pad_needed = pcm_chunk_bytes - len(pcm_buf)
                    if 0 < pad_needed < pcm_chunk_bytes:
                        pcm_buf.extend(b"\x00" * pad_needed)
                    yield pack_spkf_packet(pkt_audio_pcm, int(round(audio_pts_ms)), bytes(pcm_buf[:pcm_chunk_bytes]))
                    audio_pts_ms += pcm_chunk_ms
            finally:
                stop_evt.set()
                ffmpeg_tracker.unregister_and_stop(proc)

            if not got_video:
                consecutive_errors += 1
                if consecutive_errors < 3:
                    await asyncio.sleep(0.5)
                    continue
                err_msg = f"upstream media unavailable for {channel.name}".encode("utf-8")
                yield pack_spkf_packet(pkt_error, int(round((time.monotonic() - stream_t0) * 1000.0)), err_msg)
                return
            consecutive_errors = 0
        else:
            # station break or up-next card rendered via pillow + optional bumper audio
            block_end_wall = time.monotonic() + remaining_sec
            card_cache: dict[Optional[str], bytes] = {}
            heading = "A SEGUIR" if airing.internal_kind == "up_next" else "INTERVALO"

            audio_proc: Optional[subprocess.Popen[Any]] = None
            audio_stop = threading.Event()
            audio_q: asyncio.Queue[Optional[bytes]] = asyncio.Queue()
            active_audio_id: Optional[str] = None
            loop = asyncio.get_running_loop()

            def start_bumper_ffmpeg(url: str, offset_s: float, vol: float, dur_s: float) -> Optional[subprocess.Popen[Any]]:
                a_cmd = [
                    ffmpeg_bin,
                    "-hide_banner",
                    "-loglevel",
                    "error",
                    "-nostdin",
                ]
                if url.startswith(("http://", "https://")):
                    a_cmd.extend(["-reconnect", "1", "-reconnect_streamed", "1", "-rw_timeout", "8000000"])
                if offset_s > 0.05:
                    a_cmd.extend(["-ss", f"{offset_s:.3f}"])
                a_cmd.extend(
                    [
                        "-i",
                        url,
                        "-t",
                        f"{max(0.5, dur_s):.3f}",
                        "-vn",
                        "-af",
                        f"volume={max(0.05, min(1.0, vol)):.2f}",
                        "-c:a",
                        "pcm_s16be",
                        "-ar",
                        str(pcm_sample_rate),
                        "-ac",
                        str(pcm_channels),
                        "-f",
                        "s16be",
                        "pipe:1",
                    ]
                )
                try:
                    p_aud = subprocess.Popen(
                        a_cmd,
                        stdout=subprocess.PIPE,
                        stderr=subprocess.DEVNULL,
                        bufsize=32768,
                        **popen_process_group_kwargs(),
                    )
                    ffmpeg_tracker.register(p_aud)
                    t_aud = threading.Thread(
                        target=_raw_audio_reader_worker,
                        args=(p_aud, loop, audio_q, audio_stop),
                        daemon=True,
                    )
                    t_aud.start()
                    return p_aud
                except Exception:
                    return None

            try:
                next_frame_wall = time.monotonic()
                while time.monotonic() < block_end_wall:
                    live_airing = channel.schedule.airing_at()
                    if live_airing.airing_id != airing.airing_id:
                        break

                    slide_key = (
                        live_airing.slides[1]
                        if (live_airing.internal_kind == "up_next" and len(live_airing.slides) > 1)
                        else live_airing.current_slide
                    )
                    if slide_key not in card_cache:
                        card_cache[slide_key] = render_station_card_jpeg(
                            width=width,
                            height=height,
                            channel_number=channel.number,
                            channel_name=channel.name,
                            accent_hex=channel.color,
                            heading=heading,
                            body_text=slide_key,
                        )

                    if (
                        live_airing.audio is not None
                        and live_airing.audio.playback_id != active_audio_id
                        and audio_proc is None
                    ):
                        active_audio_id = live_airing.audio.playback_id
                        audio_stop.clear()
                        audio_proc = start_bumper_ffmpeg(
                            live_airing.audio.url,
                            live_airing.audio.offset,
                            live_airing.audio.volume,
                            max(0.5, block_end_wall - time.monotonic()),
                        )

                    yield pack_spkf_packet(pkt_video_jpeg, int(round(video_pts_ms)), card_cache[slide_key])
                    video_pts_ms += frame_step_ms

                    while (audio_pts_ms + pcm_chunk_ms) <= video_pts_ms:
                        pcm_out = silent_pcm_chunk
                        if audio_proc is not None:
                            try:
                                item_a = audio_q.get_nowait()
                                if item_a is None:
                                    ffmpeg_tracker.unregister_and_stop(audio_proc)
                                    audio_proc = None
                                elif len(item_a) == pcm_chunk_bytes:
                                    pcm_out = item_a
                                else:
                                    pcm_out = item_a + (b"\x00" * (pcm_chunk_bytes - len(item_a)))
                            except asyncio.QueueEmpty:
                                pass
                        yield pack_spkf_packet(pkt_audio_pcm, int(round(audio_pts_ms)), pcm_out)
                        audio_pts_ms += pcm_chunk_ms

                    next_frame_wall += frame_step_ms / 1000.0
                    sleep_for = next_frame_wall - time.monotonic()
                    if sleep_for > 0.002:
                        await asyncio.sleep(sleep_for)
            finally:
                audio_stop.set()
                ffmpeg_tracker.unregister_and_stop(audio_proc)

        await asyncio.sleep(0.02)
