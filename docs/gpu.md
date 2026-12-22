# GPU: Vulkan (Turnip) and GLES (Zink)

Adreno 810 (gen8, chip 0x44010000) on KGSL (Qualcomm's stock msm_kgsl, shmem build). Firmware `gen80300_{sqe.fw,
gmu.bin,zap.mbn}` from the NullDebris blobs.

## Vulkan: Turnip

- Mesa main `0d234946` (2026-11-11) + `turnip-a810-sysmem-ccu.patch` (from the iOS port: on A810 the sysmem caches
  and VPC buffers overflow GMEM and depth tests in sysmem passes read garbage), freedreno/KGSL, cross-built with clang
  against an Alpine aarch64 sysroot (`platform/qcom/gpu/mk-sysroots.sh`). "Adreno (TM) 810", Vulkan 1.4, correct with no TU_DEBUG flags.
- OHOS adaptations: sheng's, applied by `platform/qcom/gpu/port-turnip-ohos.py` (VK_OHOS_native_buffer). It replaces
  `vendor/lib64/passthrough/vulkan.hvgr_v200.so` in the /vendor overlay.
- Our fixes, all in port-turnip-ohos.py:
  - OHOS imports are outside the heap budget (render_service keeps cached imports of closed apps; it frees the rest, measured 2026-12-21, gaps L6; after ~1000 frames every
    allocation failed).
    Swapchain images were charged all the same and never refunded until 2026-12-22 (Swapchains, below).
  - One KGSL mapping per dma-buf (render_service had ~8300 mappings of 4 screen buffers).
  - An import's BO is released once only Turnip and KGSL hold the dma-buf (fdinfo count 2); pinned import memory stays
    at 130-170 MB over 25 app cycles. The orphan scan runs once per BO, at most 4 scans/s (it was a 25-100 ms stall in
    vkAllocateMemory). The VkDeviceMemory objects themselves (a few hundred bytes each) still leak.
  - NV21 imports like NV12 with Cb/Cr swapped (Gallery's decoded photos). Odd-sized 4:2:0 can't be imported.
- No P010 (10-bit YUV) format, so no HDR.
- Test: `history/m2-early/vktri.c` (`--drm` puts frames on the panel).

## GLES: Zink

OpenGL ES 3.2 through HarmonyOS's own EGL (`/system/lib64/libEGL.so`): "zink Vulkan 1.4 (Adreno (TM) 810 ...
MESA_TURNIP)". `platform/qcom/gpu/zink/build-zink.sh` builds OpenHarmony's Mesa fork (third_party_mesa3d 25.0.1, `ea74a63`, which has
the OHOS EGL platform) with sheng's mesa-gallium-egl.patch (`platform/qcom/gpu/zink/sheng`), Zink only; Turnip stays ours. Libraries
under the names the EGL wrapper loads from `/vendor/lib64/chipsetsdk` (libEGL_impl, libGLESv1/v2/v3_impl,
libgallium-25.0.1). `native_gles_check` makes an ES 3 pbuffer context and reads a pixel back.

- Emulated TLS: libgallium must export the emutls runtime (dri.sym.in) and keep it preemptible (dri.dyn), or the GLES
  libraries see no context (glGetString crashes or returns NULL).
- Rotation (2026-11-13): kopper asked for preTransform = currentTransform, so every buffer claimed a rotation Zink never
  did and web pages didn't turn; now identity. On resize kopper recreated the swapchain at the old size, undoing
  ArkUI's resize; now at currentExtent. With identity and a 90/270 hint the swapchain layer adds usage bit 63
  (Huawei's "rotated for the display subsystem"), which the buffer VDI now accepts.
- EGLImages from native buffers (2026-11-13): Zink offered dma-buf import only if sheng's `/dev/sheng_dmabuf_sync`
  existed (for kernels without dma-buf sync-file ioctls; ours has them). build-zink.sh reports it available on 5.20+
  and lets the decoder's usage bit through. `native_eglimage_check` imports RGBA, NV12 and decoder NV12: all OK. Videos
  play in the browser.

## Changing a Mesa patch

`fetch-sources.sh` applies `patches/*.patch` only when it fetches a tree. `build-turnip.sh` and `build-zink.sh` therefore run
`build/sync-patched-tree.sh` first, which moves an existing tree from any committed version of the patch to the current one (before
2026-12-22 the build succeeded and shipped the old driver). A tree with other edits stops the build and is left alone.

## Swapchains (gaps L25, 2026-12-22; tested on the PC and the phone; in asteroids.img 57f29e4f)

- Turnip: `tu_ohos_import_image` marked its memory as a native-buffer import only after vkAllocateMemory had charged it
  to the heap budget; freeing skipped the refund for marked memory. 5 images of 10 MB per swapchain against a budget
  of 8.97 GB: after about 172 swapchains the process could allocate nothing. The buffer now goes in with the allocation
  (`VkNativeBufferOHOS` in its pNext) and is never charged; `heap_charged` on each memory object decides the refund.
- zink/kopper, for a swapchain or image that is really refused: a failed vkCreateSwapchainKHR has still retired the old
  swapchain, so the next one doesn't name it (`retired`); a frame without an image is lost, logged ("kopper: window ...
  has no swapchain image: frame lost, trying again at the next one"), and eglSwapBuffers returns EGL_FALSE with
  EGL_BAD_ALLOC, where it always said EGL_TRUE before; the next frame makes the swapchain again. Old swapchains are no
  longer leaked when a window has several or closes (the first of these is an upstream bug too).
- Tests, on the PC under qemu with the built libraries, a fake `/dev/kgsl-3d0` and a fake swapchain layer (no GPU: they
  count images and frames, not pixels): `platform/qcom/gpu/tests/run-turnip.sh` (budget, unfinished frames) and `run-zink.sh` (400 new sizes,
  400 new windows, refused images, refused memory, lost surface). The libraries before the fix crash in them at the
  addresses in the browser's reports.

- Phone, 2026-12-22, a local page in the browser that goes in and out of full screen (3 swapchains per round trip), swapchains counted
  from kgsl's trace (5 imports each). Image's libraries: crash at 186 and at 188 swapchains, 97-99 % of the budget charged
  by the trace's count, 5 images live, the reports' stack. Fixed libraries, bound for one boot: 571 by full screen, 279 by 100 tabs opened and closed,
  78 by a video going to landscape full screen and by Home and back; same process, 5-15 images live, no crash, picture right.
  render_service's imports (L6) flat over five YouTube passes (31, 52.10 MiB each: 42.1 plus SceneBoard's small buffers
  plus one 8.6 MiB frame of the browser in the background, which the image's libraries keep now and then as well).
  L18's page faults at their usual rate (42 lines in five passes; 17 in two with the image's libraries).
  Not covered on the phone: a really refused swapchain (PC only), other apps with their own GL or Vulkan window.
- In the image 57f29e4f: 238 swapchains, no crash, but one burst of GPU page faults on a freed swapchain image (gaps L26). b1754840 (installed 2026-12-22) has the fix: 301 with the heavy page, 0 browser faults.
- Window images destroyed while the GPU draws into them (gaps L26). The swapchain layer destroys the presented images of the
  old swapchain inside vkCreateSwapchainKHR (all five if none is acquired). `IsFencePending` should spare the unfinished ones; it compares
  `SyncFence::Wait(0)` with -1, but a timeout returns -ETIME (donor binaries: `cmn w0, #1` at 0xa72c of
  libvulkan_swapchain.so; `neg w0, w8` with 62 in libsync_fence). A frame presented to a swapchain already replaced goes
  through the same check. Turnip then unmapped the image at once. Now the buffer of a `VkNativeBufferOHOS` image
  is marked (`free_when_idle`) and freed with IOCTL_KGSL_GPUOBJ_FREE on the last submitted timestamp; if the kernel
  refuses, the driver waits for the GPU and says so. Memory an app frees itself with vkFreeMemory is freed at once, as before.
- In a kgsl trace such an image ends with `kgsl_mem_timestamp_free`, not `kgsl_mem_free`: ledgers must count both.
- `run-turnip.sh` covers it: the fake KGSL keeps submissions unfinished, looks for each buffer's address in the submitted
  commands, and counts buffers unmapped while in use (3 of 3 before the fix, 0 after). Not covered: two busy queues in one
  device (the fence variant of the call; our GPU offers one graphics queue).
- Phone, 2026-12-22, one boot with the fixed driver (009b7be9) against the image's (4063b185), same page and taps, counted from
  kgsl's trace (the kernel log drops fault lines when there are many):

  | driver | page | swapchains | browser fault bursts (faults) | freed late | destroyed with the frame pending |
  |---|---|---|---|---|---|
  | image's | light | 940 | 0 | 0 | not probed |
  | image's | heavy | 312 + 320 | 3 + 6 (4922 + 10469) | 0 | not probed + 7, 6 of them faulted |
  | image's | light, heavy tabs open | 104 | 4 (7405) | 0 | 4, all faulted |
  | fixed | light, heavy tabs open | 942 | 0 | 2283 | 17, none faulted |
  | fixed | heavy | 642 | 0 | 1722 | 16, none faulted |

  Five live images throughout, no trend in heap_used (110-200 MB with either driver when the heavy tabs are open), no GPU hang or
  refused deferred free, no crash report. render_service's imports at the desktop's 19 (42.09 MiB) after five YouTube passes and
  after screen off and on; closing the browser gave back all its GPU memory. render_service itself never needed a late free; its L18 faults
  stay (80 lines in ten YouTube passes).
- Window images still freed at once are those whose own device was idle: 3103 with nothing pending, 786 with only other processes' work
  pending (render_service has its own mapping), 10 whose batch had finished before the trace said so, and 6 with a browser batch submitted
  14-121 us before, its number not yet visible to the thread that frees. That batch can't use the image: a destroyed image
  is one already presented, and presenting comes after its own submit has returned. None of the six faulted.
- faultlogger keeps the newest 10 crash reports per app: provoking crashes pushes older reports out.

## Memory

render_service's GPU memory is a pool of large blocks (6-48 MB) that grows and gives back (167-286 MB over 20 min);
its heap levels off near 100 MB. Not a leak (stress 4, 2026-11-13).

## Open

- Turnip's pipeline disk cache for render_service (first Control Center open compiles four pipelines, one 74 ms frame).
- Turnip's rendering mode on A810 (GMEM vs sysmem, UBWC) for GPU-heavy apps ([performance.md](performance.md)).
- KGSL allocation: each 48 MB block costs ~19-40 ms (4K pages cleared and cache-cleaned); a pooled KGSL build would fix it.
- GPU frequency shows "unavailable" in DevInfo: it reads a Huawei interface, not KGSL's devfreq.

## Sources

The two Mesa trees on the PC (`~/harmony-build/m2/mesa`, `mesa-ohos`) are recorded as a base commit plus one diff each,
checked to recreate them exactly (2026-11-15):

- Turnip: Mesa main `0d234946736de1f290f31eba328b1385be949afc` (gitlab.freedesktop.org/mesa/mesa) +
  `platform/qcom/gpu/patches/turnip-asteroids.patch` (the A810 sysmem CCU commit, port-turnip-ohos.py's sections and
  tu_ohos.*).
- Zink and EGL: OpenHarmony's third_party_mesa3d `ea74a6339917390657db153cb9792f9ccac9f5ae` (gitee.com/openharmony) +
  `platform/qcom/gpu/patches/zink-ohos.patch` (sheng's mesa-gallium-egl.patch and our window platform fixes).

Cross file: `platform/qcom/gpu/aarch64-ohos.ini`.
