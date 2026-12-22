# Video decoding and encoding

Hardware H.264 and HEVC, both ways, and VP9 decoding, through HarmonyOS's own path (AVCodec → HCodec → the codec HDI's OMX core →
Qualcomm's msm_video), beyond sheng (who has none). Before: av_codec offered the donor's `OMX.hisi.video.decoder.*`,
Huawei's `libomxvdec.so` failed to load, and it fell back to software; it had no video encoder at all, hardware or
software, so the camera couldn't record.

## Decoding

- msm_video: `/dev/video32` (decoder: H.264/HEVC/VP9/HEIC in, NV12 out) and `/dev/video33` (encoder), V4L2 stateful
  M2M, DMABUF only (from `/dev/dma_heap/system`). Firmware `vpu20_2v.mbn` from Android's vendor_b, in our
  `/vendor/firmware` (staged on the PC in hmos-stage, not in git). `platform/qcom/media/v4l2_probe.c`, `v4l2_decode_test`.
- `platform/qcom/media/omx_core.c` is our `libOMX_Core.z.so` (in the /vendor overlay); its two components, under the hisi names,
  wrap `platform/qcom/media/v4l2dec.c`. Frames are copied (with dma-buf cache syncs) into HCodec's SurfaceBuffers. Output
  `eColorFormat` is a GraphicPixelFormat (24 = NV12). Runs inside av_codec_service (uid media). hilog tag `asteroids_omx`.
- Elsewhere: HarmonyOS's ueventd gives `/dev/video*` to camera_host 0660, so svc/booted.sh opens 32 and 33 once the
  desktop is up; the allocator VDI allows `BUFFER_USAGE_VIDEO_DECODER`; HEVC config buffers are held only when they
  carry no picture.
- Results (`native_video_decode_check`, frame 30 bit-identical to software): H.264 720p 433 fps (software 476), HEVC
  1080p 233 fps (software 107), 150/150 frames; the copy costs 0.24 ms (720p) and 0.52 ms (1080p) per frame.
- VP9 (on the phone since 2026-12-22, asteroids 169cd247; gaps O9): HarmonyOS's HCodec has no VP9: its codec roles end at VVC, which
  msm_video cannot decode. `add-vp9-capability.py` adds `OMX.hisi.video.decoder.vp9` with the VVC role to the capability list
  (`hdf_default.hcb`), and instruction patches in `libhcodec.z.so` (`patch-insns.py`) name that role `video/vp9` and
  keep it off the VVC profile tables. `/data/asteroids/no-hcodec-vp9` and a reboot bring the donor's list back. Profile 0, up to 4096x4096, 6 instances. Software VP9 stays behind it.
  Measured: 300/300 frames at 1080p, 224-239 fps, 360/360 with size changes, frame 30 bit-identical to ffmpeg. **In 169cd247
  an app gets it by name only**: HCodec's role-to-MIME table says "video/vpc" there, so AVCodec finds no hardware decoder for
  `video/vp9`. The fix (two more instructions, 6518097) worked on the phone as a bind mount and needs the next image.
- Size changes in mid-stream: the driver hands out the old size's remaining frames, the last one marked, before its output
  queue may be remade; `v4l2dec.c` now waits for that mark. Before, it remade the queue at the event and lost those frames.
  `v4l2dec_host_test.c` runs the wrapper against a model of the driver on the PC, as part of the build.
- 10-bit streams: the driver gives P010 only; `omx_core.c` cuts it to 8-bit NV12, with a warning in hilog (gaps O10).
- Test clips go into the gallery with `mediatool send <file>` (in the HarmonyOS root).
- Videos play in the browser ([gpu.md](gpu.md), EGLImages).

## Encoding (2026-11-16)

Huawei's Camera app records 1080p30 HEVC (or H.264 with its "High efficiency format" off) with sound, and the clips
play in the gallery. The same OMX core has two more components, `OMX.hisi.video.encoder.avc` and `.hevc`, on
`platform/qcom/media/v4l2enc.c` (msm_video's encoder, `/dev/video33`): NV12 or NV21 in, Annex-B out.

No codec HDI service was needed: av_codec_service runs the codec HDI in passthrough (as for decoding), and the donor's
capability list (`/chip_prod/etc/hdfconfig/hdf_default.hcb`) already names both encoders, 144×144 to 4096×4096,
10 kbit/s to 100 Mbit/s. The codec HDI drops a component whose device path doesn't exist, and the encoders' is
`/dev/vcodec_venc` (`GetGroupCapabilities() access /dev/vcodec_venc failed, ignore`): `asteroids-desktop.cfg` links it
to `/dev/video33` at post-fs-data, before any media service starts (av_codec_service builds its list once).
`codec_image_service` and `codec_component_manager_service` missing from hdf_devmgr (the errors in hilog) are the image
codec and the IPC form of the manager; HCodec uses neither.

- Frames: HCodec gives every encoder input as a SurfaceBuffer handle (`CODEC_BUFFER_TYPE_DYNAMIC_HANDLE`), in surface
  mode straight from the encoder's input surface (the camera host writes the video stream there), in buffer mode from
  buffers it allocates with `BUFFER_USAGE_VIDEO_ENCODER`, which the allocator VDI (`platform/qcom/display/buffer_vdi.cpp`)
  now accepts (CreateAVBuffer failed before). Each frame is copied into one of the driver's dma-heap buffers (luma
  stride 1920, chroma after 1088 rows at 1080p), swapping chroma when the buffer's format (the camera's NV21) differs
  from what the encoder was opened with: 1.2 ms a frame at 1080p.
- Bitstream: in HCodec's shared memory. The driver puts the parameter sets in front of the first frame; they go out
  first in a buffer of their own (`CODECCONFIG`), which the muxer needs; key frames are `SYNCFRAME`.
- Timestamps: OMX's are microseconds and HCodec's buffer mode gives those, but its surface mode passes the surface's
  nanoseconds through. msm_vidc's rate control spaces bits by the timestamps, so with nanoseconds it took frames as
  33 s apart and made 120 Mbit/s of a 17 Mbit/s recording. The driver gets a microsecond timeline of the component's
  own (the gaps between frames, one of a second or more counted as nanoseconds), and each packet goes out with its
  frame's own timestamp.
- Rate control: always the driver's CBR. Its VBR overshoots (54 Mbit/s from the camera for 17 asked; setting the peak
  changes nothing); its CBR keeps to the bitrate and doesn't pad simple pictures (17 Mbit/s asked: 15 Mbit/s from the
  camera, 0.2 Mbit/s of flat colour). GOP from the client's I-frame interval, no B-frames, Main (HEVC) or High (H.264).
- Stop: the recorder ends a video at the first frame stamped after its stop time, and Huawei's app stops the camera's
  video stream just before stopping the recorder, so it waits its 2 s timeout every time and frames still in the
  encoder are dropped (the recorder doesn't send an end of stream). An end of stream does drain the encoder.
- The Camera app needed one camera host fix to start recording at all: [camera.md](camera.md).
- Screen recording (2026-12-21): the screen recorder's AVScreenCapture gives the encoder the virtual screen's RGBA
  (HCodec "configured pixel format is RGBA", GraphicPixelFormat 12), and msm_video's encoder lists only NV12, NV21 and
  Q08C. The encoder components now take RGBA_8888, RGBX_8888 and BGRA_8888 as well (offered as a third input format)
  and convert each frame to NV12 while copying it, with the system's libyuv (`chipset-sdk/libyuv.z.so`,
  ABGRToNV12/ARGBToNV12, BT.601 limited range, dlopened) or, if it doesn't load, plain C with the same matrix (logged
  once). Before, `OMX.hisi.video.encoder.avc: colour format 12 unsupported`, HiRecorderImpl::PrepareVideoEncoder
  failed and the recorder said "Recording failed" (gaps L15). A CPU pass, registered as gaps L17 with its cost. Result: a 50 s recording from Control Center, H.264
  868x1920 (the recorder's size for this screen), variable frame rate (frames only when the screen changes, 23 fps
  average, up to 60), AAC 48 kHz mono (system sound; silent here, nothing played, microphone off by default), decodes
  cleanly with ffmpeg and plays in VLC.

Tools (in `/system/bin`): `v4l2_encode_test <h264|hevc> <out> [frames] [WxH] [nv12|nv21] [bands|noise|<raw file>]
[bitrate] [first timestamp] [paced]`, msm_video on its own (from M1's shell), coloured bands, faint noise or raw NV12
frames; `native_video_encode_check <log> <avc|hevc> <out> [frames] [WxH] [encoder]`, synthetic frames through the
public AVCodec API in buffer mode (from a root shell in init's namespace: `nsenter -t 1 -m -- ...`). hilog tag
`asteroids_omx`: the encoder's settings when it opens and, when it stops, its frames, bytes and bitrate.

Results: `native_video_encode_check` 90 frames at 1080p, HEVC and H.264, 57-72 fps (the check's drawing included), the
stream decodes to the drawn pattern. Camera: 1080p30 HEVC, 166 frames in 5.5 s, 14.9 Mbit/s, AAC 192 kbit/s, decodes
cleanly with ffmpeg and plays in Huawei's Gallery (through the hardware decoder).

## The Android container (on the phone since 2026-12-22, asteroids 169cd247; gaps O11)

Android apps decode H.264, HEVC and VP9 with Qualcomm's own Codec2 service, `vendor.qti.media.c2@1.0-service` from
Nothing's vendor, run by the guest's init in the guest, on `/dev/video32` passed through. The donor does the same on Kirin:
its guest runs Huawei's OMX service on the passed-through `/dev/vcodec_*`; no bridge to HarmonyOS's decoder exists. The open
alternative (AOSP's v4l2_codec2) would need an Android platform build and changes for msm_vidc's private formats and events.

- `platform/qcom/media/anco-codec2/`: the init entry; `prepare.py`, which writes the VINTF entry, seccomp policy and the three
  `c2.qti.*.decoder` codec-list entries; `video_system_specs.json`, which asks for linear output and no output fences.
  Encoders, secure decoders and the plugins of the service are left out, so nothing claims DRM we don't have.
  `common/apps/build-anco-adreno.sh` puts all this in the container's vendor tree.
- `libqc2fence_shim.so`: the service calls `CreateSyncFence(int)`, which Android 16's libcodec2_vndk has with one more
  argument. The one symbol missing, checked over the whole library closure.
- Choice: Android ranks the codecs as usual; `c2.android.*` stay in the list behind `c2.qti.*`. AV1 stays in software.
- Off: `touch /data/asteroids/no-anco-hwcodec` and reboot. No node, service, VINTF entry or `c2.qti` codec then.
- Sessions: guest and host each open the node; the driver allows 16 sessions together and refuses above its load limit.
- Picture: Venus NV12 (pitch 128, rows 32) or P010, copied once into our NV12 by `gralloc_priv.cpp`
  ([display.md](display.md)), as YV12 is.
- Check: `scripts/anco-decode-check.sh`, `scripts/anco-video-check.sh`; `anco-codec2/decodetest.c` (NDK, run in the guest's
  shell: `decodetest <file> <codec> [crc]`) compares two decoders' pictures.
- Same picture: H.264, HEVC and VP9 at 1080p, and VP9 with size changes, give the checksums of `c2.android.*` and ffmpeg.
  Speed 191, 256 and 209 fps (software 160, 179, 124). 10-bit HEVC decodes (its picture was only counted, not compared).
- YouTube takes `c2.qti.vp9.decoder`. aqz-KE-bpKQ: 1080p at 60 frames/s for 320 % of a core on the whole phone; in software
  368-371 %, and one of the two software rounds fell to 854x480 and 39 frames/s. The decoding itself: 135 % (104 % in the
  second round) to 18.5 %. R6MlUcmOul8, 24 frames/s: 243-247 % to 226 %. No refusals, no failed dequeues.
- Instagram gains nothing: its Reels are AV1, decoded inside the app (dav1d-worker threads), and msm_video here has no AV1.
- MediaCodec's metrics have no dropped-frame count; the above is decoded frames over time.
- Memory: render_service's imports stayed at 19 (42.1 MiB) over four YouTube passes, as before.
- Together: YouTube, a looping HarmonyOS decoder (VP9, H.264) and a checksummed guest decode ran for 20 s with no error and
  the right checksums.
- Harmless in the logs: "SurfaceDelegator client transact error: 1, code: 4" from the app: VP9's hidden frames are cancelled
  in the buffer queue, Huawei's delegator clears that slot at the host, and the buffer is converted again into the same copy
  (so conversions go on while a video plays). msm_vidc "unknown buffer type 0xf", "CCE_DEC_RESULT", "Unsupported port settings".
  One `UNKNOWN_ERROR` in the metrics when YouTube's feed preview was sent to the background: its surface was gone.

## Testing a library without an image

av_codec_service runs in a sandbox mount namespace built at its start from the root as the handoff left it, so a bind
mount made later in init's namespace doesn't reach it, and `/vendor` is an overlay whose layers are fixed when prep
mounts it. A file bound over the root's copy before the handoff does: `/data/asteroids/m2-test.sh` (sourced at the end
of prep.sh, with R set) with `mount --bind /data/local/tmp/libOMX_Core.z.so $R/vendor/lib64/passthrough/indirect/libOMX_Core.z.so`,
then `port reboot`. Delete it afterwards.

## Open

- VP9 by type in HarmonyOS (next image); zero copy (decode straight into SurfaceBuffers, encode straight
  from them).
- The encoder's optional features (LTR, QP ranges, temporal layers, ROI) are accepted and ignored.
