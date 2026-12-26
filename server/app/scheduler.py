"""deterministic spelunkr engine-5 broadcast scheduler with upstream clock parity."""

from dataclasses import dataclass, field
from datetime import datetime, timezone
import math
import threading
import time
from typing import Any, Optional
import urllib.parse


default_audio_base = "https://audio.spelunkr.tv/bumps/"


def archive_component(value: str) -> str:
    # percent-encode archive path component matching rfc 3986 unreserved characters
    return urllib.parse.quote(value, safe="-._~")


def archive_media_url(identifier: Optional[str], filename: Optional[str]) -> Optional[str]:
    # build archive.org download url for video or audio asset
    if not identifier or not filename:
        return None
    enc_id = archive_component(identifier)
    enc_file = archive_component(filename)
    if not enc_id or not enc_file:
        return None
    return f"https://archive.org/download/{enc_id}/{enc_file}"


def archive_thumb_url(identifier: Optional[str]) -> Optional[str]:
    # build archive.org thumbnail service url
    if not identifier:
        return None
    enc_id = archive_component(identifier)
    return f"https://archive.org/services/img/{enc_id}" if enc_id else None


def archive_page_url(identifier: Optional[str]) -> Optional[str]:
    # build archive.org attribution page url
    if not identifier:
        return None
    enc_id = archive_component(identifier)
    return f"https://archive.org/details/{enc_id}" if enc_id else None


def map_channel_category(family: Optional[str]) -> str:
    # map upstream channel family slug to display category
    mapping = {
        "rewind": "Rewind",
        "tv-series": "TV Series",
        "film": "Movies",
        "archive": "The Archive",
        "educational": "Educational",
    }
    return mapping.get(family or "", "Other")


def _utf16_unit_count(text: str) -> int:
    return len(text.encode("utf-16-le")) // 2


class broadcast_random:
    """matches spelunkr website utf-16 32-bit string hash and mulberry32 prng."""

    def __init__(self, seed: str) -> None:
        self.state: int = self.hash_utf16(seed)

    @staticmethod
    def hash_utf16(value: str) -> int:
        raw = value.encode("utf-16-le")
        acc = 0
        for idx in range(0, len(raw), 2):
            unit = raw[idx] | (raw[idx + 1] << 8)
            acc = ((acc * 31) + unit) & 0xFFFFFFFF
        return acc

    def next_float(self) -> float:
        self.state = (self.state + 1831565813) & 0xFFFFFFFF
        val = ((self.state ^ (self.state >> 15)) * (1 | self.state)) & 0xFFFFFFFF
        inner = ((val ^ (val >> 7)) * (61 | val)) & 0xFFFFFFFF
        val = (val ^ ((val + inner) & 0xFFFFFFFF)) & 0xFFFFFFFF
        return float((val ^ (val >> 14)) & 0xFFFFFFFF) / 4294967296.0

    def next_index(self, count: int) -> int:
        return int(math.floor(self.next_float() * float(count)))


@dataclass
class audio_playback_info:
    """active audio track state at a specific airing timestamp."""

    playback_id: str
    url: str
    offset: float
    volume: float
    title: str
    artist: str
    license: Optional[str] = None


@dataclass
class audio_cue:
    """scheduled audio cue inside a program overlay or station break."""

    track: dict[str, Any]
    start_ms: int
    end_ms: int
    media_start: float
    volume: float
    fade: float

    def resolve_track_url(self, audio_base: str) -> Optional[str]:
        filename = self.track.get("filename")
        if filename:
            if filename.startswith("https://archive.org/download/"):
                return filename
            base = audio_base if audio_base.endswith("/") else f"{audio_base}/"
            return urllib.parse.urljoin(base, filename)
        track_id = self.track.get("id")
        track_file = self.track.get("file")
        return archive_media_url(track_id, track_file)

    def playback_at(self, offset_sec: float, cue_id: str, audio_base: str) -> Optional[audio_playback_info]:
        elapsed = offset_sec - (float(self.start_ms) / 1000.0)
        remaining = (float(self.end_ms) / 1000.0) - offset_sec
        url = self.resolve_track_url(audio_base)
        if elapsed < 0.0 or remaining <= 0.0 or not url:
            return None
        envelope = min(1.0, elapsed / self.fade, remaining / self.fade) if self.fade > 0.0 else 1.0
        return audio_playback_info(
            playback_id=cue_id,
            url=url,
            offset=self.media_start + elapsed,
            volume=self.volume * max(0.0, envelope),
            title=self.track.get("title") or "",
            artist=self.track.get("artist") or "",
            license=self.track.get("license"),
        )


@dataclass
class slide_cue:
    """timed text slide inside a bump or up-next card."""

    text: str
    start_ms: int
    end_ms: int


@dataclass
class airing_result:
    """resolved live broadcast airing at a target timestamp."""

    airing_id: str
    internal_kind: str
    api_kind: str
    title: str
    description: str
    start_ms: int
    end_ms: int
    offset_sec: float
    media_offset_sec: float
    program: Optional[dict[str, Any]]
    advertisement: Optional[dict[str, Any]]
    slides: list[str]
    current_slide: Optional[str]
    media_url: Optional[str]
    ad_gain_db: Optional[float]
    audio: Optional[audio_playback_info]
    has_audio_overlay: bool

    @property
    def duration_sec(self) -> float:
        return max(0.001, float(self.end_ms - self.start_ms) / 1000.0)

    @property
    def remaining_sec(self) -> float:
        return max(0.0, self.duration_sec - self.offset_sec)

    @property
    def progress(self) -> float:
        return min(1.0, max(0.0, self.offset_sec / self.duration_sec))


class bump_deck:
    """shuffled station-break deck carrying recent history across cycles."""

    def __init__(self) -> None:
        self.order: list[dict[str, Any]] = []
        self.position: int = 0
        self.seasonal_key: Optional[str] = None
        self.recent: list[dict[str, Any]] = []
        self.rounds: int = 0

    def clone_state(self) -> "bump_deck":
        copy_deck = bump_deck()
        copy_deck.order = list(self.order)
        copy_deck.position = self.position
        copy_deck.seasonal_key = self.seasonal_key
        copy_deck.recent = list(self.recent)
        copy_deck.rounds = self.rounds
        return copy_deck

    def take(self, bumps: list[dict[str, Any]], channel: str, seed: str, time_ms: int) -> Optional[dict[str, Any]]:
        eligible = self.eligible_bumps(bumps, time_ms)
        if not eligible:
            return None
        key = "|".join(
            b["id"]
            for b in bumps
            if b.get("active") is not False and b.get("date_range") is not None and self.in_season(b, time_ms)
        )
        if key != self.seasonal_key or self.position >= len(self.order):
            self.order = self._shuffled(eligible, f"{channel}-deck-{seed}-{self.rounds}")
            self.rounds += 1
            self.position = 0
            self.seasonal_key = key
        selected = self.order[self.position]
        self.position += 1
        self.recent.append(selected)
        if len(self.recent) > len(self.order):
            self.recent.pop(0)
        return selected

    def _shuffled(self, items: list[dict[str, Any]], seed: str) -> list[dict[str, Any]]:
        rng = broadcast_random(seed)
        result = list(items)
        if len(result) > 1:
            for idx in range(len(result) - 1, 0, -1):
                swap_idx = rng.next_index(idx + 1)
                result[idx], result[swap_idx] = result[swap_idx], result[idx]
        half = len(result) // 2
        recent_count = min(half, len(self.recent))
        if recent_count <= 0:
            return result
        earliest: dict[str, int] = {}
        for distance in range(recent_count, 0, -1):
            earliest[self.recent[len(self.recent) - distance]["id"]] = half + 1 - distance
        for distance in range(1, recent_count + 1):
            bump = self.recent[len(self.recent) - distance]
            bump_id = bump["id"]
            idx = next((i for i, item in enumerate(result) if item["id"] == bump_id), -1)
            min_pos = earliest.get(bump_id, 0)
            if idx < 0 or idx >= min_pos:
                continue
            candidates = [
                pos
                for pos in range(min_pos, len(result))
                if earliest.get(result[pos]["id"], 0) <= idx
            ]
            if candidates:
                chosen = candidates[rng.next_index(len(candidates))]
                result[idx], result[chosen] = result[chosen], result[idx]
        return result

    @staticmethod
    def pick(bumps: list[dict[str, Any]], break_index: int, channel: str, seed: str, time_ms: int) -> Optional[dict[str, Any]]:
        eligible = bump_deck.eligible_bumps(bumps, time_ms)
        if not eligible:
            return None
        rng = broadcast_random(f"{channel}-break-{break_index}-{seed}")
        return eligible[rng.next_index(len(eligible))]

    @staticmethod
    def eligible_bumps(bumps: list[dict[str, Any]], time_ms: int) -> list[dict[str, Any]]:
        return [
            b
            for b in bumps
            if b.get("active") is not False and (b.get("date_range") is None or bump_deck.in_season(b, time_ms))
        ]

    @staticmethod
    def in_season(bump: dict[str, Any], time_ms: int) -> bool:
        date_range = bump.get("date_range")
        if not date_range or len(date_range) != 2:
            return True
        from_s, to_s = str(date_range[0]), str(date_range[1])
        if len(from_s) > 5:
            try:
                start_dt = datetime.fromisoformat(f"{from_s}T00:00:00+00:00")
                end_dt = datetime.fromisoformat(f"{to_s}T23:59:59+00:00")
            except ValueError:
                return False
            start_ms = start_dt.timestamp() * 1000.0
            end_ms = end_dt.timestamp() * 1000.0 + 999.0
            return start_ms <= float(time_ms) <= end_ms
        try:
            start_v = int(from_s.replace("-", ""))
        except ValueError:
            start_v = 0
        try:
            end_v = int(to_s.replace("-", ""))
        except ValueError:
            end_v = 0
        dt = datetime.fromtimestamp(float(time_ms) / 1000.0, tz=timezone.utc)
        val = dt.month * 100 + dt.day
        if start_v <= end_v:
            return start_v <= val <= end_v
        return val >= start_v or val <= end_v

    @staticmethod
    def slide_duration_ms(text: str) -> int:
        return max(2500, 1500 + _utf16_unit_count(text) * 55)

    @staticmethod
    def duration_ms(bump: dict[str, Any]) -> int:
        return sum(bump_deck.slide_duration_ms(s.get("text", "")) for s in bump.get("slides", []))


class advertisement_plan:
    """deterministic period advertisement selector matching engine-5 rotation tiers."""

    scale: int = 1_000_000
    day_ms: int = 86_400_000
    fortnight_ms: int = 1_209_600_000

    def __init__(
        self,
        pool: dict[str, Any],
        items: list[dict[str, Any]],
        block: Optional[dict[str, Any]],
        channel: str,
    ) -> None:
        self.pool = pool
        slices = pool.get("slices") or []
        count = len(slices)
        hashes: list[int] = []
        for ad in slices:
            rng = broadcast_random(f"ad-{ad['id']}")
            hashes.append(int(math.floor(rng.next_float() * float(self.scale))))
        sorted_indices = sorted(
            range(count),
            key=lambda i: (hashes[i], slices[i]["id"], i),
        )
        self.phases: list[int] = [0] * count
        for rank, idx in enumerate(sorted_indices):
            self.phases[idx] = (rank * self.scale) // count

        raw_start = pool.get("start")
        if raw_start is None:
            raw_start = int(broadcast_random.hash_utf16(f"ads-{channel}") % 1000)
        self.start: int = int(raw_start) * 1000

        avg_len = float(sum(int(ad["lengthMs"]) for ad in slices)) / float(count)
        cycle = 0.0
        since_ad = 0
        in_block = 0
        years: dict[int, int] = {}
        unknown = 0
        gap_ms = int(pool.get("gapMs") if pool.get("gapMs") is not None else 1_200_000)

        for idx, item in enumerate(items):
            dur = int(item["duration"]) * 1000
            cycle += float(dur)
            since_ad += dur
            in_block += dur
            if block is not None and idx < len(items) - 1 and in_block < int(block["lengthMs"]):
                card_ms = int(block["cardMs"])
                cycle += float(card_ms)
                since_ad += card_ms
                in_block += card_ms
                continue
            in_block = 0
            nxt = items[(idx + 1) % len(items)]
            if item.get("offAir") is not True and nxt.get("offAir") is not True and since_ad >= gap_ms:
                yr = self.parse_year(item.get("year"))
                if yr is not None:
                    years[yr] = years.get(yr, 0) + 1
                else:
                    unknown += 1
                cycle += 20000.0 + avg_len
                since_ad = 10000
            else:
                cycle += 20000.0
                since_ad += 20000

        self.cycle_ms: float = cycle
        self.by_year: dict[int, int] = years
        self.unknown_year_count: int = unknown
        self._slice_years: list[Optional[int]] = [self.parse_year(ad.get("year")) for ad in slices]
        self._slice_anywhere: list[bool] = [ad.get("anywhere") is True for ad in slices]
        self._phase_order: list[int] = sorted(
            range(count),
            key=lambda i: (self.phases[i], slices[i]["id"]),
        )
        self._tiers_cache: dict[Optional[int], list[dict[str, Any]]] = {}

    @staticmethod
    def parse_year(text: Optional[str]) -> Optional[int]:
        if text is None:
            return None
        trimmed = str(text).strip()
        prefix_chars: list[str] = []
        for ch in trimmed:
            if ch.isdigit() or ch == "-":
                prefix_chars.append(ch)
            else:
                break
        if not prefix_chars:
            return None
        try:
            return int("".join(prefix_chars))
        except ValueError:
            return None

    @staticmethod
    def _trunc_div_10(val: int) -> int:
        return int(val / 10)

    def _tiers_for_year(self, year: Optional[int]) -> list[dict[str, Any]]:
        cached = self._tiers_cache.get(year)
        if cached is not None:
            return cached
        if year is None:
            tolerances: list[Optional[int]] = [None]
        else:
            tolerances = [3, 6]
            if self.pool.get("decades") is not None:
                tolerances.append(-int(self.pool["decades"]))
            tolerances.append(None)

        tiers: list[dict[str, Any]] = []
        slice_years = self._slice_years
        slice_anywhere = self._slice_anywhere
        phase_order = self._phase_order
        phases = self.phases
        year_decade = self._trunc_div_10(year) if year is not None else 0

        for tol in tolerances:
            if tol is None:
                eligible = list(phase_order)
                occurrences = sum(self.by_year.values()) + self.unknown_year_count
            elif tol < 0:
                max_dec = -tol
                eligible = [
                    i
                    for i in phase_order
                    if slice_anywhere[i]
                    or (slice_years[i] is not None and abs(self._trunc_div_10(slice_years[i]) - year_decade) <= max_dec)
                ]
                occurrences = sum(
                    cnt for yr, cnt in self.by_year.items() if abs(self._trunc_div_10(yr) - year_decade) <= max_dec
                )
            else:
                eligible = [
                    i
                    for i in phase_order
                    if slice_anywhere[i]
                    or (slice_years[i] is not None and abs(slice_years[i] - year) <= tol)
                ]
                occurrences = sum(cnt for yr, cnt in self.by_year.items() if abs(yr - year) <= tol)

            required = (float(occurrences) * float(self.fortnight_ms) / self.cycle_ms) if self.cycle_ms > 0.0 else 0.0
            healthy = bool(eligible) and float(len(eligible)) >= required
            if healthy or not eligible:
                round_ms = self.fortnight_ms
            else:
                round_ms = max(
                    3_600_000,
                    int(math.floor(float(len(eligible)) * self.cycle_ms / float(max(1, occurrences)))),
                )
            tiers.append(
                {
                    "indices": eligible,
                    "places": [phases[i] for i in eligible],
                    "round_ms": round_ms,
                    "healthy": healthy,
                }
            )

        first_healthy = next((idx for idx, t in enumerate(tiers) if t["healthy"]), max(0, len(tiers) - 1))
        result = tiers[first_healthy:]
        self._tiers_cache[year] = result
        return result

    def _phase_at(self, time_ms: int, period_ms: int) -> int:
        mod_time = time_ms % period_ms
        return ((mod_time * self.scale) // period_ms + self.start) % self.scale

    def pick(self, used: set[int], year: Optional[int], now_ms: int, since_ms: int) -> int:
        if len(used) >= len(self.phases):
            used.clear()
        tiers = [t for t in self._tiers_for_year(year) if t["indices"]]
        origins: list[int] = []
        for tier in tiers:
            indices: list[int] = tier["indices"]
            places: list[int] = tier["places"]
            round_ms: int = tier["round_ms"]
            beginning = self._phase_at(since_ms, round_ms)
            ending = self._phase_at(now_ms, round_ms)
            if now_ms <= since_ms:
                span = 0
            elif now_ms - since_ms >= round_ms:
                span = self.scale
            else:
                span = (ending - beginning) % self.scale
            lookback = (min(self.day_ms, round_ms) * self.scale) // round_ms
            origin = next((i for i, p in enumerate(places) if p >= beginning + 1), len(places))
            origins.append(origin)
            count = len(indices)
            for step in range(count):
                idx = (origin + step) % count
                distance = (places[idx] - beginning) % self.scale
                eff_dist = self.scale if distance == 0 else distance
                if eff_dist > span:
                    break
                cand = indices[idx]
                if cand not in used:
                    used.add(cand)
                    return cand
            for step in range(1, count + 1):
                idx = (origin - step + count * 2) % count
                if ((beginning - places[idx]) % self.scale) >= lookback:
                    break
                cand = indices[idx]
                if cand not in used:
                    used.add(cand)
                    return cand

        for tier_idx, tier in enumerate(tiers):
            indices = tier["indices"]
            count = len(indices)
            for step in range(1, count + 1):
                idx = (origins[tier_idx] - step + count * 2) % count
                cand = indices[idx]
                if cand not in used:
                    used.add(cand)
                    return cand
        return 0


def build_audio_overlay(
    program: dict[str, Any],
    pools: dict[str, list[dict[str, Any]]],
    video_index: int,
    channel: str,
    seed: str,
) -> list[audio_cue]:
    # build shuffled decade soundtrack cues for silent film and slideshow channels
    yr = advertisement_plan.parse_year(program.get("year"))
    decade_key = f"{(int(yr / 10) * 10)}s" if yr is not None else None
    pool = list(pools.get(decade_key, [])) if decade_key else []
    if not pool:
        pool = list(pools.get("default", []))
    if not pool:
        return []
    rng = broadcast_random(f"{channel}-audio-{video_index}-{seed}")
    if len(pool) > 1:
        for idx in range(len(pool) - 1, 0, -1):
            swap_idx = rng.next_index(idx + 1)
            pool[idx], pool[swap_idx] = pool[swap_idx], pool[idx]
    prog_dur_ms = int(program["duration"]) * 1000
    elapsed = 0
    cues: list[audio_cue] = []
    for idx in range(len(pool) * 3):
        if elapsed >= prog_dur_ms:
            break
        track = pool[idx % len(pool)]
        dur = track.get("duration")
        if dur is None:
            continue
        dur_f = float(dur)
        if not math.isfinite(dur_f) or dur_f <= 0.0:
            continue
        end_ms = elapsed + int(round(dur_f * 1000.0))
        cues.append(audio_cue(track=track, start_ms=elapsed, end_ms=end_ms, media_start=0.0, volume=1.0, fade=0.0))
        elapsed = end_ms
    return cues


def pick_bump_track(
    bump: dict[str, Any],
    pool: list[dict[str, Any]],
    break_index: int,
    seed: str,
) -> Optional[tuple[dict[str, Any], float]]:
    # pick deterministic station-break background track and starting offset
    if not pool:
        return None
    slide_with_track = next((s for s in bump.get("slides", []) if s.get("track") is not None), None)
    if slide_with_track is not None:
        matched = next((t for t in pool if t.get("filename") == slide_with_track.get("track")), None)
        if matched is not None:
            raw_at = float(slide_with_track.get("trackAt") or 0.0)
            offset = raw_at if (0.0 < raw_at < 10.0) else 0.0
            return matched, offset
    rng = broadcast_random(f"{bump['id']}-audio-{break_index}-{seed}")
    chosen = pool[rng.next_index(len(pool))]
    return chosen, math.floor(rng.next_float() * 60.0)


def build_bump_presentation(
    channel_bump: Optional[dict[str, Any]],
    platform_bump: Optional[dict[str, Any]],
    channel_pool: list[dict[str, Any]],
    platform_pool: list[dict[str, Any]],
    break_index: int,
    seed: str,
) -> tuple[list[slide_cue], list[audio_cue]]:
    # compute slide timings and faded bumper audio cues for station breaks
    slides: list[slide_cue] = []
    audios: list[audio_cue] = []
    cursor = 0 if channel_bump is None else 3500
    for bump, pool in ((channel_bump, channel_pool), (platform_bump, platform_pool)):
        if bump is None:
            continue
        start = cursor
        for idx, slide in enumerate(bump.get("slides", [])):
            text = slide.get("text", "")
            end = cursor + bump_deck.slide_duration_ms(text) + (1000 if idx == 0 else 0)
            slides.append(slide_cue(text=text, start_ms=cursor, end_ms=end))
            cursor = end
        cursor += 1000
        picked = pick_bump_track(bump, pool, break_index, seed)
        if picked is not None:
            track, media_start = picked
            audios.append(
                audio_cue(track=track, start_ms=start, end_ms=cursor, media_start=media_start, volume=0.3, fade=2.0)
            )
        if channel_bump is not None and bump.get("id") == channel_bump.get("id") and platform_bump is not None:
            cursor += 300
    return slides, audios


@dataclass
class _schedule_entry:
    kind: str
    program: Optional[dict[str, Any]]
    program_index: Optional[int]
    advertisement: Optional[dict[str, Any]]
    slides: list[str]
    slide_cues: list[slide_cue]
    audio_cues: list[audio_cue]
    offset_ms: int
    duration_ms: int


@dataclass
class _broadcast_cycle:
    start_ms: int
    length_ms: int
    entries: list[_schedule_entry]


@dataclass
class _ad_carry:
    from_ms: Optional[int] = None
    recent: list[tuple[int, int]] = field(default_factory=list)


class _version_state:
    """maintains forward and backward schedule cycles for one manifest version."""

    def __init__(
        self,
        pointer: dict[str, Any],
        manifest: dict[str, Any],
        platform: Optional[dict[str, Any]],
        details_map: dict[int, str],
        channel_desc: str,
        audio_base: str,
    ) -> None:
        self.pointer = pointer
        self.manifest = manifest
        self.platform = platform
        self.details_map = details_map
        self.channel_desc = channel_desc
        self.audio_base = audio_base
        ads_pool = manifest.get("ads")
        if ads_pool and ads_pool.get("slices"):
            self.ad_plan: Optional[advertisement_plan] = advertisement_plan(
                pool=ads_pool,
                items=manifest["items"],
                block=manifest.get("block"),
                channel=manifest["channel"],
            )
        else:
            self.ad_plan = None
        self.forward: list[_broadcast_cycle] = []
        self.backward: list[_broadcast_cycle] = []
        self.deck_carry = bump_deck()
        self.ad_carry = _ad_carry()

    def airing_at(self, time_ms: int, boundary_ms: Optional[int]) -> airing_result:
        epoch_ms = int(self.pointer["epochMs"])
        if time_ms >= epoch_ms:
            while not self.forward or time_ms >= (self.forward[-1].start_ms + self.forward[-1].length_ms):
                start = (self.forward[-1].start_ms + self.forward[-1].length_ms) if self.forward else epoch_ms
                self.forward.append(self._build_cycle(len(self.forward), start))
            cycle_idx = max(i for i, c in enumerate(self.forward) if c.start_ms <= time_ms)
            cycle = self.forward[cycle_idx]
        else:
            while not self.backward or time_ms < self.backward[-1].start_ms:
                end = self.backward[-1].start_ms if self.backward else epoch_ms
                built = self._build_cycle(-(len(self.backward) + 1), 0)
                self.backward.append(
                    _broadcast_cycle(start_ms=end - built.length_ms, length_ms=built.length_ms, entries=built.entries)
                )
            b_idx = next(i for i, c in enumerate(self.backward) if c.start_ms <= time_ms)
            cycle_idx = -(b_idx + 1)
            cycle = self.backward[b_idx]

        elapsed = time_ms - cycle.start_ms
        entry_idx = 0
        for idx, candidate in enumerate(cycle.entries):
            if candidate.offset_ms <= elapsed:
                entry_idx = idx
            else:
                break
        entry = cycle.entries[entry_idx]
        start_ms = cycle.start_ms + entry.offset_ms
        raw_end = start_ms + entry.duration_ms
        end_ms = min(raw_end, boundary_ms) if boundary_ms is not None else raw_end
        offset_sec = float(time_ms - start_ms) / 1000.0

        is_overlay = bool(self.manifest.get("audioOverlay") is True)
        if entry.kind == "video":
            title = (entry.program or {}).get("title") or "On Air"
            api_kind = "slideshow" if is_overlay else "program"
            desc = ""
            if entry.program_index is not None:
                desc = self.details_map.get(entry.program_index, "")
            if not desc:
                yr = (entry.program or {}).get("year")
                desc = f"{self.channel_desc} ({yr})" if (yr and self.channel_desc) else (self.channel_desc or title)
        elif entry.kind == "bump":
            title = "Station Break"
            api_kind = "break"
            desc = " / ".join(s for s in entry.slides if s) or "Station identification"
        elif entry.kind == "up_next":
            title = "Up Next"
            api_kind = "up_next"
            desc = entry.slides[1] if len(entry.slides) > 1 else "Coming up next"
        else:
            title = "From the Archives"
            api_kind = "ad"
            yr = (entry.advertisement or {}).get("year")
            desc = f"Vintage broadcast break ({yr})" if yr else "Vintage broadcast break"

        airing_id = f"{self.manifest['channel']}:{self.pointer['v']}:{cycle_idx}:{entry_idx}"
        active_audio: Optional[audio_playback_info] = None
        for cue_idx, cue in enumerate(entry.audio_cues):
            resolved = cue.playback_at(offset_sec, f"{airing_id}:audio:{cue_idx}", self.audio_base)
            if resolved is not None:
                active_audio = resolved
                break

        current_slide: Optional[str] = None
        offset_ms_f = offset_sec * 1000.0
        for sc in entry.slide_cues:
            if float(sc.start_ms) <= offset_ms_f < float(sc.end_ms):
                current_slide = sc.text
                break

        prog_in_s = float((entry.program or {}).get("inS") or 0)
        ad_in_s = float((entry.advertisement or {}).get("inMs") or 0) / 1000.0
        media_offset = offset_sec + prog_in_s + ad_in_s

        media_url: Optional[str] = None
        if entry.program is not None:
            media_url = archive_media_url(
                entry.program.get("id"),
                entry.program.get("file") or entry.program.get("mp4"),
            )
        elif entry.advertisement is not None:
            media_url = archive_media_url(
                entry.advertisement.get("tape"),
                entry.advertisement.get("file"),
            )

        gain_raw = (entry.advertisement or {}).get("gainDb")
        ad_gain_db = float(gain_raw) if gain_raw is not None else None

        return airing_result(
            airing_id=airing_id,
            internal_kind=entry.kind,
            api_kind=api_kind,
            title=title,
            description=desc,
            start_ms=start_ms,
            end_ms=end_ms,
            offset_sec=offset_sec,
            media_offset_sec=media_offset,
            program=entry.program,
            advertisement=entry.advertisement,
            slides=entry.slides,
            current_slide=current_slide,
            media_url=media_url,
            ad_gain_db=ad_gain_db,
            audio=active_audio,
            has_audio_overlay=is_overlay and entry.kind == "video",
        )

    def _build_cycle(self, cycle_index: int, start_ms: int) -> _broadcast_cycle:
        manifest = self.manifest
        all_items: list[dict[str, Any]] = manifest["items"]
        first_index = int(self.pointer.get("startIndex") or 0) if cycle_index == 0 else 0
        items = all_items[first_index:]
        seed = f"{self.pointer['v']}.{cycle_index}"
        channel_bumps: list[dict[str, Any]] = manifest.get("bumps") or []
        platform_bumps: list[dict[str, Any]] = (self.platform or {}).get("bumps") or []
        has_bumps = bool(channel_bumps) and bool(platform_bumps)

        is_overlay = manifest.get("audioOverlay") is True
        audio_pools: dict[str, list[dict[str, Any]]] = manifest.get("audioPools") or {}
        if is_overlay:
            channel_audio: list[dict[str, Any]] = []
            for k in sorted(audio_pools.keys()):
                channel_audio.extend(audio_pools.get(k) or [])
        else:
            channel_audio = manifest.get("audio") or []
        platform_audio: list[dict[str, Any]] = (self.platform or {}).get("audio") or []

        entries: list[_schedule_entry] = []
        elapsed = 0
        block_elapsed = 0
        ad_elapsed = 0
        deck = self.deck_carry.clone_state() if cycle_index >= 1 else bump_deck()
        deck.rounds = 0
        carry_from = self.ad_carry.from_ms if cycle_index >= 1 else None
        carry_recent = list(self.ad_carry.recent) if cycle_index >= 1 else []
        used = {idx for idx, _ in carry_recent}
        last_ad_from = carry_from
        recent: list[tuple[int, int]] = []

        def add_entry(
            kind: str,
            duration: int,
            program: Optional[dict[str, Any]] = None,
            program_index: Optional[int] = None,
            advertisement: Optional[dict[str, Any]] = None,
            slides: Optional[list[str]] = None,
            slide_cues: Optional[list[slide_cue]] = None,
            audio_cues: Optional[list[audio_cue]] = None,
        ) -> None:
            nonlocal elapsed
            entries.append(
                _schedule_entry(
                    kind=kind,
                    program=program,
                    program_index=program_index,
                    advertisement=advertisement,
                    slides=slides or [],
                    slide_cues=slide_cues or [],
                    audio_cues=audio_cues or [],
                    offset_ms=elapsed,
                    duration_ms=duration,
                )
            )
            elapsed += duration

        block = manifest.get("block")
        engine = int(manifest.get("engine") or 5)
        epoch_ms = int(self.pointer["epochMs"])

        for idx, item in enumerate(items):
            break_index = first_index + idx
            duration = int(item["duration"]) * 1000
            overlay = (
                build_audio_overlay(item, audio_pools, break_index, manifest["channel"], seed)
                if is_overlay
                else []
            )
            add_entry("video", duration, program=item, program_index=break_index, audio_cues=overlay)
            block_elapsed += duration
            ad_elapsed += duration
            if not has_bumps:
                continue

            if block is not None and idx < len(items) - 1 and block_elapsed < int(block["lengthMs"]):
                rng = broadcast_random(f"{manifest['channel']}-card-{break_index}-{seed}")
                stings: list[dict[str, Any]] = block.get("stings") or []
                sting = stings[rng.next_index(len(stings))] if stings else None
                card_dur = int(sting["lengthMs"]) if sting is not None else int(block["cardMs"])
                sound: list[audio_cue] = []
                if sting is not None and sting.get("track"):
                    track_obj = {
                        "filename": sting["track"],
                        "title": sting.get("title", ""),
                        "artist": sting.get("artist", ""),
                        "license": sting.get("license"),
                    }
                    sound = [
                        audio_cue(
                            track=track_obj,
                            start_ms=0,
                            end_ms=card_dur,
                            media_start=float(sting.get("startMs") or 0) / 1000.0,
                            volume=0.3,
                            fade=0.0,
                        )
                    ]
                next_title = items[idx + 1]["title"]
                add_entry(
                    "up_next",
                    card_dur,
                    slides=["Up next", next_title],
                    slide_cues=[slide_cue(text=next_title, start_ms=0, end_ms=card_dur)],
                    audio_cues=sound,
                )
                block_elapsed += card_dur
                ad_elapsed += card_dur
                continue

            block_elapsed = 0
            at_time = epoch_ms if cycle_index < 0 else (start_ms + elapsed)
            if engine >= 5:
                ch_bump = deck.take(channel_bumps, manifest["channel"], seed, at_time)
            else:
                ch_bump = bump_deck.pick(channel_bumps, break_index, manifest["channel"], seed, at_time)
            pl_bump = bump_deck.pick(platform_bumps, break_index, "spelunkr", seed, at_time)
            if ch_bump is None or pl_bump is None:
                continue

            nxt = items[idx + 1] if idx < len(items) - 1 else all_items[0]
            gap_target = int((self.ad_plan.pool.get("gapMs") if self.ad_plan else None) or 1_200_000)
            if (
                self.ad_plan is not None
                and item.get("offAir") is not True
                and nxt.get("offAir") is not True
                and ad_elapsed >= gap_target
            ):
                now_pt = start_ms + elapsed
                since_pt = last_ad_from if last_ad_from is not None else (now_pt - ad_elapsed)
                sel_idx = self.ad_plan.pick(
                    used=used,
                    year=advertisement_plan.parse_year(item.get("year")),
                    now_ms=now_pt,
                    since_ms=since_pt,
                )
                ad_obj = self.ad_plan.pool["slices"][sel_idx]
                last_ad_from = None
                recent.append((sel_idx, now_pt))

                open_slides, open_audio = build_bump_presentation(
                    ch_bump, None, channel_audio, [], break_index, seed
                )
                add_entry(
                    "bump",
                    5500 + bump_deck.duration_ms(ch_bump),
                    slides=[s.get("text", "") for s in ch_bump.get("slides", [])],
                    slide_cues=open_slides,
                    audio_cues=open_audio,
                )
                add_entry("ad", int(ad_obj["lengthMs"]), advertisement=ad_obj)
                close_dur = 2000 + bump_deck.duration_ms(pl_bump)
                close_slides, close_audio = build_bump_presentation(
                    None, pl_bump, [], platform_audio, break_index, seed
                )
                add_entry(
                    "bump",
                    close_dur,
                    slides=[s.get("text", "") for s in pl_bump.get("slides", [])],
                    slide_cues=close_slides,
                    audio_cues=close_audio,
                )
                ad_elapsed = close_dur
                carry_from = start_ms + elapsed
            else:
                break_dur = 7800 + bump_deck.duration_ms(ch_bump) + bump_deck.duration_ms(pl_bump)
                b_slides, b_audio = build_bump_presentation(
                    ch_bump, pl_bump, channel_audio, platform_audio, break_index, seed
                )
                combined_texts = [s.get("text", "") for s in ch_bump.get("slides", [])] + [
                    s.get("text", "") for s in pl_bump.get("slides", [])
                ]
                add_entry("bump", break_dur, slides=combined_texts, slide_cues=b_slides, audio_cues=b_audio)
                ad_elapsed += break_dur

        if cycle_index >= 0:
            self.deck_carry = deck
            if not recent:
                carry_from = last_ad_from if last_ad_from is not None else start_ms
            cutoff = start_ms + elapsed - 86_400_000
            merged_recent = [(i, t) for (i, t) in (carry_recent + recent) if t >= cutoff]
            self.ad_carry = _ad_carry(from_ms=carry_from, recent=merged_recent)

        return _broadcast_cycle(start_ms=start_ms, length_ms=elapsed, entries=entries)


class channel_schedule:
    """validated, thread-safe channel schedule supporting live airing and upcoming lookups."""

    def __init__(
        self,
        channel_id: str,
        versions: list[tuple[dict[str, Any], dict[str, Any], Optional[dict[str, Any]], dict[int, str]]],
        channel_desc: str = "",
        audio_base: str = default_audio_base,
    ) -> None:
        if not versions:
            raise ValueError("no published schedule version")
        for pointer, manifest, _, _ in versions:
            engine = int(manifest.get("engine") or 0)
            if engine < 1 or engine > 5:
                raise ValueError(f"unsupported schedule engine: {engine}")
            if manifest.get("channel") != channel_id:
                raise ValueError("manifest channel mismatch")
            if manifest.get("version") is not None and int(manifest["version"]) != int(pointer["v"]):
                raise ValueError("manifest version mismatch")
            items = manifest.get("items") or []
            if not items or any(int(it.get("duration") or 0) <= 0 or int(it["duration"]) > 31_536_000 for it in items):
                raise ValueError("invalid program duration in manifest")
            start_idx = int(pointer.get("startIndex") or 0)
            if start_idx < 0 or start_idx >= len(items):
                raise ValueError("invalid starting program index")
            block = manifest.get("block")
            if block is not None:
                stings = block.get("stings") or []
                if int(block.get("lengthMs") or 0) <= 0 or int(block.get("cardMs") or 0) <= 0:
                    raise ValueError("invalid broadcast block")
                if any(int(s.get("lengthMs") or 0) <= 0 for s in stings):
                    raise ValueError("invalid sting duration")
            ads = manifest.get("ads")
            if ads is not None:
                if int(ads.get("gapMs") or 0) < 0:
                    raise ValueError("invalid ad gap")
                for sl in ads.get("slices") or []:
                    if int(sl.get("lengthMs") or 0) <= 0 or int(sl.get("inMs") or 0) < 0:
                        raise ValueError("invalid ad timing")

        sorted_versions = sorted(versions, key=lambda tup: int(tup[0]["v"]))
        self.channel_id = channel_id
        self._lock = threading.Lock()
        self._states = [
            _version_state(ptr, man, plat, det, channel_desc, audio_base)
            for ptr, man, plat, det in sorted_versions
        ]

    def _airing_unlocked(self, time_ms: int) -> airing_result:
        eligible_indices = [
            i for i, st in enumerate(self._states) if int(st.pointer["effectiveAtMs"]) <= time_ms
        ]
        if eligible_indices:
            idx = eligible_indices[-1]
        else:
            idx = min(range(len(self._states)), key=lambda i: int(self._states[i].pointer["effectiveAtMs"]))
        current_v = int(self._states[idx].pointer["v"])
        future_boundaries = [
            int(st.pointer["effectiveAtMs"])
            for st in self._states
            if int(st.pointer["v"]) > current_v and int(st.pointer["effectiveAtMs"]) > time_ms
        ]
        boundary = min(future_boundaries) if future_boundaries else None
        return self._states[idx].airing_at(time_ms, boundary)

    def airing_at(self, time_ms: Optional[int] = None) -> airing_result:
        target_ms = int(round(time.time() * 1000.0)) if time_ms is None else int(time_ms)
        with self._lock:
            return self._airing_unlocked(target_ms)

    def upcoming_at(self, time_ms: Optional[int] = None, count: int = 3) -> list[airing_result]:
        if count <= 0:
            return []
        target_ms = int(round(time.time() * 1000.0)) if time_ms is None else int(time_ms)
        capped = min(count, 100)
        with self._lock:
            current = self._airing_unlocked(target_ms)
            cursor_ms = current.end_ms
            results: list[airing_result] = []
            for _ in range(capped * 8 + 16):
                nxt = self._airing_unlocked(cursor_ms)
                if nxt.internal_kind == "video":
                    results.append(nxt)
                if len(results) >= capped:
                    break
                cursor_ms = max(cursor_ms + 1, nxt.end_ms)
            return results
