#!/usr/bin/env python3
"""sheng's donor instruction patches, found again in our donor (Pura 70 Pro+ 7.0.0.107).

    patch-insns.py <library name> <in> <out>

sheng's port patches a few client libraries so SceneBoard's UI thread doesn't block on services that can't come up
(patches/donor/*.json there name the function of each). Their offsets are for sheng's donor; the sites below are the
same instructions in ours, located by function and instruction pattern. Each is checked before it is changed.
"""
import struct
import sys

# library: [(virtual address, old instruction, new instruction, what it does)]
PATCHES = {
    "libaudio_policy_client.z.so": [
        # AudioPolicyManager::GetAudioPolicyManagerProxy(bool block): the flag handed to the proxy lookup is forced to
        # false, so the audio policy proxy is fetched without blocking (sheng: and w0,w20,#1 -> mov w0,#0).
        (0x36014, 0x12000281, 0x52800001, "and w1, w20, #0x1 -> mov w1, #0"),
    ],
    # The rest switch a blocking lookup through the system ability manager's vtable to CheckSystemAbility (slot +40),
    # which returns at once when the service isn't there, as sheng does.
    "libsensor_client.z.so": [
        # SensorServiceClient::LoadSensorService: LoadSystemAbility(3601, 10000 ms), slot +120.
        (0x22014, 0xf9403ea9, 0xf94016a9, "ldr x9, [x21, #120] -> [x21, #40]"),
    ],
    "libsps_privacy_indicator_service_intf.z.so": [
        # PrivacyIndicatorClient::InitializeProxy: GetSystemAbility(0x1022a), slot +32.
        (0x1a604, 0xf94012c9, 0xf94016c9, "ldr x9, [x22, #32] -> [x22, #40]"),
    ],
    "libwifi_sdk.z.so": [
        # The Wi-Fi device proxy lookup SceneBoard's network-speed widget froze in: GetSystemAbility, slot +32.
        (0x49abc, 0xf94012e9, 0xf94016e9, "ldr x9, [x23, #32] -> [x23, #40]"),
    ],
    "libnet_tether_manager_if.z.so": [
        # NetworkShareClient's proxy lookup: GetSystemAbility(1154), slot +32.
        (0x80b0, 0xf94012e9, 0xf94016e9, "ldr x9, [x23, #32] -> [x23, #40]"),
    ],
    # Ours (anco): Huawei's Android container manager (hmos_fusion_manager, SA 66854) serves only its own apps, checked
    # by signing identity, so DroiTong re-signed with our cert was refused (1003) even holding ACCESS_FUSION_MANAGER:
    # consent couldn't be saved and the sync switch failed. Its three caller checks (HmosFusionPermission: CheckPermission
    # line 51, the uid-5523 / privileged-app check line 140, CheckCallingMatched line 150) return 0 at once.
    "libhmos_fusion_manager.z.so": [
        (0x5cef4, 0xd503237f, 0x2a1f03e0, "CheckPermission: pacibsp -> mov w0, wzr"),
        (0x5cef8, 0xd10203ff, 0xd65f03c0, "CheckPermission: sub sp, sp, #0x80 -> ret"),
        (0x5da60, 0xd503237f, 0x2a1f03e0, "caller check (line 140): pacibsp -> mov w0, wzr"),
        (0x5da64, 0xd10203ff, 0xd65f03c0, "caller check (line 140): sub sp, sp, #0x80 -> ret"),
        (0x5dbcc, 0xd503237f, 0x2a1f03e0, "CheckCallingMatched: pacibsp -> mov w0, wzr"),
        (0x5dbd0, 0xd10203ff, 0xd65f03c0, "CheckCallingMatched: sub sp, sp, #0x80 -> ret"),
    ],
    "libcli_tool_client.z.so": [
        # CliToolMGRClient::LoadCliToolMgrService: load wait 4 s (0xee6b2800 ns) -> 100 ms (0x05f5e100).
        (0x1fb40, 0x52850008, 0x529c2008, "mov w8, #0x2800 -> #0xe100"),
        (0x1fb4c, 0x72bdcd68, 0x72a0bea8, "movk w8, #0xee6b, lsl #16 -> #0x05f5"),
    ],
    # Not sheng's. WakeupController::RegisterMonitor(state) subscribes powermgr to input activity
    # (InputManager::SubscribeInputActive) with a 1000 ms interval while the screen is on and 0 otherwise. With 1000
    # ms no event ever arrives here, so touches never reset the screen-off timer and the screen dims under the
    # finger; with 0 every touch arrives, and the callback already limits refreshes to one per 100 ms.
    # sheng's sensor package (PARCEL_PATCHES in tools/package_sensors.py): Sensor::ReadFromParcel reads the three floats
    # at +0x80, +0x78, +0x7c where Sensor::Marshalling writes +0x78, +0x7c, +0x80, so every sensor's range, resolution
    # and power came back rotated. The reads go to the written order.
    "libsensor_utils.z.so": [
        (0x11c68, 0x91020281, 0x9101e281, "add x1, x20, #0x80 -> #0x78"),
        (0x11c90, 0x9101e281, 0x9101f281, "add x1, x20, #0x78 -> #0x7c"),
        (0x11cb8, 0x9101f281, 0x91020281, "add x1, x20, #0x7c -> #0x80"),
    ],
    # sheng's libtime_system_ability.z.so.json: the timer manager's setup makes one timerfd per clock in a loop of 7;
    # the last is clock 12 (non-blocking), a Huawei kernel clock Linux doesn't have, and its failure abandons the whole
    # setup (time_service had one timerfd). Its slot gets -1 and the loop goes on to its end, as sheng.
    "libtime_system_ability.z.so": [
        (0x3c458, 0x52800180, 0x12800000, "mov w0, #12 -> mov w0, #-1"),
        (0x3c45c, 0x52810001, 0xb8337b40, "mov w1, #0x800 -> str w0, [x26, x19, lsl #2]"),
        (0x3c460, 0x14000003, 0x1400003c, "b timerfd_create -> b loop tail (0x3c550)"),
    ],
    # sheng's display/present-fence-export.json: the composer service's reply to a commit packs a dup of the present
    # fence for render_service, then Huawei's build (not DISPLAY_COMMUNITY) calls HdifdParcelable::Move() on the
    # original, so its destructor never closes it: one leaked sync_file per frame (32768 fds in about five minutes of
    # animation). Our composer VDI returns real fences, so the Move goes: in OnCommit and in
    # ReplyCommitAndGetReleaseFence, each right after replyCommandCnt_++. The input-fence Moves stay.
    "libdisplay_composer_service_1.5.z.so": [
        (0x2ae48, 0x940020ba, 0xd503201f, "OnCommit: bl HdifdParcelable::Move -> nop"),
        (0x2cf14, 0x94001887, 0xd503201f, "ReplyCommitAndGetReleaseFence: bl HdifdParcelable::Move -> nop"),
    ],
    # Ours: msdp's activity recognition (MovementAr::ConnectMovementHdi) tries the AR HDI, which nothing provides here,
    # 20 times 100 ms apart on each enable; a few types in a row pass the 5 s XCollie limit and msdp is killed, taking
    # auto-rotate's subscription down with it. One try is enough.
    "libmovement_ar.z.so": [
        (0x8b60, 0x7100567f, 0x71000a7f, "cmp w19, #21 -> #2"),
    ],
    "libpowermgrservice.z.so": [
        (0xdb204, 0x9a9f0102, 0xaa1f03e2, "csel x2, x8, xzr, eq -> mov x2, xzr"),
    ],
    # Ours. A graphics-memory leak in Huawei's library (docs/display.md, "Client composition leaked every buffer"):
    # RSRenderComposer::ContextRegisterPostTask gives the composer thread's two GPU contexts the function through which
    # Drawing drops its Skia surfaces and images on that thread. It runs from the constructor, before a shared_ptr to
    # the composer exists, so the weak_from_this() captured for the second (unprotected) context is empty for good:
    # lock() fails and every surface and image that thread releases is thrown away still referenced: 3 client targets
    # (30 MiB) per GPU-composed session, plus layer images. The first (protected) context's closure holds a plain
    # `this`, as OpenHarmony's RSHardwareThread does for both; the second now builds that same closure.
    "librender_service.z.so": [
        (0x77fb94, 0xa9405668, 0xaa1303e8, "ldp x8, x21, [x19] (weak_this) -> mov x8, x19 (this)"),
        (0x77fb98, 0xb40000b5, 0xaa1f03f5, "cbz x21 -> mov x21, xzr (no control block to release)"),
        (0x77fb9c, 0x910042a9, 0x14000004, "add x9, x21, #16 -> b 0x77fbac (skip the weak reference)"),
        (0x77fbb0, 0x912d2129, 0x912ba129, "closure vtable 0x7d0b48 (weak) -> 0x7d0ae8 (this)"),
    ],
    # Ours (gaps.md L24): GrXferProcessor::addToKey(caps, builder, dst texture origin, input attachment) adds the origin
    # of the destination copy to Skia's program key only when the xfer processor itself reads the destination.
    # render_service's blenders read it in a fragment processor, whose shader flips y for a bottom-left copy all the same,
    # so both orientations shared one program and one of them sampled the part of the copy nobody wrote (the home
    # clock's date line as coloured blocks). Now the origin is in the key whenever a destination texture is bound; such
    # programs' keys change, so entries of render_service's shader_cache made before this no longer match.
    "libskia_canvaskit.z.so": [
        (0x61e70c, 0x34000148, 0xd503201f, "addToKey: cbz w8 (xfer processor doesn't read dst) -> nop"),
    ],
    # Ours (gaps.md O9): VP9 through HCodec. The codec HDI has roles for H.264, HEVC and VVC only; libhcodec turns a
    # capability of role 3 into "video/vvc" with VVC's profiles. This chip decodes VP9 and has no VVC decoder, so role 3
    # is VP9 here: its MIME type becomes "video/vp9" (av_codec's and the demuxer's name for it), and its profiles and
    # levels go through the HEVC tables, whose numbers (profile 0; levels 0..n) are what VP9's enums need. The entry
    # itself is ours (add-vp9-capability.py); the donor's list has no role 3.
    "libhcodec.z.so": [
        (0x29dc6, 0x6376762f, 0x3970762f, '"video/vvc" -> "video/vp9"'),
        # The table's constructor copies eight of its nine characters and stores the last as an immediate, the 'c' it
        # also used for "video/avc": the string's address in one instruction instead of two makes room for a '9'.
        (0x3a78c, 0xf0ffff69, 0x30f7b1a9, "role to MIME table: adrp x9 -> adr x9, the string"),
        (0x3a790, 0x91370529, 0x5280072a, "role to MIME table: add x9 -> mov w10, '9' (the last character)"),
        (0x6e4a0, 0x54000740, 0x54000742, "GetCodecProfileLevels: b.eq (role 2) -> b.hs (role 2 and 3): HEVC's tables"),
        (0x6e680, 0x54000781, 0x1400003c, "GetCodecProfileLevels: b.ne -> b: past VVC's tables"),
    ],
    # sheng's rs-commit-sync (librender_service_base.z.so.json there), not applied: apps' UI commits are one-way
    # binder calls, and render_service drops a non-system app's commits whose caller pid is 0, which is what Linux
    # binder gives one-way calls. Our kernel now reports one-way senders (common/kernel/binder-oneway-pid.py), so the
    # commits stay async. Without that kernel change, this makes RSClientToRenderConnectionProxy::CommitTransaction
    # send TF_SYNC instead.
    "librender_service_base.z.so": [
        (0x3cc314, 0x52800021, 0x52800001, "MessageOption::SetFlags(TF_ASYNC) -> SetFlags(TF_SYNC)"),
    ],
}


def file_offset(data, va):
    phoff, = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIQQQQ", data, phoff + i * phentsize)
        if p_type == 1 and p_vaddr <= va < p_vaddr + p_filesz:
            return va - p_vaddr + p_offset
    sys.exit("%#x is in no loadable segment" % va)


name, src, out = sys.argv[1:4]
data = bytearray(open(src, "rb").read())
for va, old, new, what in PATCHES[name]:
    off = file_offset(data, va)
    current, = struct.unpack_from("<I", data, off)
    if current != new:
        if current != old:
            sys.exit("%s %#x: found %#010x, expected %#010x (a different build?)" % (name, va, current, old))
        struct.pack_into("<I", data, off, new)
    print("%s %#x: %s" % (name, va, what))
open(out, "wb").write(data)
