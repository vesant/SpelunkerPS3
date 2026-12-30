# PS3 Homebrew (PSL1GHT) Black Screen, Freeze & 3-Beep Crash — Root Causes & Verified Fixes

> **Context:** This guide documents the exact real-hardware bugs discovered and fixed while building a native **C + PSL1GHT** app (`Spelunkr TV`, `SPELK0001`, `CATEGORY=AV`) on a physical **PS3 Slim (`CECH-2504B`) running Evilnat 4.93 CFW (Cobra 8.5)** at **1080p (`1920x1080`)**, compiled with `ps3dev` / `PSL1GHT` inside Docker.
>
> You can hand this entire document directly to another AI coding agent so it audits and fixes the same bugs immediately instead of guessing.

---

## Quick Symptom-to-Cause Map

| Symptom on real PS3 | Most likely root cause | Section |
| :--- | :--- | :--- |
| **Black screen immediately on launch, PS button menu does NOT open, holding power takes ~15s to shut down** | RSX / `libgcm` flip deadlock (`gcmGetFlipStatus()` logic inverted, waiting before `videoConfigure()` / `VIDEO_STATE_ENABLED`, missing `g_first_fb` guard, or missing `sysUtilCheckCallback()`) | [§1](#1-rsx--libgcm-flip-deadlock-black-screen--no-ps-menu--15s-shutdown) |
| **Black screen + 3 beeps when shutting down (PPU/LV2 crash)** | `libaudio` crash from dereferencing `audioPortConfig.readIndex` as a pointer instead of advancing blocks sequentially | [§2](#2-libaudio-crash-3-beeps-on-boot--shutdown) |
| **Black screen or hang right after "network initialized" / before UI appears** | `FD_SET` / `select()` overflow with PS3 socket FDs, or blocking network call on main thread before rendering the first splash frame | [§3](#3-socket-hang-before-first-frame-fd_set--select) |
| **App opens cleanly but screen looks frozen / ultra-slow at 1080p** | Drawing pixels/blending directly into uncached RSX VRAM instead of a cached system-RAM shadow framebuffer | [§4](#4-slow-or-frozen-1080p-rendering-direct-vram-writes) |
| **Pressing PS button does nothing or app won't exit cleanly** | Missing `sysUtilRegisterCallback` / `sysUtilCheckCallback()` or wrong module/init order | [§5](#5-required-ps3-module-load--clean-exit-order) |
| **Hard to tell how far boot got** | No immediate first frame + no `/dev_hdd0/tmp/` log file | [§6](#6-on-console-debugging-pattern-mandatory-for-ps3-homebrew) |

---

## 1. RSX / `libgcm` Flip Deadlock (Black Screen + No PS Menu + ~15s Shutdown)

### Why it happens
On real PS3 hardware, **calling `gcmGetFlipStatus()` with the wrong condition locks the main thread forever**:

1. **Inverted return value check (classic bug):**
   - `gcmGetFlipStatus()` returns **`!= 0` while a flip is still pending**, and **`0` when the flip is complete**.
   - If you write `while (gcmGetFlipStatus() == 0)` you spin forever on the very first completed/idle state.
2. **Waiting for a flip before configuring video / before the first flip:**
   - Calling `wait_rsx_flip()` before `videoConfigure()` completes or before `gcmSetFlip()` has ever been called can hang indefinitely.
   - Always guard the wait with a `g_first_fb` flag so the **first frame skips `wait_rsx_flip()`**.
3. **Not waiting for `VIDEO_STATE_ENABLED`:**
   - After `videoConfigure()`, poll `videoGetState()` until `vstate.state == VIDEO_STATE_ENABLED` (with a bounded retry count + `sysUsleep(10000)`).
4. **Infinite wait without `sysUtilCheckCallback()` or timeout:**
   - Always add a bounded spin counter (e.g. `spins < 500`) **and** call `sysUtilCheckCallback()` inside the wait loop so the **PS button / XMB overlay** remains responsive even if a flip stalls.
5. **Alignment & RSX host IO buffer:**
   - `rsxInit()` needs a **1 MB-aligned, 1 MB** host IO buffer allocated with `memalign(1024 * 1024, 1024 * 1024)`.
   - Display framebuffers must be allocated in RSX VRAM with `rsxMemalign(64, pitch_bytes * height)` and mapped via `rsxAddressToOffset(fb, &offset)` before `gcmSetDisplayBuffer(...)`.

### Verified Working Reference Code (`gfx.c`)

```c
#include <malloc.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <stdlib.h>
#include <string.h>
#include <sys/systime.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>

static void *g_host_io = NULL;
static gcmContextData *g_rsx_ctx = NULL;
static u32 *g_fb_ptr[2] = { NULL, NULL };
static u32 *g_ram_fb = NULL;
static u32 g_fb_offset[2] = { 0, 0 };
static int g_cur_fb = 0;
static int g_scr_w = 1280;
static int g_scr_h = 720;
static int g_pitch_px = 1280;
static int g_gfx_ready = 0;
static int g_first_fb = 1;

static void wait_rsx_flip(void)
{
    u32 spins = 0;
    /* gcmGetFlipStatus returns non-zero while pending and zero when complete */
    while (gcmGetFlipStatus() != 0 && spins < 500) {
        sysUtilCheckCallback();
        sysUsleep(200);
        spins++;
    }
    gcmResetFlipStatus();
}

int gfx_init(void)
{
    videoState vstate;
    videoResolution vres;
    videoConfiguration vcfg;
    u32 pitch_bytes;
    int i;

    if (g_gfx_ready) {
        return 1;
    }

    g_host_io = memalign(1024 * 1024, 1024 * 1024);
    if (!g_host_io) {
        return 0;
    }
    if (rsxInit(&g_rsx_ctx, 0x10000, 1024 * 1024, g_host_io) != 0) {
        free(g_host_io);
        g_host_io = NULL;
        return 0;
    }

    if (videoGetState(0, 0, &vstate) != 0) {
        return 0;
    }
    if (videoGetResolution(vstate.displayMode.resolution, &vres) != 0) {
        return 0;
    }

    g_scr_w = (int)vres.width;
    g_scr_h = (int)vres.height;
    pitch_bytes = (u32)g_scr_w * 4u;
    g_pitch_px = g_scr_w;

    memset(&vcfg, 0, sizeof(vcfg));
    vcfg.resolution = vstate.displayMode.resolution;
    vcfg.format = VIDEO_BUFFER_FORMAT_XRGB;
    vcfg.aspect = vstate.displayMode.aspect;
    vcfg.pitch = pitch_bytes;

    if (videoConfigure(0, &vcfg, NULL, 0) != 0) {
        return 0;
    }
    for (i = 0; i < 50; i++) {
        if (videoGetState(0, 0, &vstate) == 0 && vstate.state == VIDEO_STATE_ENABLED) {
            break;
        }
        sysUsleep(10000);
    }

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    for (i = 0; i < 2; i++) {
        g_fb_ptr[i] = (u32 *)rsxMemalign(64, pitch_bytes * (u32)g_scr_h);
        if (!g_fb_ptr[i]) {
            return 0;
        }
        memset(g_fb_ptr[i], 0, pitch_bytes * (u32)g_scr_h);
        rsxAddressToOffset(g_fb_ptr[i], &g_fb_offset[i]);
        gcmSetDisplayBuffer((u8)i, g_fb_offset[i], pitch_bytes, (u32)g_scr_w, (u32)g_scr_h);
    }

    /* cached system-ram shadow framebuffer for fast 2d rendering at 720p/1080p */
    g_ram_fb = (u32 *)memalign(128, pitch_bytes * (u32)g_scr_h);
    if (!g_ram_fb) {
        return 0;
    }
    memset(g_ram_fb, 0, pitch_bytes * (u32)g_scr_h);

    gcmResetFlipStatus();
    g_cur_fb = 0;
    g_first_fb = 1;
    g_gfx_ready = 1;
    return 1;
}

void gfx_begin_frame(u32 clear_argb)
{
    if (!g_first_fb) {
        wait_rsx_flip();
    }
    /* draw clear into g_ram_fb here */
}

void gfx_end_frame(void)
{
    /* copy cached system-ram shadow framebuffer to rsx vram in one sequential burst */
    if (g_ram_fb && g_fb_ptr[g_cur_fb]) {
        const u64 *src64 = (const u64 *)g_ram_fb;
        u64 *dst64 = (u64 *)g_fb_ptr[g_cur_fb];
        size_t words = ((size_t)g_scr_w * (size_t)g_scr_h * 4u) / 8u;
        size_t i;
        for (i = 0; i < words; i++) {
            dst64[i] = src64[i];
        }
    }
    if (gcmSetFlip(g_rsx_ctx, (u8)g_cur_fb) != 0) {
        return;
    }
    rsxFlushBuffer(g_rsx_ctx);
    gcmSetWaitFlip(g_rsx_ctx);
    g_first_fb = 0;
    g_cur_fb ^= 1;
}
```

### Checklist for the Agent to Audit RSX
- [ ] Does `wait_rsx_flip()` check `gcmGetFlipStatus() != 0` (NOT `== 0`)?
- [ ] Does `wait_rsx_flip()` have a bounded retry limit (`spins < 500`) and call `sysUtilCheckCallback()`?
- [ ] Is `wait_rsx_flip()` skipped on the very first frame (`g_first_fb == 1`)?
- [ ] Is `videoConfigure()` called **before** `gcmSetDisplayBuffer()` and followed by polling `VIDEO_STATE_ENABLED`?
- [ ] Is `g_host_io` allocated with `memalign(1024 * 1024, 1024 * 1024)`?
- [ ] Are display buffers allocated with `rsxMemalign(64, pitch_bytes * height)` and converted with `rsxAddressToOffset()`?
- [ ] Does `gfx_end_frame()` call `gcmSetFlip` → `rsxFlushBuffer` → `gcmSetWaitFlip` in that exact order?
- [ ] Are all pixel writes done with `VIDEO_BUFFER_FORMAT_XRGB` and matching `pitch = width * 4`?

---

## 2. `libaudio` Crash (3 Beeps on Boot / Shutdown)

### Why it happens
On real PS3 hardware with PSL1GHT, `audioGetPortConfig(port_num, &cfg)` returned:
```text
audio port config: status=1 read_idx=805371920 port_size=16384 start=0x30020000
```
(`read_idx = 0x30010010`).

If you treat `cfg.readIndex` as a dereferenceable `u64 *` pointer (`*(volatile u64 *)(uintptr_t)cfg.readIndex`), **the thread immediately faults/crashes**, leaving a black screen and causing **3 beeps on power-off**.

### Verified Working Fix
Advance the ring block index **sequentially** on every notify event from `audioCreateNotifyEventQueue`:

```c
static void audio_thread_entry(void *arg)
{
    u32 write_block = 0;
    float *port_base = (float *)(uintptr_t)g_port_cfg.audioDataStart;
    (void)arg;

    while (g_audio_thread_run) {
        sys_event_t ev;
        s32 rc = sysEventQueueReceive(g_notify_q, &ev, 50000);
        if (!g_audio_thread_run) {
            break;
        }
        if (rc != 0) {
            continue;
        }

        /* advance sequentially on each notify event instead of dereferencing readIndex */
        write_block = (write_block + 1u) % AUDIO_BLOCK_8;

        float *dst = port_base + (write_block * 2u * AUDIO_BLOCK_SAMPLES);
        /* fill dst with float32 stereo PCM (256 frames = 512 floats) or memset 0 */
    }
}
```

### Also check
- Call `sysModuleLoad(SYSMODULE_AUDIO);` before `audioInit();`.
- Use `audioPortStart(g_port_num)` only after creating and binding the notify event queue and draining it with `sysEventQueueDrain(g_notify_q)`.

---

## 3. Socket Hang Before First Frame (`FD_SET` / `select()`)

### Why it happens
On real PS3 networking (`netSocket`), socket file descriptor values grow monotonically (`0x44`, `0x84`, `0x12d`, `0x1bf`, ...). Using `FD_SET` / `select()` risks overflowing `SOCKET_FD_MASK` and hanging/corrupting memory right after `network initialized`, which looks like a black screen if it happens before the first UI frame is presented.

### Verified Working Fix
- **Never** use `FD_SET` / `select()` on PS3.
- Put sockets into non-blocking mode (`SO_NBIO = 1`) and use **`netPoll(&pfd, 1, timeout_ms)`** for `connect()`/`send()`, or a timed non-blocking **`netRecv()`** loop with `sysUsleep(2000..5000)` on `NET_EAGAIN` / `NET_EWOULDBLOCK` / `NET_EINTR`.
- Always **render a visible splash/loading frame immediately after `gfx_init()`** — **before** initializing audio, network, or downloading anything — so if later init hangs, you see it on screen instead of staring at a black TV.

---

## 4. Slow or Frozen 1080p Rendering (Direct VRAM Writes)

### Why it happens
Writing individual pixels or alpha-blending directly into RSX VRAM (`g_fb_ptr[i]`) over the CPU bus at `1920x1080` is extremely slow. A few full-screen clears + text + rectangles can stall for seconds per frame.

### Verified Working Fix
1. Allocate one cached system-RAM shadow buffer: `g_ram_fb = memalign(128, pitch_bytes * height);`.
2. Perform **all** 2D drawing (clears, rectangles, blending, text, blits) inside `g_ram_fb`.
3. In `gfx_end_frame()`, perform **one sequential 64-bit copy burst** (`u64 *`) from `g_ram_fb` to `g_fb_ptr[g_cur_fb]`, then call `gcmSetFlip` → `rsxFlushBuffer` → `gcmSetWaitFlip`.

---

## 5. Required PS3 Module Load & Clean Exit Order

Use this exact startup order so the **PS button overlay** works from frame 1 and shutting down / exiting never hangs:

```c
sysModuleLoad(SYSMODULE_SYSUTIL);
sysModuleLoad(SYSMODULE_IO);
sysModuleLoad(SYSMODULE_NET);
sysModuleLoad(SYSMODULE_NETCTL);

sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutil_event_cb, &g_app);
ioPadInit(7);

config_load(&g_app.cfg);
app_log_init(&g_app.cfg);
app_log_line("starting app v%s", APP_VERSION);

if (!gfx_init()) {
    app_log_line("fatal: failed to initialize rsx display");
    ioPadEnd();
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
    return 1;
}
app_log_line("rsx display initialized (%dx%d)", gfx_width(), gfx_height());

/* present a visible frame right away before slow/risky init */
show_loading_screen("Step 1/3: Initializing...", 0.25f);

net_client_init();
player_init(); /* audio + worker threads */
```

And inside the **main loop**, **every single iteration**:
```c
while (!g_app.exit_requested) {
    sysUtilCheckCallback();
    /* poll pad, update state, render frame */
}
```

And in the callback:
```c
static void sysutil_event_cb(u64 status, u64 param, void *usrdata)
{
    app_state_t *st = (app_state_t *)usrdata;
    (void)param;
    if (status == SYSUTIL_EXIT_GAME && st) {
        st->exit_requested = 1;
    }
}
```

---

## 6. On-Console Debugging Pattern (Mandatory for PS3 Homebrew)

When debugging a black screen on a real PS3, **never guess**:

1. **Write a timestamped rotating log to `/dev_hdd0/tmp/<your_app>.log`** (flush by `fopen(..., "a")` + `fprintf` + `fclose` on every line so logs survive a hard crash/power-off).
2. Log every boot milestone in order:
   - `starting app vX.XX`
   - `rsx display initialized (WxH)`
   - `first splash frame presented`
   - `audio port config: status=... read_idx=... port_size=... start=...`
   - `network initialized`
   - `entering main loop`
   - `clean exit requested`
3. Pull the log over **webMAN MOD FTP** (`ftp://<ps3-ip>:21/dev_hdd0/tmp/<your_app>.log`) after every failed test.
4. **Always bump `APP_VER` / `VERSION` in `sfo.xml` and your in-app version string** when building a new `.pkg` so you can confirm the PS3 actually installed and launched the new binary.
5. **Important:** Remember that `SYS_PARAM` / XMB reads `APP_VER` from `PARAM.SFO` (updated by installing `.pkg`), not from `EBOOT.BIN`.

---

## Prompt Snippet You Can Paste to the Other Agent

```text
This PS3 homebrew app (PSL1GHT) is showing a black screen on real hardware (CECH-2504B, Evilnat 4.93 CFW, 1080p).
Please read the troubleshooting guide above and audit our codebase against every section:
1. Check RSX init/flip code (`gcmGetFlipStatus() != 0`, `g_first_fb` guard, `VIDEO_STATE_ENABLED` wait, `memalign(1MB, 1MB)` host IO, `rsxMemalign(64, ...)`, `gcmSetFlip -> rsxFlushBuffer -> gcmSetWaitFlip`, `sysUtilCheckCallback()` inside wait loops).
2. Check if we draw directly to RSX VRAM instead of a cached `memalign(128, ...)` system-RAM shadow framebuffer copied once per frame via `u64*`.
3. Check `libaudio` — make sure we never dereference `audioPortConfig.readIndex` as a pointer; advance `write_block = (write_block + 1u) % AUDIO_BLOCK_8` sequentially on notify events.
4. Check for any `FD_SET` / `select()` calls and replace them with `netPoll()` / non-blocking `netRecv()`.
5. Ensure a visible splash frame is rendered immediately after `gfx_init()` before audio/network init, add step-by-step logging to `/dev_hdd0/tmp/<app>.log` (opened/closed on every line so logs survive crashes), and ensure `sysUtilRegisterCallback` + `sysUtilCheckCallback()` run every loop iteration.
```
