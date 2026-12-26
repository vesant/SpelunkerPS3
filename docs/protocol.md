# Spelunkr PS3 Network Protocols (`SPKF` Stream + UDP Auto-Discovery)

This document specifies the two local-network protocols used between the cross-platform Python server (`server/`) and the native PS3 `PSL1GHT` client (`ps3/`).

---

## 1. UDP LAN Auto-Discovery Protocol (Port `8787/udp`)

Eliminates manual IP configuration when DHCP leases change on home routers.

### 1.1 Discovery Request (PS3 -> LAN Broadcast)
* **Transport:** UDP IPv4 datagram (`SO_BROADCAST` enabled).
* **Destinations:** both `255.255.255.255:<port>` and the directed subnet broadcast `<ps3_subnet_broadcast>:<port>` (default port `8787`).
* **Payload (UTF-8 ASCII, single line):**
  ```text
  SPELUNKR_DISCOVER_V1|PS3|SPELK0001
  ```
* **Retry schedule on PS3 boot / reconnect:** up to 3 attempts spaced by ~900 ms (total ~2.7 s) when `server_host=auto` or when cached `last_server_host` fails `GET /api/health`.

### 1.2 Discovery Response & Periodic Beacon (Server -> PS3 / LAN)
* **Transport:** UDP IPv4 datagram from port `8787`.
  * Direct unicast reply to `(client_ip, client_port)` immediately upon receiving `SPELUNKR_DISCOVER_V1...`.
  * Optional periodic LAN broadcast beacon every 10 seconds to `<lan_broadcast>:8787` so a booting PS3 can also catch passive announcements.
* **Payload (UTF-8 JSON, single line, `< 256` bytes):**
  ```json
  {"magic":"SPELUNKR_HERE_V1","host":"192.168.31.239","port":8787,"os":"windows","name":"DESKTOP-PC"}
  ```
* **Server Multi-NIC Selection Rule:** when replying to a unicast discovery packet from `client_ip`, the server determines `host` by opening a temporary non-sending UDP socket connected to `(client_ip, 8787)` and reading `getsockname()[0]`. This guarantees returning the physical LAN IPv4 reachable by the PS3 instead of virtual adapters (WSL2, Hyper-V, Docker, VPN).
* **Passive PS3 Registration:** whenever the server receives `SPELUNKR_DISCOVER_V1` or an HTTP request carrying `User-Agent: SpelunkrPS3/*`, it records `client_ip` in its in-memory known-PS3 registry (exposed via `/api/health` and `/api/ps3/discover` for zero-config FTP deployments).

---

## 2. Binary A/V Stream Protocol `SPKF` (`GET /api/channels/{id}/stream`)

### 2.1 HTTP Transport
* **Endpoint:** `GET /api/channels/{id}/stream?start=live&w=640&h=360&fps=25&q=6`
* **Client Request Version:** `HTTP/1.0` (prevents `Transfer-Encoding: chunked` framing overhead on raw stream sockets; client also includes minimal `chunked` fallback if an intermediate proxy forces `HTTP/1.1`).
* **Response Headers:**
  * `Content-Type: application/octet-stream`
  * `Cache-Control: no-store, no-cache, must-revalidate`
  * `Connection: close`

### 2.2 Packet Header (16 Bytes Fixed, Big-Endian / Network Byte Order)

PowerPC64 (Cell PPU on PS3) is natively **big-endian**, so all multi-byte integers in `SPKF` match native PS3 byte order without byte-swapping.

```text
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|      'S'      |      'P'      |      'K'      |      'F'      |  Bytes 0..3
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|     type      |     flags     |           reserved            |  Bytes 4..7
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                            pts_ms                             |  Bytes 8..11
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                          payload_len                          |  Bytes 12..15
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                     payload (payload_len B)                  ...
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

| Offset | Size | Type | Field | Description |
| :--- | :--- | :--- | :--- | :--- |
| `0` | `4` | `char[4]` | `magic` | Exact ASCII bytes `0x53 0x50 0x4B 0x46` (`"SPKF"`). |
| `4` | `1` | `uint8` | `type` | Packet payload type (`0x01`, `0x02`, `0x03`, `0xFF`). |
| `5` | `1` | `uint8` | `flags` | Bitflags (`0x00` default; `0x01` key/boundary hint). |
| `6` | `2` | `uint16 BE` | `reserved` | Always `0x0000`. |
| `8` | `4` | `uint32 BE` | `pts_ms` | Monotonic presentation timestamp in milliseconds since stream connection start (`0` at stream open). |
| `12` | `4` | `uint32 BE` | `payload_len` | Exact byte length of payload immediately following byte `15` (max sanity cap `2_097_152` bytes on client). |

### 2.3 Payload Types

1. **`0x01` — Video Frame (Baseline JPEG):**
   * Complete single baseline JPEG image (`SOI 0xFFD8` ... `EOI 0xFFD9`), `yuvj420p`, non-progressive, resolution `w x h` (default `640x360`, quality `q=6`, `25` fps).
   * Generated either by FFmpeg MJPEG pipe (live program / period ad / slideshow video) or by Pillow card renderer (station break / up-next card / fallback slate).

2. **`0x02` — Audio Block (Raw PCM `s16be` Stereo 48 kHz):**
   * Signed 16-bit big-endian interleaved stereo (`L, R, L, R...`) at **48,000 Hz** (`4` bytes per stereo sample frame).
   * Typical packet size: `2048` stereo sample frames = `8192` bytes (~42.67 ms of audio, matching 8 blocks of PS3 `AUDIO_BLOCK_SAMPLES = 256`).
   * During silent station-break black gaps, zero-filled `s16be` blocks keep the PS3 audio master clock continuous across block transitions.

3. **`0x03` — Metadata Update (UTF-8 JSON):**
   * Sent immediately on stream start and automatically whenever the schedule transitions to the next block (reusing the same TCP connection):
     ```json
     {
       "channel_id": "holiday-spirit",
       "channel_number": 1,
       "channel_name": "HOLIDAY SPIRIT",
       "title": "Crowdsourced Cinema: Home Alone",
       "next_title": "Santa Claus Conquers the Martians",
       "elapsed_sec": 142,
       "duration_sec": 5506,
       "kind": "program",
       "has_audio_overlay": false,
       "audio_label": "",
       "server_time_epoch": 1798295200
     }
     ```
   * `kind` values: `"program"`, `"break"`, `"ad"`, `"up_next"`, `"slideshow"`.

4. **`0xFF` — Stream Error (UTF-8 Plain Text / Short Message):**
   * Sent when upstream media on `archive.org` is unreachable or times out after retries, followed by clean TCP close so the PS3 displays the retry/channel-up-down screen.

### 2.4 A/V Synchronization & Bandwidth Profile
* **Bandwidth at `640x360 @ 25 fps, q=6`:** JPEG frames average ~18–32 KB (~3.6–6.4 Mbps) + PCM audio (`1.536` Mbps) = **~5.1–8.0 Mbps total**, well within PS3 `802.11g` Wi-Fi and `1000BASE-T` Ethernet throughput.
* **Master Clock on PS3:** Audio output (`48,000` Hz stereo ring buffer feeding `libaudio`) drives `audio_clock_ms`. Video frames with `pts_ms + 60 < audio_clock_ms` are dropped before/after decode to prevent drift; frames ahead of `audio_clock_ms` wait up to their scheduled presentation time.
