# Spelunkr PS3 (`SPELK0001`)

Standalone native PlayStation 3 application (`.pkg` for XMB, written in C with `PSL1GHT`) paired with an auto-configuring, cross-platform local proxy/transcoder server (Python + FastAPI + FFmpeg) for **Windows** and **Linux**.

Watches the live synchronized 24/7 broadcast catalog from [Spelunkr TV](https://spelunkr.tv/) and Internet Archive media on a physical PS3 console over your local network — with **automatic firewall configuration**, **UDP LAN server auto-discovery** (no static IP required on the PS3), **automatic PS3 console IP detection** for FTP deployments, and **visible DualShock 3 controls** built directly into every screen.

---

## 1. Architecture Overview

1. **Local Proxy & Transcoder Server (`run_spelunkr.py` + `server/`):**
   * Runs identically on a **normal desktop/laptop PC** or a **dedicated local server** (**Windows 10/11** or **Linux**).
   * Fetches and caches the live Spelunkr Engine-5 schedule (`https://data.spelunkr.tv/lineup.json` with automatic fallback to `https://spelunkr.tv/broadcast/lineup.json`, 15-minute TTL).
   * Computes exact UTC-synchronized broadcast positions (trimmed recordings, station breaks, period advertisements, up-next cards, and decade audio overlays on silent/slideshow channels).
   * Transcodes any Archive stream on-the-fly into the lightweight big-endian **`SPKF`** binary stream (`640x360` baseline MJPEG + `48 kHz` stereo `s16be` PCM + live JSON metadata packets) over plain LAN HTTP (`0.0.0.0:8787`).
   * Answers PS3 **UDP Broadcast Auto-Discovery** probes on `8787/udp` and scans the local `/24` subnet to detect active PS3 consoles (FTP port `21` / webMAN MOD port `80`).
2. **Standalone PS3 Client (`ps3/` -> `dist/spelunkr_ps3.pkg` & `dist/EBOOT.BIN`):**
   * Native 64-bit Cell PPU C99 binary (`APPID: SPELK0001`, Title: `Spelunkr TV`) built reproducibly inside Docker (`ps3dev` / `PSL1GHT`).
   * Automatically discovers the server on boot via UDP broadcast (`server_host=auto`, caching `last_server_host` in `/dev_hdd0/game/SPELK0001/USRDIR/config.ini` and re-discovering automatically if your router changes DHCP leases).
   * Features a 720p/1080p retro-cable channel guide (categories, favorites, live progress bars, thumbnails, D-Pad search keyboard), programmatic PS3 controller badges on every screen, a full **`SELECT` Controls + Server Diagnostics** overlay, and a multithreaded A/V player synchronized to the 48 kHz `libaudio` master clock.

---

## 2. Quick Start — Run the Local Server (One Command)

When launched, `run_spelunkr.py` automatically prepares `server/.venv`, installs Python packages, verifies/installs `ffmpeg`, creates `server/.env`, generates PS3 XMB icons, and idempotently configures **TCP `8787` + UDP `8787`** firewall rules.

### Windows (PowerShell)
```powershell
.\scripts\start_server.ps1
```
*(Optional setup-only check without starting Uvicorn: `.\scripts\setup_windows.ps1`)*

### Linux (Bash)
```bash
chmod +x scripts/*.sh
./scripts/start_server.sh
```
*(Optional setup-only check: `./scripts/setup_linux.sh`)*

### Dedicated Headless Server Options (Docker / `systemd`)
* **Docker Compose (Linux or Windows):**
  ```bash
  cd server
  docker compose up -d --build
  ```
  *(Note: on Linux dedicated servers, you may also set `network_mode: host` in `docker-compose.yml` so UDP broadcast packets preserve raw LAN source IPs).*
* **Linux `systemd` Service:**
  Copy `server/spelunkr-server.service` to `/etc/systemd/system/spelunkr-server.service`, adjust `User` and `WorkingDirectory`, then run:
  ```bash
  sudo systemctl daemon-reload
  sudo systemctl enable --now spelunkr-server
  ```

### Firewall Notes (`8787/tcp` + `8787/udp`)
* **Windows:** `run_spelunkr.py` automatically ensures the physical LAN profile is `Private` and adds inbound rules `Spelunkr PS3 Server TCP 8787` and `Spelunkr PS3 Discovery UDP 8787` (requesting a one-time UAC prompt only if missing).
* **Linux (`ufw` / `firewalld`):**
  ```bash
  sudo ufw allow 8787/tcp && sudo ufw allow 8787/udp
  # or on fedora/rhel:
  sudo firewall-cmd --add-port=8787/tcp --add-port=8787/udp --permanent && sudo firewall-cmd --reload
  ```

---

## 3. Building and Deploying the PS3 App (`.pkg` & `EBOOT.BIN`)

### 3.1 Build via Docker (`ps3dev`)
* **Windows:**
  ```powershell
  .\scripts\build_ps3.ps1 -Clean
  ```
* **Linux:**
  ```bash
  ./scripts/build_ps3.sh --clean
  ```
Outputs are copied to `dist/`:
* `dist/spelunkr_ps3.pkg` — full XMB installable package (`SPELK0001`).
* `dist/EBOOT.BIN` — NPDRM signed executable for fast iterative updates.

### 3.2 Automatic FTP Deploy to PS3 (webMAN MOD / CFW)
With your PS3 turned on in the same LAN (running webMAN MOD or any FTP server on port `21`), the deploy script **automatically finds your PS3's IP on the network**:

1. **First Installation (`.pkg` -> `/dev_hdd0/packages/spelunkr_ps3.pkg`):**
   * Windows:
     ```powershell
     .\scripts\deploy_ftp.ps1 -Mode Pkg
     ```
   * Linux:
     ```bash
     ./scripts/deploy_ftp.sh --mode pkg
     ```
   * On the PS3 XMB, open **Package Manager -> Install Package Files -> PS3 System Storage** and install `spelunkr_ps3.pkg`. After installation, **Spelunkr TV** appears under the **TV/Video Services** column on the XMB (`PARAM.SFO` `CATEGORY=AV`).

2. **Fast Code Updates (`EBOOT.BIN` -> `/dev_hdd0/game/SPELK0001/USRDIR/EBOOT.BIN`):**
   * Windows:
     ```powershell
     .\scripts\deploy_ftp.ps1 -Mode Eboot
     ```
   * Linux:
     ```bash
     ./scripts/deploy_ftp.sh --mode eboot
     ```
   *(If you have multiple consoles or prefer specifying an IP manually, add `-Ps3Ip 192.168.31.141` on Windows or `--ps3-ip 192.168.31.141` on Linux. You can also install `dist/spelunkr_ps3.pkg` offline via a FAT32 USB drive).*

---

## 4. DualShock 3 Controls Reference

All controls are visible inside the PS3 interface via the contextual bottom bar and the full **`SELECT` Controls + Diagnostics** overlay:

| Button | In Channel Guide | In Live Player | In Error / Retry Screen |
| :--- | :--- | :--- | :--- |
| **D-PAD Up / Down** | Navigate channels | Previous / next channel (zapping) | Previous / next channel |
| **D-PAD Left / Right** | Toggle *On Air* / *Up Next* preview | Show HUD & preview *Up Next* | — |
| **L1** | Previous category (`Todos`, `Favoritos`, ...) | Mute / unmute audio | — |
| **R1** | Next category | **Return to live** broadcast | — |
| **Cross (`X`)** | Tune selected channel | Show / hide HUD | Retry + auto-search network |
| **Circle (`O`)** | Clear search/filter (or close overlay) | Close stream & return to Guide | Return to Guide |
| **Triangle** | Add / remove Favorite | Add / remove Favorite | Auto-discover server (UDP) |
| **Square** | Search (name, number, program) | Toggle Details panel (*On Air* + *Up Next*) | Edit server `IP:Port` manually |
| **START** | Refresh catalog now | Pause / resume local playback | Refresh server status |
| **SELECT** | Toggle **Controls + Diagnostics** | Toggle **Controls + Diagnostics** | Open **Controls + Diagnostics** |
| **PS** | Clean exit to XMB | Close stream & exit cleanly | Exit to XMB |

---

## 5. Configuration & Troubleshooting

* **Zero-Config `config.ini`:** Stored on PS3 at `/dev_hdd0/game/SPELK0001/USRDIR/config.ini` (optional initial USB override: `/dev_usb000/spelunkr_config.ini`). Defaults to `auto_discover=1` and `server_host=auto`.
* **PS3 Wi-Fi (`802.11g`) Tuning:** Default `640x360 @ 25 fps, q=6` uses ~5–8 Mbps. If your PS3 is far from the Wi-Fi router and experiences frame drops, edit `config.ini` (or `server/.env`) to `video_fps=20` and `video_q=8` (~3.5 Mbps), or use wired Ethernet.
* **Logs:** PS3 client logs are written to `/dev_hdd0/tmp/spelunkr_ps3.log` (with automatic 256 KB rotation and optional UDP forwarding via `log_udp_host=`).
* **Automated Tests:**
  ```powershell
  cd server
  .\.venv\Scripts\python.exe -m pytest -v
  .\.venv\Scripts\python.exe tests\verify_stream.py --frames 8 --audio 4
  ```
