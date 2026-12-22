# Display

Panel: Visionox RM69220 on DSI-1, 1080x2392, 120/90/60 Hz, brightness 0-4095 (`panel0-backlight`). msm_drm also
reports a "connected" 5120x2560 virtual writeback connector, so pick DSI explicitly. The panel stays black after a
modeset until `bl_power` is 0 (it was 4, powered down); Android's display HAL does this, here the composer VDI does.

## Path

bootanimation / apps → render_service (Skia Vulkan on Turnip, [gpu.md](gpu.md)) → Huawei's composer_host with our DRM
composer VDI → panel. Allocator: Huawei's allocator_host with our buffer VDI.

- VDIs: sheng's (`platform/qcom/display`; the PC builds from `compat/display`, a copy: change both), changed for one DSI panel:
  any even width, one full-width plane (sheng's left/right split squeezed ours), `bl_power=0` when the backlight goes
  on. render_service needs `persist.rosen.disableddgr.enabled=1` (DDGR wants Huawei-only extensions).
- Direct scanout of one full-screen layer is the default (`SHENG_DEFAULT_DISPLAY_ROUTE 2`). Before it, render_service
  (told every layer is client composition) redrew its layer into the framebuffer every frame and imported the buffer
  afresh each time (~9500 imports in minutes, 15-28 fps after a while), and a "black shape" was the framebuffer
  scanned out while still drawn into. Multi-layer frames still take the client path, where the shape could appear.
- Commits are `DRM_MODE_ATOMIC_NONBLOCK` with the GPU fence as the plane's input fence (blocking fallback on EBUSY);
  power-on and test commits block. Until 2026-12-18 only the client path did this: the direct path (every frame)
  polled the fence and committed blocking, which held render_service's composer thread 8.3 ms per frame (p90 16 ms);
  now 4.4 / 8.3 ms, app open 79 -> 87 fps (docs/baseline/2026-12-16-graphics.md, round 2026-12-18). The periodic
  `submit` hilog line (ACE5_DISPLAY) ends with `route=DIRECT|CLIENT busy_total=<EBUSY retries>
  direct_failures=<n>`; scripts/health.sh reads it.
- Present-fence leak (sheng's present-fence-export, found again): Huawei's `libdisplay_composer_service_1.5` dups each
  commit's present fence and then `Move()`s the original without closing it: +100 fds/s while the screen moved
  (limit 32768). `donor/pura70proplus-7.0.0.107/patches/patch-insns.py` NOPs the two Moves after `replyCommandCnt_++`; the library is in the
  /vendor overlay. 26 fds before and after a burst of swipes.
- composer_host's own stats: `/data/local/tmp/sheng-composer-metrics.txt` (mode 666), FRAME_GAPS.

## Android container windows (2026-11-17)

The anco Android guest ([apps.md](apps.md)) draws with Nothing's Adreno driver and QTI gralloc. anco_service_broker's
libdelegator turns each buffer the guest queues into a BufferHandle for the app's HarmonyOS window by calling
`convert_buffer_handle` in `/vendor/lib64/passthrough/libgralloc_priv.z.so` (Kirin's reads Kirin's gralloc handle). Ours,
`platform/qcom/display/gralloc_priv.cpp`, reads QTI's `private_handle_t`. It takes only linear RGB: the guest's UBWC is
off. It hands over the buffer fd, the visible size, Adreno's pitch, and HarmonyOS's format and usage, with no reserved
fds or ints. The buffer VDI's checks also take Adreno's pitch: a wider row aligned to 64 bytes, without our extra backing
rows. Checked: DroiTong's app store page appeared in its window (1080x2392, stride 4352, RGBA_8888). Both log under
ACE5_DISPLAY: the first conversions, every refused handle, and every buffer RegisterBuffer refuses.

## Configuration

- `device/asteroids/display/display_manager_config.xml` (bound over sys_prod's by prep.sh): the camera hole from the device tree's
  `config_mainBuiltInDisplayCutout` (path `M519 47 L562 47 v 43 h -43 Z`, a 43 px square around the punch hole) and
  460 dpi (the donor's 376 vp width). `persist.window.screen.dpi` was 540 and was set to 460 once by hand (persisted).
- Refresh rate setting (as sheng's patch_refresh_policy.py): prep.sh adds `const.settings.refresh_rate_seenable=true`
  and binds a policy where 120 Hz is fixed 120 (strategy 12) without LTPO (`device/asteroids/display/patch-hgm-policy.py`). Settings
  > Display & brightness > Screen refresh rate: Dynamic idles at 60, High holds 120, Standard 60.
- HDR: off. The donor's `const.display.hdr_picture_support` and the AI-HDR switches made Gallery decode into 10-bit
  P010, which Turnip has no format for; prep.sh turns the three off, and `vendor/etc/param/asteroids-graphic.para` sets
  `persist.sys.graphic.hdrimage.enabled` and `hdrvideo.enabled` to 0. The panel has HDR; we use none of it.
- Photos (2026-11-12): the buffer VDI's `GetImageLayout` didn't follow HarmonyOS's convention, and Gallery's decoder
  wrote the chroma elsewhere (green photos). HarmonyOS reads hStride as the sample step and vStride as the row stride
  (`native_image.cpp`), and YUV always as Y, U, V planes whatever the memory order (NV21's plane 2 starts the
  interleaved VU, plane 1 one byte later). Fixed in `platform/qcom/display/buffer_vdi.cpp`; the allocator also accepts usage
  bit 63 ([gpu.md](gpu.md)) and makes NV21, but refuses odd-sized NV21.
- Manual brightness: the composer applied and read back 1000 levels. Auto-brightness: not yet seen working through
  the UI (the light sensor reads, [sensors.md](sensors.md)).
- Screen off powers the panel down (DPMS off, backlight 0); the power key wakes it.

## Boot animation

Picture mode with frames from the donor's boot video (`donor/pura70proplus-7.0.0.107/bootpic`, `make-bootpic.py`), sheng's Vulkan shim
(`libsheng_boot_vulkan.so`, GPU context member at +328 in this donor) through a launcher, and the donor binary patched
to draw full screen (`donor/pura70proplus-7.0.0.107/patches/patch-bootanimation-fullpic.py`). With direct scanout render_service stopped
presenting it after a few frames, so svc/route.sh writes route 0 to `/dev/sheng-display-route-mode` as soon as `/dev`
is up and removes it at desktop up. Why direct scanout stalls it is not known. The first frame takes ~6 s (no shader
cache). `chipset_vsync_service` is missing (software vsync).

## Lock screen and AOD

- After boot (2026-11-12), SceneBoard (which hosts the window manager) died a few seconds after the first screen-off
  and restarted, and its new instance showed the "fake AOD" view (OneMirrorService "not support aod") at full
  brightness, the hour's first digit missing. Not reproduced in three reboots after that day's fixes (memmgr, msdp,
  the motion deadlock), but not closed: init panics the phone when SceneBoard exits 4 times in 240 s, which happened
  once during injected wake/power presses on that view. Watch init's "SceneBoard exits N times" and SceneBoard's pid.
- aod_service is in the service set; AOD itself isn't supported here.

## Planes on this panel (measured 2026-12-21, read-only DRM dump)

Eight planes, all usable on the panel's CRTC:
- **VIG0** (rect0 = plane 86, our `plane`; rect1 = 142): scales up 20x and down 4x, YUV and inline rotation.
- **DMA0–2** (rect0 = 117, 121, 125; rect1 = 129, 134, 138; 125 is our `secondPlane`): RGB only, no scaling.

Every plane has `zpos` 0..6, `alpha` 0..255, `blend_op` (opaque 1, premultiplied 2, coverage 3) and `input_fence`.
UBWC is offered on the 8888, 565 and 1010102 RGB formats (and NV12 on VIG). The full dump is in the graphics notes
(composer-overlay-stage0-1.md).

Overlay composition (default on, gaps L6): frames of up to four full-screen-or-smaller layers go on planes (one scaled or NV12 video layer on VIG, the rest, RGB, on DMA0-2, premultiplied over black), and when the lowest layers cannot, the top ones still go on planes over the client target (mixed composition). Layers with a transform, a mask, per-pixel alpha, a scale beyond the VIG limits or a layout the planes cannot read stay CLIENT. render_service then rarely redraws an Android container app on the GPU; what it does redraw it frees since 2026-12-22 (below). Switches in `/data/asteroids/ubwc`: `ov-off` turns it all off within a second (kill switch), `ov-nomixed` turns mixed composition off, `ov-novideo` keeps video off the planes, `ov-pair` holds test values (0 off, 7/8/9 test modes), `ov-log` writes the frames' layers to `ov-layers.txt`. The Turnip orphan release (L6) is off unless `l6-release` exists. Health shows both.

### Android container video (L22)

Instagram's Reels arrive as QTI YV12, the one app measured. The guest also lists OMX.hisi decoders, not seen in use. At 720 pixels wide its luma pitch is 720 and chroma
pitch is 368. Neither fits Adreno's 64-byte alignment. The broker converts each new handle once,
then registers it again for every frame. The converter repacks to NV12 at a 128-byte aligned pitch.
RegisterBuffer asks the loaded gralloc library to refresh the copy. The converter matches a live
destination by device and inode, holds its cache lock through the copy and uses private source
descriptors and layout. The shared page carries colour and diagnostics only. QTI colour metadata
can change after queueing. Turnip reads the matrix and range when suggesting a YCbCr conversion.

The broker keeps up to 32 slots. It can reuse a matching allocation once only its own source
reference remains. Eviction can leave a cached guest handle with a stale frame, and the slot
limit does not cap render_service imports. Check memory and GPU faults separately (L6, L18).
Run scripts/anco-video-check.sh during uninterrupted playback. It counts successful refreshes,
not panel presentations. Check for persistent unsupported-* files in /data/asteroids/anco-video
and inspect guest log timestamps before attributing errors to a sample. Other guest YUV layouts,
protected content and HDR playback have not been validated.

**2026-12-21, asteroids 76af8c66 (6cbe6d1 including e252c2e).** On-device readback matched the
image. No temporary bindings. Instagram Reels visibly moved and the broker refreshed 29 frames/s in
10-second samples before and after 32 upward swipes spaced four seconds apart. During transitions
the probe saw six new YV12 conversions (720×1280 and 1280×718), all successful, and 25 refreshes/s.
No reject markers, guest dequeue or audio socket errors, native crashes or KGSL page faults appeared
on this boot. Audio had eight sockets. This does not verify audible output or resolve L18 on other boots.

One paused 720×1280 frame compared with the guest YV12 planes, registered to the screenshot
(luma correlation 0.905), gave mean absolute RGB error on 16×16 block averages of 4.57/255 for
BT.709 limited, 12.97 full, 8.65 with Cb/Cr exchanged and 4.79 for BT.601 limited. Range and
chroma order are better distinguished than matrix on this sample.

KGSL ion imports for render_service rose from 62 (235.9 MiB) to 95 (340.1 MiB). After Home and
about 15 seconds idle they held at 91 (300.2 MiB), with 207468 KiB RSS and 7258696 KiB system
MemAvailable. The broker cache does not resolve L6 retention. A longer run is needed to tell
whether these imports plateau.

**YouTube, 2026-12-22 (fixed in 996a219, asteroids 01188e2f).** Black on 76af8c66 while the player's clock ran: the
guest's codec list put Kirin's `OMX.hisi.*` decoders (rank 256) above `c2.android.*` (512). YouTube opened a hardware
codec three times, each closed at once, and no video buffer reached the broker. `build-anco-adreno.sh` now takes the 13
entries out of the two codec lists. MPEG-2 had no other decoder and has none now. Installed image, public video
aqz-KE-bpKQ: `c2.android.vp9.decoder`, 1280x720 YV12, 60 refreshes/s; an Instagram Reel 59. No refusals.
The converter takes RGBA/RGBX/BGRA_8888, RGB_565 and, with even sizes, one layer and no offset, 8-bit QTI YV12 and
the hardware decoder's linear Venus NV12 (0x7fa30c04) and P010 (0x36, 0x7fa30c0a; cut to 8 bits, gaps O10). NV12 is in
use since asteroids 169cd247 (P010 not seen on the phone); `video_test.cpp` checks the layouts on the PC. They are copied too: the decoder leaves 1080
rows in 1088 before the chroma, which our NV12 handle cannot say. It refuses other NV12, NV21, YCbCr_420_888, RGBA_1010102, FP16
and UBWC video, and does not check for UBWC RGB or protected memory. For a video that
does not show, start `anco-video-check.sh 40` first, then open it: its header says how to read the result.

**Who holds render_service's imports.** `scripts/phone-tools/dmabuf-ledger` lists every display dma-buf by inode with its
holders. `scripts/anco-mem-compare.py` splits the imports into live converter slots, other broker buffers, buffers held
elsewhere and buffers only render_service still holds, and says whether each class plateaus over repeated passes.
Take one ledger per pass at the same point (the same videos, Home, 30 s idle), at least four, five with a warm-up. The 32-swipe
run above counted totals only.

Measured 2026-12-22 on 76af8c66 with the codec lists bound (five passes of three YouTube videos, Home, 30 s): no
plateau. 195.9, 236.0, 276.1, 316.2, 356.2 MiB: four full-screen RGBA buffers (40.1 MiB) more each pass, held by
render_service only. The converter's pool stayed at 21 slots, 23.2 MiB, and none of its buffers was among the retained.
CompThread_0 (the GPU Redraw) imports the four within 30 ms, once per opening of the app: three are the Redraw's own
targets (10,526,720 B each), one an app window buffer.

**Client composition leaked every buffer (found and fixed 2026-12-22, L6).** Drawing never drops a Skia surface or image
itself: `~SkiaSurface` / `~SkiaImage` take the raw pointer out and hand its release to a function registered for that GPU
context, so that it runs on the context's thread. For the composer thread, Huawei's `RSRenderComposer::
ContextRegisterPostTask` registers two. The protected context's closure holds `this`. The ordinary context's holds
`weak_from_this()`, but the registration runs from RSRenderComposer's constructor, before any `shared_ptr` exists, so the
weak pointer is empty for good: `lock()` fails, the task is thrown away, and the surface or image stays referenced by
nobody. Uprobes: every call had `ptr=0 ctl=0`, and after Home the three SkSurfaces were still in memory with reference
count 1 while everything around them was freed. `patch-insns.py` makes the second closure the first one's kind (four
instructions; OpenHarmony's RSHardwareThread also captures `this` for both). Skia's own counting still decides when a
buffer goes, on the thread that owns the context: this is not the L6 orphan release.

**Video on a plane (2026-12-22).** `composer_vdi.cpp` puts a linear NV12 layer on VIG with the converter (`csc_v1`) set from
the buffer's metadata page: BT.709 or BT.601, limited or full range. No description, HDR transfer, BT.2020, odd crops and
transforms go to the GPU (a landscape YouTube video is one: rotate 90). Of two videos in a frame the upper gets VIG.
Mixed composition no longer needs an earlier client frame: the test commit uses the last client target or, without one, a
full-screen layer of the same frame as a stand-in (was the `no_client_target` refusal). Colour check: the mixer's
signature (MISR) is a CRC, linear in the pixel bits, so the 10-bit value on screen was solved from flat frames of known
colour (101 values, 83 redundant equations, 0 violated). Six colours over the four matrices came out within 2/1023 of the
ideal in green and blue; the signature does not cover red. Rerun: `ov-misr-yuv` (lines `matrix range Y Cb Cr`, range 1
full 2 limited) with `ov-misr-test`, once per composer_host. A screenshot is composed by the GPU and proves nothing here.

Measured 2026-12-22 (three YouTube videos, Home, 30 s; render_service's imports at Home):

| Build | Passes | Imports |
|---|---|---|
| before (76af8c66) | 5 | 195.9 to 356.2 MiB, +40.1 a pass |
| patch, video kept on the GPU (`ov-novideo`, bind) | 3 | 42.1 MiB each |
| patch and video plane (bind) | 5 | 42.1 MiB each, 82.6 while playing |
| **installed, asteroids a577f476, from a fresh boot** | 5 | 42.1 MiB each, 81.9-82.6 while playing; RSS 144 to 165-170 MiB |

A landscape session goes from 4 full-screen buffers to 7 and back to 4 (it kept the 3 before); Reels swipes and screen
off/on also end at 4. Recents over a playing video was not reached by the injected swipe and is untested.

**GPU faults (L18).** The addresses belong to the Android app, not to render_service. Measured 2026-12-22 with KGSL's
memory events traced for every process: all 567 fault lines (24 YouTube/Home cycles over three boots, no trace events lost)
lie at offset 0x1080 of a live 8192-byte buffer of the container app's RenderThread, and so do all 10 of an older trace. The GPU
had render_service's page table active (RSUniRenderThread's context), so the kernel names render_service. What the buffer
holds is unknown. `scripts/kgsl-fault.sh` and `kgsl-fault-owner.py` trace render_service only and can't see this: their "no
buffer" meant none of render_service's, since arming. An address inside a buffer render_service freed earlier (the
2026-12-21 finding) proves nothing by itself: processes use the same address ranges. The faults don't come from the L6 fix:
they occur with the donor's librender_service too.

Tried and rejected, 2026-12-22: ending each GPU submission with an LRZ cache flush, after Linux 180349b8407f ("drm/msm/a6xx:
Flush LRZ cache before PT switch"; here the GMU firmware switches page tables, so it can't go into the switch). A test
msm_kgsl with a runtime switch, one boot, five cycles per arm, the video on its plane in all 20:

| arm | flushes | fault lines | GPU ms per cycle | median / p95 of render_service batches over 1 ms |
|---|---|---|---|---|
| off | 0 | 124 | 4290 | 4.10 / 9.93 ms |
| on | 5967 | 183 | 4185 | 3.65 / 10.06 ms |
| off | 1 | 88 | 4343 | 3.77 / 9.82 ms |
| on | 6256 | 129 | 4292 | 4.02 / 10.04 ms |

No hangs, but no fewer faults, so the module was taken off again. Also against a late cache write-back: 96 of the 310 distinct
faults (reports of one address within 3 ms counted once) repeat the previous address in a later render_service batch with no
other context's batch in between, and data is written back once. Typically the fault comes about 0.25 ms into a
render_service batch.

Ruled out without a phone test, 2026-12-22: an LRZ buffer address the app leaves in the GPU and Turnip never clears. There is
such a gap in Turnip: `tu_init_hw` sends LRZ_CACHE_INVALIDATE on both pipes (BR and BV) before any LRZ base is written, and
with concurrent binning off (the default) only BR's base registers (GRAS_LRZ_BUFFER_BASE 0x8104, FAST_CLEAR_BUFFER_BASE 0x8106)
are ever zeroed; KGSL's source resets neither at a context switch (the GMU firmware is closed). But the faulting buffer is no
LRZ buffer. The app's drivers (disassembled; libGLESv2_adreno.so is the phone's by hash) make the fast-clear buffer 0x3000 bytes
per layer, its metadata at 0x2000, and GLES rounds the LRZ buffer itself up to 64 KiB. The faulting buffers are 8 KiB, 534 of
567 lines in ones allocated during the trace with KGSL's usage "gl" (438) or "any" (96), and the app's RenderThread allocated no
12 KiB buffer in any trace. What the 8 KiB buffer is, and which register still points at it, is open.

**The clock's date line as coloured blocks (L24).** Found 2026-12-22. The line is an ArkTS card (com.ohos.formrenderservice) whose
nodes render_service draws itself: the clock and text into a 1024x512 layer, the wallpaper effect over the text (UseEffect,
SRC_IN), then a brightness blender that reads the layer back. For that read Skia copies the 934x154 row into a 1024x256
texture and draws from the copy. The command stream of a bad frame has the copy at the top (rows 0-153) and a shader that
samples v = 1 - (y - 282) / 256, the flip for a bottom-left target, so it reads rows 255-104, of which 255-154 were never
written: old memory shows as 16x4 UBWC blocks, zeroed memory as no text. During the unlock animation the same program draws
into a layer that really is bottom-left, with the copy at rows 110-255, and is right. Later top-left frames sample what that left
behind, which is why unlocking seemed to repair the line and opening a folder and going Home broke it.

One program serves both because `GrXferProcessor::addToKey` in the donor's libskia_canvaskit puts the copy's origin in the
program key only if the xfer processor reads the destination; render_service's blender reads it in a fragment processor.
`patch-insns.py` drops that condition (0x61e70c, `cbz w8` to `nop`). Affected programs get new keys, so old entries in
render_service's shader_cache don't match them.

| Skia | home frames after folder and Home, page swipe or unlock | row wrong |
|---|---|---|
| donor, folder and Home | 10 | 10 |
| donor, same, Turnip `sysmem` / `gmem` / `flushall,syncdraw` | 10 / 4 / 5 | 10 / 4 / 5 |
| patched (bind), shader_cache kept | 27 | 0 |
| donor again | 7 | 7 |
| **patched, installed (asteroids 12f28f84), fresh boot**: 25 after folder and Home, 4 page swipes, 4 screen off/on | 33 | 0 |

Ruled out: display planes (render_service's snapshot has it), GMEM and stale bin state, missing cache flushes, the copy itself
(its flag buffer, read from memory, is right for the whole copied area), a stale 2D scissor (good frames have it too).

On that boot (2026-12-22): YouTube, a landscape video (4 screen-size imports to 7 and back to 4) and Reels are right, as are
Settings, Gallery, Music, Video, the browser and the control centre. Five YouTube passes leave render_service with the same 30
imports each time, 43.5 MiB: the 4 screen buffers of the earlier 42.1 MiB and 26 small 132 KiB buffers of SceneBoard's
instead of 15. The GPU faults of L18 are still there (73 lines in the kernel log after 19 minutes).
