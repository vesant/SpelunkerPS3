# Spelunkr Broadcast Contract Notes (Phase 0)

Verified against `https://github.com/fragmede/spelunkr-tv` (`docs/integration.md`, `Sources/SpelunkrCore`, `Tests/SpelunkrCoreTests`) and live read-only HTTP checks on December 26, 2026.

## 1. Upstream HTTP Endpoints and Fallback Order

| Resource | Primary Base / URL | Fallback Base / URL | Notes |
| :--- | :--- | :--- | :--- |
| Broadcast lineup | `https://data.spelunkr.tv/lineup.json` | `https://spelunkr.tv/broadcast/lineup.json` | Primary CDN may return HTTP 403 or HTML challenge to non-browser clients; client must fall back cleanly to `spelunkr.tv/broadcast/` and set `using_backup_catalog = true` when fallback supplies `lineup.json`. |
| Channel manifest | `{base}/manifests/{channel_id}/v{v}.json` | Same relative path on fallback base | Immutable versioned schedule document (`pointer.manifest`). |
| Shared platform bumps | `{base}/{manifest.platform}` | Same relative path on fallback base | Example: `platform/c8a6cfdff043365c.json`. Immutable; cacheable in memory. |
| Program details | `{base}/{pointer.details}` | Same relative path on fallback base | Optional `details/{channel_id}/v{v}.json` containing `items[i].description` parallel to `manifest.items[i]`. |
| Bumper audio base | `lineup.audioBase` (if `https://...`) | `https://audio.spelunkr.tv/bumps/` | Appended with `track.filename` unless `filename` already begins with `https://archive.org/download/`. |
| Program / Ad video | `https://archive.org/download/{enc(id)}/{enc(file_or_mp4)}` | Redirects followed via HTTPS | Each path component (`identifier` and `file` or `mp4`) is RFC-3986 percent-encoded keeping only `A-Za-z0-9-._~` unescaped (including encoding `/` inside `file` if present, matching `ArchiveURL.swift`). |
| Program thumbnail | `https://archive.org/services/img/{enc(id)}` | Local Pillow fallback card | Returns JPEG thumbnail from Internet Archive. |
| Media attribution | `https://archive.org/details/{enc(id)}` | N/A | Source item page on Internet Archive. |

### Path Validation Rule
Relative paths from `lineup.json` and manifests (`pointer.manifest`, `pointer.details`, `manifest.platform`) must be non-empty, must not start with `/`, must not contain `..`, and must only contain `[A-Za-z0-9._/-]`.

---

## 2. Real JSON Schemas Observed (Engine 5)

### 2.1 `lineup.json`
```json
{
  "engine": 5,
  "generatedAt": "2026-12-24T04:19:36.257Z",
  "audioBase": "https://audio.spelunkr.tv/bumps/",
  "channels": [
    {
      "id": "holiday-spirit",
      "name": "HOLIDAY SPIRIT",
      "emoji": "",
      "color": "#1B7A3A",
      "description": "A full channel of Christmas cheer, hand picked by the Spelunkr community.",
      "family": "archive",
      "dial": 1,
      "comingSoon": false,
      "debugOnly": false,
      "audioOverlay": false,
      "stats": { "items": 280, "videoSeconds": 896738 },
      "versions": [
        {
          "v": 45,
          "manifest": "manifests/holiday-spirit/v45.json",
          "details": "details/holiday-spirit/v45.json",
          "epochMs": 1796422716943,
          "effectiveAtMs": 1796422716943,
          "startIndex": 180
        }
      ]
    }
  ]
}
```
* Filtering: exclude channels where `debugOnly == true` or `versions` is empty (and skip `comingSoon == true` when resolving active streams). Sort ascending by `dial ?? 0`.
* `viewer_count` is not published in the public `lineup.json` feed (`null` / omitted).
* `family` -> Category mapping:
  * `"rewind"` -> `"Rewind"`
  * `"tv-series"` -> `"TV Series"`
  * `"film"` -> `"Movies"`
  * `"archive"` -> `"The Archive"`
  * `"educational"` -> `"Educational"`
  * other / missing -> `"Other"`

### 2.2 Channel Manifest (`manifests/{channel}/v{v}.json`)
* `engine`: integer `1..5` (reject unsupported future engines `> 5`).
* `channel`: string matching `channel.id`.
* `version`: optional integer matching `pointer.v`.
* `items`: non-empty list of `Program`:
  * `id` (Archive identifier), `title` (string), `duration` (int seconds, `1..31536000`, **already trimmed**), `year` (optional string), `file` (optional string), `mp4` (optional string; media file is `file ?? mp4`), `inS` (optional int seconds trim start), `outS` (optional int), `offAir` (optional bool), `mature` (optional bool).
* `bumps`: optional list of `Bump` (`id`, `slides: [{ text, track?, trackAt? }]`, `active?`, `date_range?: [from, to]`).
* `platform`: optional relative path to `PlatformManifest` (`bumps`, `audio?`).
* `block`: optional `BroadcastBlock` (`lengthMs`, `cardMs`, `stings?: [{ lengthMs, startMs?, track?, title, artist, license }]`).
* `ads`: optional `AdvertisementPool` (`slices: [{ id, tape, file, inMs?, lengthMs, year?, anywhere?, gainDb? }]`, `start?`, `gapMs?`, `decades?`).
* `audio`: optional list of `AudioTrack` (`id?`, `file?`, `filename?`, `title?`, `artist?`, `license?`, `duration?`).
* `audioOverlay`: optional bool (observed on slideshow / silent home-movie channels such as `vacation-slides`).
* `audioPools`: optional map `{ "1950s": [AudioTrack, ...], "default": [...] }` used when `audioOverlay == true`.

---

## 3. Deterministic Clock Synchronization Formula (Engine 5)

All broadcast positions are pure deterministic functions of UTC Unix epoch milliseconds (`now_ms`):

1. **Version Selection:**
   * Sort `versions` ascending by `pointer.v`.
   * Pick the last version with `pointer.effectiveAtMs <= now_ms` (or the earliest `effectiveAtMs` if all are in the future).
   * If a newer version (`v > current.v`) has `effectiveAtMs > now_ms`, its earliest `effectiveAtMs` acts as a truncation `boundary_ms` on the current airing's `end_ms`.
2. **PRNG and String Hash (`BroadcastRandom`):**
   * Signed/wrapping 32-bit UTF-16 code-unit hash:
     `h = 0; for code_unit in text.encode('utf-16-le') pairs: h = (h * 31 + code_unit) & 0xFFFFFFFF`
   * Mulberry32 step:
     ```text
     state = (state + 0x6D2B79F5) & 0xFFFFFFFF
     v = ((state ^ (state >> 15)) * (1 | state)) & 0xFFFFFFFF
     v ^= (v + (((v ^ (v >> 7)) * (61 | v)) & 0xFFFFFFFF)) & 0xFFFFFFFF
     rand_float = ((v ^ (v >> 14)) & 0xFFFFFFFF) / 4294967296.0
     ```
3. **Cycle Construction (`buildCycle`):**
   * Cycle `0` starts at `pointer.epochMs` and slices `manifest.items[pointer.startIndex or 0 :]`.
   * Cycles `>= 1` start where the previous cycle ended and use all `manifest.items[0 :]`, carrying `BumpDeck` recent history and 24-hour `AdCarry` recent ad history forward.
   * Cycles `< 0` (when `now_ms < pointer.epochMs`) step backward from `pointer.epochMs` using fresh deck/ad state and `time = pointer.epochMs` for seasonal filtering.
4. **Media Offset Calculation:**
   * `entry_offset_sec = (now_ms - entry_start_ms) / 1000.0`
   * `media_offset_sec = entry_offset_sec + (program.inS or 0) + ((ad.inMs or 0) / 1000.0)`
   * Note: `program.duration` is **already trimmed**; `inS` is added to the seek position only.
5. **Interstitials and Overlays:**
   * **Up-Next Card (`up_next`):** when `hasBumps` (`channelBumps` and `platformBumps` both non-empty), `manifest.block` is present, not the last item in the cycle, and `blockElapsed < block.lengthMs`. Duration is `sting.lengthMs` (chosen with seed `"{channel}-card-{breakIndex}-{v}.{cycleIndex}"`) or `block.cardMs`.
   * **Station Breaks (`break`) and Period Ads (`ad`):** when `blockElapsed` reaches `block.lengthMs` (or no `block`), `blockElapsed` resets to `0`.
     * Slide duration: `max(2500, 1500 + utf16_len(text) * 55)` ms (plus `+1000` ms hold on the first slide of each bump in `BroadcastAudio.presentation`).
     * Standard break duration: `7800 + duration(channelBump) + duration(platformBump)` ms (`3500` ms intro black gap, channel slides + `1000` ms, `300` ms transition, platform slides + `1000` ms, trailing black gap).
     * Ad break (when `adPlan` exists, neither current nor next item has `offAir == true`, and `adElapsed >= (ads.gapMs ?? 1200000)`):
       1. Opening channel bump: `5500 + duration(channelBump)` ms
       2. Period advertisement video: `ad.lengthMs` (from `archive.org/download/{ad.tape}/{ad.file}` at `inMs / 1000.0`, optional `gainDb`)
       3. Closing platform bump: `2000 + duration(platformBump)` ms (`adElapsed` resets to `closeDuration`).
   * **Audio Overlay (`slideshow` / `audioOverlay == true`):**
     * Video plays from `program.mediaURL` while audio is selected deterministically from `manifest.audioPools[decade]` (e.g. `"1950s"`, fallback `"default"`) shuffled with seed `"{channel}-audio-{breakIndex}-{v}.{cycleIndex}"`.
     * In the Spelunkr PS3 API, channels/airings with `manifest.audioOverlay == true` report `kind = "slideshow"` in `/api/catalog` and `/api/channels/{id}/now` so the PS3 HUD and guide indicate overlaid soundtrack playback.
