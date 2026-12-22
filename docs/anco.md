# The Android container (anco, DroiTong)

Huawei runs Android apps in a container: the `anco_hmos` image (Android 16, Huawei build PHGSI-LGRP1-CHN
104.5.5.111DH(SP3)) started by iSulad's lxc, managed by `hmos_fusion_manager` (SA 66854), with DroiTong (`com.droi.tong`,
卓易通) as the front end. On this port the image can't be downloaded (that needs Huawei device attestation), so it is
installed from a preset package staged on /data, and a set of patches makes Huawei's Kirin-shaped pieces work on this
Snapdragon phone. Everything below was measured on 2026-12-17 on asteroids.img `99612dab` (HEAD b8dfd59: includes the
cgroups.sh chown/chmod fix f21987b and 65-anco.sh's skip line); `scripts/anco-check.sh` repeats the applied/effective
checks. History of how each piece was found: [apps.md](apps.md), "DroiTong / Android apps".

## What runs

- Boot (M1 prep.d): `common/boot/prep.d/65-anco.sh` at ~8.7 s, `platform/qcom/boot/prep.d/85-anco-adreno.sh` at ~10.4 s.
  Their log lines (`grep ' prep: anco' /data/local/tmp/asteroids-boot.log`): "preset package on /sys_prod", "engine
  plugin not labelled", "Google Play bound into the guest", "container prepared", "Adreno anco_spec, GPU nodes and
  patched libgui". With no image staged, 65-anco.sh logs "anco: skipped, no image at ..." and does nothing else.
- Host processes: `isulad` and `hmos_fusion_manager` from boot; `rgm_engine_plugin` on demand (it stops when idle and
  comes back; a new pid is not a crash). `anco_vrild` (the virtual RIL host end) from boot.
- The container starts when DroiTong is first opened after its agreement is accepted (not at boot): `lxc-start`, the
  guest's `init second_stage`, zygote64, system_server ~40 s later, `sys.boot_completed=1`. Its cgroup2 directory is
  `/sys/fs/cgroup/unified/isulad/<id>/` in init's namespace; every guest process is in host memcg `/dev/memcg/anco_memcg`.
- Run a command in the guest from M1's shell: `G=$(pgrep -f '^/system/bin/init second_stage'); nsenter -t $G -m -u -i -n -p -- /system/bin/<tool>`
  (getprop, logcat, dumpsys, pm, ip, ping). The guest's log buffers are 256 KiB and `AncoMediaManager` logs every second,
  so an event is gone within about a minute: `logcat -G 16M` first (until the next boot).

## Each piece, and its verdict

"Applied" = the change is present on the phone; "effective" = its effect was seen.

| Piece | What it does | Verdict | Evidence (2026-12-17) |
|---|---|---|---|
| Preset package (`build-anco-preset.sh`, `stage-anco.sh`, 65-anco.sh overlay on /sys_prod) | The fusion manager installs the image from /sys_prod/opt/virt_service/rgm_hmos like a factory preset; no download, no attestation | applied, effective | overlay mounted with the three files; version.json ImageVersion 104.5.5.111DH(SP3); `hmos_fusion_mgr.container.start.phase` 1000; container running |
| Normal boot reason, version.json removed each boot | Keeps the fusion manager on its fresh-install path, which mounts the rootfs it checks | applied, effective | container starts on this boot; `abnormal_reboot.txt` is written again by the fusion manager after boot (harmless here) |
| anco_hmos / rvt loop devices, /anco_hmos mount | Stand-ins for the partitions the rgm engine writes and verifies | applied, effective | loop0 over anco_hmos.part, loop1 over rvt.img; image installed |
| Identity layer (local.prop over the preset from the device's `boot/anco-identity/`, param_to_prop.cfg lines removed; gaps Q8) | The guest presents Evolution X's certified Nothing Phone (3a) identity (tree cnb 3c05fcc, SKU file by `androidboot.hardware.sku`), not a Huawei Pura 70 | applied, effective | guest `ro.build.fingerprint` Nothing/Asteroids/Asteroids:17/...; no uncertified-device notification; Play Store opens at Sign in (2026-12-19) |
| keymaster.para (`const.tee.hwkeymaster.enable` off) | Guest keymaster takes AOSP's software path (no iTrustee here) | applied; effect not tested this round | guest `ro.tee.anco.hwkeymaster.enbale` = false |
| hostconfig overrides: /proc/tty, binderfs nodes bound in | iSulad accepts the config; binder works in the guest | applied, effective | guest /dev/binder, /dev/hwbinder are binderfs (major 506); system_server up |
| /sys/fs/cgroup read-write in iSulad's spec | The guest's init and libprocessgroup create their cgroups | applied, mostly effective | guest mount rw; `/sys/fs/cgroup/apps/uid_*/pid_*` created and removed; occasional "Unable to remove cgroup /sys/fs/cgroup/system/uid_1000/pid_N: Permission denied" |
| cgroup2 at /sys/fs/cgroup/unified | iSulad's lxc accepts only cgroup2 | applied, effective | container created under unified/isulad/<id> |
| Freeze watcher (65-anco.sh, inotifyd on cgroup.events) | Undoes a container freeze left by lxc's failed HongMeng deep freeze, and thaws app groups frozen with it | applied; not exercised this round | running; one thaw logged (11:24, right after the container started). A 2.5 min and a 90 s screen-off brought no container pause. A background app frozen by the guest's freezer (F-Droid) thawed normally when opened |
| Engine plugin byte patch (`librgm_engine_plugin_server.z.so`: veth names, iptables chain prefixes) | The container network links can be built from this phone's `rmnet_data0` name | applied, effective | bound copy has the new bytes; the engine process maps the bound inode; links `ancormnet_data0` and `ancowlan0` built; chains `rgm_nat_POST_ancormnet_data0` / `rgm_nat_POST_ancowlan0` with MASQUERADE; FORWARD accepts |
| Engine plugin relabel (chcon after the bind) | Give the bound copy system_lib_file | not applied, no effect seen | "engine plugin not labelled": the copy on /hmos-ram stays `tmpfs`; the engine loads it anyway |
| TTL rules the engine adds (`ttl_mod_FWD`, `TTL --ttl-inc 1`) | Hide the container's extra hop from TTL-based tethering checks | not applied | kernel has neither `CONFIG_NETFILTER_XT_TARGET_HL` nor `CONFIG_IP_NF_TARGET_TTL`; no TTL target, no ttl_mod chain in mangle after three link builds; data works without it |
| Google Play trees (`build-anco-gapps.sh`, `stage-anco-gapps.sh`: the read-only image gapps.img, binds; gaps.md Q14; with the guest's services.jar patched so Play services can update, Q15) | Play services, GSF and the Play Store as privileged guest apps | applied, effective | 3/3 packages in `pm list packages`; labels from the guest image (aoco_* types kept). Sign-in not tested (no sign-in on the user's behalf) |
| Play icon state cleared in bundle_framework_broker.db, `ro.pms.hide_anco_icon=false` | The Play Store icon appears on the HarmonyOS home screen | applied, effective | "Google Play" icon on home page 2 |
| hwlog.ko | Real hwlog_* devices the container config requires; the guest's hiview_anco doesn't spin on /dev/null | applied, effective | module loaded, nodes 10,274-276; hiview_anco holds /dev/hwlog_jank and used 0 CPU ticks in 10 s |
| 85-anco-adreno.sh: Adreno/QTI vendor tree over /vendor/anco_spec/vendor, kgsl and dma-buf heaps | The guest renders on the GPU | applied, effective | F-Droid: `Pipeline=Skia (OpenGL)`, maps libGLESv2_adreno.so, holds /dev/kgsl-3d0; 3 guest processes hold kgsl |
| Patched guest libgui (bound in) | The guest's surface delegator stays on the protocol our broker speaks | applied, effective | guest /system/lib64/libgui.so = /asteroids/anco/system/lib64/libgui.so; Android app frames reach the screen |
| `libgralloc_priv.z.so` (platform/qcom/display/gralloc_priv.cpp) | The host broker converts QTI buffer handles to HarmonyOS BufferHandles | applied, effective | mapped by anco_service_broker (and CameraDaemon, omx); frames on screen |
| `libhmos_fusion_manager.z.so` caller-check patch (patch-insns.py) | The re-signed DroiTong is served (consent, container start) | applied, effective | phone file sha256 f227d900... = patched build (donor 7045bfc8...); DroiTong's privacy status saved, container started on its request |
| DroiTong re-signed as a system app with ACCESS_FUSION_MANAGER (`sign-droitong.sh`, `stage-droitong.sh`) | The front end installs and is allowed to drive the fusion manager | applied, effective | installed by asteroids_bundle; opens, agreement saved, starts the container, shows Discover (its own store has no network answer) |
| anco_vrild + libanco_vril | The guest's telephony sees the SIM and LTE and gets a data call | applied, effective for data | guest MOBILE[LTE] network VALIDATED; `gsm.network.type` LTE; operator name empty; some requests answered "not supported" (e.g. 130) |

## Measured behaviour

### Installing an Android app
- From a shell, `pm install` in the guest is refused: Huawei's install session wants an on-screen confirmation
  (`PackageInstallerSession: mHwPermissionsAccepted:false`), its dialog closes at once, and pm reports
  "INSTALL_FAILED_ABORTED: User rejected permissions". A `file://` VIEW intent opens the installer, which can't read it.
- The working route is the HarmonyOS one: put the APK in Files > Download and open it there; DroiTong takes it and the
  guest installs it (installer `com.zhuoyi.appstore.lite`). It needs the file world-readable: with no hmdfs on this
  port, plain modes apply, and a 660 file owned by the file manager fails in DroiTong's FileTransformPage with
  `fileUri catch failed! {"code":13900012}` (permission denied), shown as "File loading failed, please exit and retry".
  `chmod 644` on the file fixed it. Tested with F-Droid 2.0.3 (signing certificate SHA-256 43:23:8D:51...:CC:AB).

### App placement (CPU groups)
The guest has the host's own `/dev/cpuset` and `/dev/cpuctl` hierarchies mounted, and since f21987b their `tasks` files
are `1000:1000 0664`, so the guest's system_server (uid 1000) places Android apps directly in the host's groups:
F-Droid in front had 72 of 74 threads in host cpuset/cpu `top-app` (CPUs 0-7) and 2 in `vip`; 6 s after Home all 51
threads were in host `background` (CPUs 2-3); reopened, back in vip/top-app. The guest's log has no cpuset or cpuctl
failures. Left: `/dev/blkio/*/cgroup.procs` missing (28+6 warnings at app start), "controller schedtune is not found",
`set_timerslack_ns write failed: Invalid argument` (65 at one launch).

### Network
- Mobile data: veth `ancormnet_data0` (host 172.17.0.1) / guest `rmnet_data0` 172.17.0.2/24, rule `iif ancormnet_data0
  lookup 2019`, table 2019's default via the phone's data interface, MASQUERADE in `rgm_nat_POST_ancormnet_data0`. In the
  guest: MOBILE[LTE] VALIDATED, ping 1.1.1.1 26-36 ms, DNS (f-droid.org) resolves, F-Droid loads its index over HTTPS.
- Wi-Fi: on connecting, the cellular veth went and `ancowlan0` / guest `wlan0` 172.17.1.2/24 came, rule `iif ancowlan0
  lookup 2016`, chain `rgm_nat_POST_ancowlan0`; guest WIFI VALIDATED, ping and DNS fine.
- Back to mobile data (Wi-Fi off): the cellular link was rebuilt and validated at once.
- Screen off/on (2.5 min on mobile data, 90 s on Wi-Fi): the network stayed validated and answered right after.
- TTL rules: not there (above); no effect on these tests.

### Graphics
GPU path (Skia GL on Adreno in the guest, guest SurfaceFlinger, AncoHwc, the host broker, render_service). F-Droid
scrolling, 10 flings (recordings/anco/): the panel ran at 90 Hz (11.11 ms) while F-Droid was in front;
render_service presented 85 fps during the flings (353 intervals of one refresh, 20 of two, 1 of three). App side
(`dumpsys gfxinfo`): 493 frames, p50 19 ms, p90 25 ms, p99 34 ms, 3.9% janky; GPU time mostly 4-12 ms per frame.
32-bit apps (exagear) untested.

### Cost
| State | Container CPU (cgroup2 cpu.stat) | Biggest users | Memory |
|---|---|---|---|
| Home screen, container up, F-Droid in background | 13% of one core | guest system_server 6.7%; host virt_device 4.9%, anco_service_broker 4.4% (outside the container's cgroup) | anco_memcg 2.5 GiB, of it RSS 1.15 GiB; MemAvailable ~6.4 GiB |
| F-Droid in front, idle | 5% of one core | | same |
| F-Droid scrolling | 117% of one core (phone 26% of 8 cores) | guest: F-Droid 68%, SurfaceFlinger 28%, system_server 7.5%, composer 6.6%; host: render_service 35%, anco_service_broker 10.6%, composer_host 10.5% | same |

## Reinstall from scratch

On the build PC (`$HARMONY_BUILD`, default ~/harmony-build), from the repo:

1. The BRE-AL80 OTA in `fw/bre-al80/update_full_base.zip` (README.md has its URL and hash), MindTheGapps 16.0.0 arm64
   in `fw/gapps/dl/`, the signing keystore and UDID in `tools/asteroids-signing/` (common/signing/gen-pki.sh; the image
   trusts `common/signing/asteroids-root.cer`), and a decrypted DroiTong 1.0.10.93 HAP (not distributable; supplied
   from outside).
2. `common/apps/build-anco-preset.sh` (checks the OTA and its output against the 2026-11-16 package; ~1 min)
3. `common/apps/build-anco-gapps.sh`
4. `common/apps/sign-droitong.sh <decrypted DroiTong.hap>`
5. asteroids.img already carries 65-anco.sh, 85-anco-adreno.sh and the anco/ tree (`build/asteroids/anco.sh`).

From the laptop, the phone running HarmonyOS:

6. `./port anco-stage` (scripts/anco-stage.sh; `--dry-run` to only compare): checks the sources from steps 2-4, then
   `common/apps/stage-anco.sh` (1.2 GB image: xz pieces of 16 MiB, hashed, resumable; 5 min on the cable, ~1.5 h at
   170 KB/s), `stage-anco-gapps.sh` (labels from the staged image, so no reboot in between) and `stage-droitong.sh`,
   each skipped when already in place; one reboot if anything changed; then anco-check and health. Log in out/.
7. Once per wipe: unlock, open DroiTong, accept its agreement (the user's decision; its two "automatic download"
   boxes can be unticked). The container starts in about 40 s.
8. Android apps: APK into Files > Download, `chmod 644` it (no hmdfs), open it from Files.
9. `./port put scripts/anco-check.sh /data/local/tmp/anco-check.sh && ./port sh 'sh /data/local/tmp/anco-check.sh' 120`

## What to fix next (ranked)

1. APK files from HarmonyOS storage are unreadable to DroiTong unless world-readable (13900012 above): every normal
   install (Files, a browser download) fails with "File loading failed". Fix: give DroiTong read access the way hmdfs
   would (group or sharing path), or a narrow mode rule for Download.
2. Idle cost: with nothing Android open, ~13% of a core in the container (system_server alone 6.7%) plus ~9% in the
   host's virt_device and anco_service_broker, and 1.15 GiB RSS; no screen-off pause happened in 2.5 min, so this runs
   all the time. Find what system_server and the two host helpers poll.
3. Scrolling cost: two compositors per frame (guest SurfaceFlinger 28% and host render_service 35%, plus broker and
   composer ~21%) and 85 fps of a 90 Hz mode; the 120 Hz mode isn't used for Android windows.
4. Log noise that also costs CPU and hides events: guest `AncoMediaManager isBackUpUri` every second (256 KiB buffers
   last ~1 min); host `rgm_engine_plugin` "ConvertGuestPid ... convert pid err 25 -1" several times a second.
5. Freeze watcher untested on this build: a longer screen-off run (until the low-power manager pauses the container)
   to check the -205 path and the 2 s thaw wait.
6. TTL rules: enable `CONFIG_NETFILTER_XT_TARGET_HL` only if tethering-style TTL checks matter; nothing here needed it.
7. Small: the guest's blkio/schedtune/timerslack warnings at app start; the engine plugin copy's label (works unlabelled).

## Container pause: design (2026-12-17, not built; docs/gaps.md Q7)

**What pause is on the donor** (strings of isulad, lxc-start, librgm_engine_plugin_server, liblowpower_manager_service,
and `/system/etc/anco/outer/res_sched_config.xml`). lowpower_manager (in resource_schedule_service) decides by its
policy file: `pauseAncoScene` 2, `chargeAllowPause` 0, `perceptibleAllowPause` 1, `unPauseTimer` 300 s,
`netpackagetUnfrzSwitch` true, a quota of guest load per time window. It sends PRE_FREEZE to every broker, then
hmos_fusion_manager's PauseContainer goes through rgm_manager to isulad (`do_pause_container`, `lcr_pause`) and lxc:
1. cgroup2 freeze: `cgroup.freeze` = 1 on `/sys/fs/cgroup/unified/isulad/<id>`, wait for `frozen 1` in cgroup.events.
2. "deep freeze", HongMeng's: mkdir `/dev/frz/isulad/<id>/anco_deep_frozen` in the v1 freezer (iSulad.cfg binds
   `/dev/frz` at `/sys/fs/cgroup/freezer`), write FROZEN to its `freezer.state` and to `hm.freezer.pin_state`.
   isulad also reads `/dev/frz/isulad/<id>/freezer.state`. libmemmgrservice knows `anco_deep_frozen` too, presumably
   to reclaim the frozen guest's memory. "Pin" exists only on HongMeng: Linux's freezer has no such file.
Resume runs the other way, on: an Android app opened, a binder call into the guest (lowpower_manager gets kstate's
mask-16 events through its mask 80 and checks "calledPid in anco"), a network packet for the guest (Huawei's
`/proc/net/proc_netstat/ctrl`, absent here), and `unPauseTimer`.

**What fails here (measured 2026-12-17 evening, iSulad's log domain 0xD005938 at debug).** Not the deep freeze first:
lxc's own state of the container is FROZEN (`lxc_cmd_get_state ... is in "FROZEN" state`), so lcr_pause's freeze()
fails at once and nothing is touched (sampled: neither cgroup.freeze nor a v1 freezer.state changes). How it gets
there: the first pause after boot freezes the cgroup2 group, the rest of the pause fails (no `/dev/frz/isulad/<id>`
group), lxc leaves FROZEN, and the freeze watcher thaws the cgroup behind lxc's back after 2 s. lxc's state then stays
FROZEN for the rest of the boot, which (by accident) keeps every later pause from freezing the guest. With lxc's state
put back through its own unfreeze (`anco_lxc`, a dlopen of the donor's liblxc, built but reverted) and the v1 group
created with the container's processes in it, a pause succeeded on the cgroup2 freeze alone, with no `anco_deep_frozen`
group and no `hm.freezer.pin_state` write, and lowpower_manager stopped retrying. Without the v1 group a pause "fails"
(141) but leaves the guest frozen with lxc FROZEN, indistinguishable from a real pause by lxc's state alone.

**Resume does not work yet.** With the container paused and kstate reporting cgroup2-frozen tasks (version .3, built
but reverted), opening an Android app delivered binder events to lowpower_manager (mask 80) and nothing happened for
15 s; the periodic `unPauseTimer` (300 s) did not resume it either (watched 6.5 min). lowpower_manager logs `select
failed / Netlink channel is not ready / Check kreq msg error` every ~2 min: it expects something on the channel that
kstate doesn't send (a reply to its own requests, "kreq"); its NetlinkManager in liblowpower_manager_service.z.so is
the next thing to read. Brokers that stayed blocked against a paused guest for minutes were restarted
(`OnBrokerStartUpChanged`, a broker SA removed and added).

**No switch stops the attempts.** `persist.sys.pause_anco_enabled=false` (with a restart) did not; a policy copy with
`pauseAncoScene` 0 bound over `/system/etc/anco/outer/res_sched_config.xml` stopped the screen-on attempts for a while
but a pause still came through the charge-mode path ("delay to next state when screen on in charge mode", then
Pre-Freeze). So the deployed image keeps the accidental block above, and the guest always runs.

**Kernel.** Nothing to add: `CONFIG_CGROUP_FREEZER=y` (v1), cgroup2's `cgroup.freeze` (always there in 6.6),
`CONFIG_MEMCG=y`, `CONFIG_PSI=y`. One kstate gap: its `is_frozen()` sees v1-frozen tasks (TASK_FROZEN, `freezing()`)
but not cgroup2-frozen ones (they sit in the freezer trap with `task->frozen` set), so a call into a paused guest
would not be reported. That is a module change, which ships in asteroids.img.

**Fix (all in asteroids.img, no boot partition):**
1. 65-anco.sh's helper (where the watcher runs) makes `/dev/frz/isulad/<id>` in init's namespace when a container
   appears, and again after a resource_schedule_service restart wipes `/dev/frz`.
2. lxc-start's pin_state write: a bound, byte-patched copy that treats its failure as success, old bytes checked
   first (as for librgm_engine_plugin_server). The v1 FROZEN then holds the guest as on the donor minus pinning.
3. kstate: `is_frozen()` also checks `task->frozen` (cgroup2), with a new MODULE_VERSION so prep swaps it in.
4. The freeze watcher: once pauses succeed it would undo every one. It becomes a guard: it thaws only when isulad
   reports the container running (not paused) and the cgroup has stayed frozen over 10 s, and logs it.
5. Memory: Linux has no HongMeng reclaim of a frozen guest. After a pause, measure first; if worth it, push
   anco_memcg to swap/zram with a temporary limit and lift it on resume (zram presence to be checked).

**Calls into a paused guest.** Brokers: PRE_FREEZE/FreezeCancel already queue or cancel. Binder from the host into the
guest (bms_broker, AMS, notifications, alarms through the brokers): kstate with fix 3 reports the call to
lowpower_manager, which resumes (RequestAncoRunning). The virtual RIL (anco_vrild to the guest's socket) is not
binder: a message queues in the socket until resume. So an incoming call or SMS for the guest waits for the next
`unPauseTimer` (5 min) unless anco_vrild asks for a resume first (its own small change: a resume request through
hmos_fusion_manager before writing). Push notifications over the network wait the same, because the
netpacket-unfreeze path needs Huawei's proc_netstat hook.

**Meanwhile, to stop the failing attempts:** `persist.sys.pause_anco_enabled=false` did not (tested). The candidate
is the policy file: a copy with `pauseAncoScene` 0, bound over `/system/etc/anco/outer/res_sched_config.xml` by
65-anco.sh (it is read through config-policy; the cloud copy under /data/service/el1/public/ressched/anco/outer/ is
absent). The meaning of 0 is inferred and must be checked: no "Pre-Freeze" in 2 minutes with the screen on and off.

**Test plan** (phone, after "phone free"; each with freezer-check, anco-check, health.sh before and after):
1. Capture lxc's `[DHDEBUG]` lines for one pause (isulad's log fifo) to name the failing step; then fixes 1-2.
2. Screen off, no Android app in front: the container pauses (isulad state paused, cgroup.events frozen 1, v1
   anco_deep_frozen FROZEN); no PRE_FREEZE loop; the watcher logs nothing.
3. Thaw latency: open an Android app (F-Droid) from the home screen: first frame, target under 1 s. Post a notification
   to a guest app from the host side, and the same through an incoming SMS or call via the virtual RIL (SIM in):
   time to resume and delivery.
4. Idle cost, screen off 10 min, before and after: guest CPU (cgroup2 cpu.stat), host helpers (virt_device,
   anco_service_broker), anco_memcg usage and RSS, battery drain from the fuel gauge.
