# HarmonyOS framework: services, patches, identity

Donor: Huawei Pura 70 Pro+ (HBN-AL10), HarmonyOS 7.0.0.107, `update_full_base.zip` from Huawei's CDN unpacked with
the PC's `~/harmony-build/tools/unpack_huawei_package` (into `~/harmony-build/donor/pura70proplus-7.0.0.107`). Its system, vendor, sys_prod,
chip_prod and cust are used unmodified (now in super, [storage.md](storage.md)); everything we change goes into
overlays and bind mounts made by the M2 bundle.

## The M2 bundle

`build/build-asteroids.sh` (build PC; `./port build asteroids`) makes `asteroids.img`, the asteroids partition in super,
which M1 mounts read-only at `/asteroids`. Its layout and what runs from it: [boot.md](boot.md#the-asteroids-partition).
What it does to the root before the handoff is `common/boot/prep.sh` and its steps (`prep.d/`): the /vendor overlay (our
VDIs, libraries, firmware), configs bound over the donor's (made at build time by `build/build-etc.sh` from the donor's
own, byte-identical to what the old prep.sh made at every boot), the Base/Pro name, serial and chip name, Wi-Fi and
modem bring-up, the protection-domain mapper. Everything after the handoff (the Android helpers, cgroups, clock,
desktop-up work) is HarmonyOS init services (`common/boot/init/asteroids-common.cfg`). An update is `./port build asteroids`
and `./port deploy asteroids`. prep.sh sources `/data/asteroids/m2-test.sh` if present, for experiments without a
rebuild.

## Service set

- M1's base set plus `donor/pura70proplus-7.0.0.107/desktop-services.txt` (the donor framework services the desktop needs, and the ones added
  one by one: bluetooth, camera, aod, missing-service finds) plus `donor/pura70proplus-7.0.0.107/ondemand-services.txt` (all 170 on-demand
  configs). 221 configs are installed (checked 2026-11-14). On 2026-11-12 installing all 170 broke foundation's access
  token (InitHapToken denied); with today's set there are no InitHapToken failures in hilog.
- `scripts/missing-services.sh` lists the system abilities processes asked samgr for and didn't get ("NF SA:"),
  most-asked first. From it (2026-11-13): CollaborationFwk, resource_schedule_executor, huawei_id_svc,
  display_engine_service. Left out: cadaemon (8001, Huawei's TEE client; this phone has Qualcomm's TEE).
  satellite_service was left out then and is in the on-demand list now (checked 2026-12-20). Lookups of missing services fell from 634 in five minutes to 108 in the first minute.
- Huawei's Android container set (hmos_fusion_manager, rgm_manager, rgm_engine_plugin, iSulad, virt_device_broker,
  broker, bms_broker) is still in desktop-services.txt; isulad runs from boot for nothing ([apps.md](apps.md)). Drop the
  line to keep boot lean.
- file_monitor_service (2026-12-19, gaps.md A10): the file indexer behind Files' category views. Missed until then
  because the on-demand list took its partner index_insert_service and missing-services.sh only finds what callers ask
  for (it was the most-asked missing SA, 31 lookups a boot from anco_service_broker, once looked for).

### Donor services in the image that we don't start (gaps.md H2)

Init's config folders are tmpfs holding only our lists, so a donor config in none of them never runs. Measured
2026-12-20 (asteroids.img 1f07d523, phone up 9 h): 67 of the donor's 288 `system/etc/init/*.cfg` are in none of
`donor/…/{base,desktop,ondemand}-services.txt` (the two `.rc` files are not init configs). 27 of the 67 hold only jobs
(folders, permissions, mounts) and no service. `scripts/missing-services.sh` only sees what callers ask samgr for, and
hilog's ring holds about 3 hours, so boot-time lookups need a fresh boot (the 12-16 and 12-19 counts are quoted
below). Ranked; the first rows come first.

| # | Config (SA) | What it gives, who asks | Today (measured 2026-12-20) | Needs / status |
|---|---|---|---|---|
| 1 | hiview group: hiview.cfg (1201), faultloggerd | event store, hisysevent, faultlogger | **already running since 2026-12-17** (desktop-services.txt): hidumper lists HiviewService, HiviewSysEventService, HiviewFaultLogger; 63 reports in faultlog/faultlogger; no SA 1201 lookups (28 a boot on 12-16) | done; see "hiview, faultloggerd" below |
| 1a | (65850, no profile), chrservice.cfg | Huawei's CHR collector, published by hiview's `communicationchr` plugin, which we empty (telemetry); chrservice.cfg only makes `/log/chr` for it. Asked by wifi_manager_service, locationhub, telephony | 3 lookups in 3 h (locationhub); 78 a boot on 12-16. Callers drop the report in the same millisecond (no wait) | **out on purpose** (telemetry) |
| 1b | hiview_upload (1216), hiviewcare_manager_service (66192), xperf, xpower, hianalytics (65777), security_guard (3523, 3524), memleak_tracker | upload to Huawei, Huawei collectors, beta-only leak tracker | 65777: 19 lookups in 3 h (asset_service), no wait | **out on purpose** (telemetry) |
| 1c | hitrace.cfg (jobs) | tracefs mount and 365 chmods for hitrace | tracefs is mounted, `trace_marker` already 0222; HitraceMeter still gets EACCES on it (4 in 3 h: dcm_service, aidataservice, hsdr), so the cfg's chmods would not change that (label, not mode; not checked) | low; developer tool |
| 2 | thermal | thermal service (SA 3303, in powermgr), its HDI, policy | **running**: SA 3303 in powermgr, HDI from our `native_thermal_hdi_publisher`, active brightness/charge caps (svc/thermal.sh, 2026-12-18). The donor's "thermal" cfgs left out are upgrade_thermal (OTA) and hdf_peripheral's folders (our HDI makes its own) | done; nothing to start |
| 3 | accessibility (801) | screen reader, magnification, shortcuts; starts at boot, makes `/data/service/el1/public/barrierfree` | not running; no lookups in 3 h; boot-time callers not measured | pass 2: in desktop-services.txt (2026-12-20), not deployed yet |
| 4 | screenlock.cfg (jobs) | screenlock SA (3704) itself runs in foundation; the cfg only makes `/data/service/el1/public/screenlock` when foundation starts | folder missing; no screenlock errors in 3 h | pass 2: in desktop-services.txt (2026-12-20), not deployed yet |
| 5 | watchdog (watchdog_service), stop_watchdog_service | feeds `/dev/watchdog` (donor's init.cfg starts it in pre-init) | no `/dev/watchdog`: the hardware watchdog is Gunyah's (`gh_virt_wdt`, `qcom_wdt_core`), fed by the kernel; `nosoftlockup` on the command line; hung tasks detected (CONFIG_DETECT_HUNG_TASK) | **out**: nothing to feed. A userspace watchdog would need CONFIG_SOFT_WATCHDOG (not set); not proposed |
| 6 | satellite_service | satellite calling | **in**: ondemand-services.txt, installed in init's folder; never loaded (0 lookups; `const.telephony.satellite.supported` left out, gaps.md A9) | settled: in, idle |
| 7 | folder-only jobs: ark_aot_compiler, ethernet, vpnmanager, musl_init, companiondeviceauth_ext | `aot_compiler/ark_cache` and `ark_profile`, `public/eth`, `public/vpn`, musl namespace config, companion device auth | all five folders missing. appspawn logs "check dir /data/app/el1/public/aot_compiler/ failed" on app starts (AOT cache unused, effect on app start time not measured); VPN and Ethernet settings would have nowhere to save | pass 2: in desktop-services.txt (2026-12-20), not deployed yet |
| 8 | aps_manager (65958) | Huawei per-app resolution and frame-rate scaling | 10 lookups a boot (12-19) | left out of pass 2: not passive (changes per-app resolution and frame rate on a display path tuned for Kirin); to decide |
| 9 | device_usage_statistics_service, media_monitor (3013), drm_service (3012) + wiseplay_oem, batterycare_service (66080), data_monitor_service, healthsport_services (9527), cups_service, wireless_hid_accessory_manager_ability (65893), dsmm_service (65910) | usage stats, audio event monitor, DRM playback, smart charging, data usage, step counter, printing, Huawei stylus/keyboard, data labels | not asked in 3 h | to decide, one at a time, after a boot measure |
| 10 | qos_manager_ext (jobs), init.reboot (jobs), hmos_cust_ext, hmos_init_cust_ext, hdf_peripheral (jobs), brightness_wrapper, init_dec | `/dev/cpu/*` groups, init's reboot/suspend jobs (stopAllServices, sync, umount /data), carrier cust mounts, HDF node owners, a log folder, `/mnt/debug` DEC grant | not measured | to check: `/dev/cpu` against init.sched.cfg; whether reboot unmounts /data cleanly without init.reboot |
| - | cloudfiledaemon (5205), client_cloud_cache_service (66054), push_manager_service (65728) | Huawei cloud drive, Push Kit | 66054: 7 lookups in 3 h | out: needs a Huawei account |
| - | el5_filekey_manager | EL5 file keys | | out: the EL5 fallback (above) |
| - | key_enable, code_protect (65904), code_crypto | code signing | | out: no `/dev/code_sign` (gaps.md C2) |
| - | teecd, tlogcat, cadaemon (8001) | Huawei's iTrustee TEE | | out: Qualcomm TEE here |
| - | trusted_ring_service (65936), dcm_service (65866) (taken out of ondemand-services.txt 2026-12-21) | Huawei-account trust ring, Huawei device certificates | blocked 65 s in the TEE client on every start; samgr's timer fired and hiview dumped sysrq (gaps.md H8) | out: needs Huawei's TEE |
| - | thp_extra, hwnffserver, kingkongd, boot_detector, upgrade_thermal, updater_normal, sys_installer, sys_installer_ext, wifi_hal_service, nfc_tag_service (1148) | Kirin touch, Huawei diagnostics, boot-fail detection, OTA, Huawei's Wi-Fi HAL, NFC | | out: Kirin hardware or not used (our Wi-Fi HDI; no NFC HDI) |
| - | hiperf, hiprofilerd, hiprofiler_plugins, hiprofiler_daemon (1205), ubsan, hdcd, xlogcat | profilers, sanitizer folders, HDC, log captures | | developer tools |
| - | anco_audio | the container's sound: serves the guest audio HAL's sockets under `rgm_hmos/uds/anco_audio`, one host AudioRenderer/AudioCapturer per stream | silent Android apps until 2026-12-21 (gaps.md L23); "disabled" in its cfg, but its job starts it when the container starts | in: desktop-services.txt container line |
| - | audio_server, softbus_server_musl, fusion_connectivity_manager_ext | | run from our own `asteroids-desktop.cfg` | in (ours) |

Outside `system/etc/init`: sys_prod's penglai_service and chip_prod's CameraDaemon and updater_firmware are not
installed (Kirin hardware); chip_prod's hdf_devhost is our own subset by design.

## Binary patches (`donor/pura70proplus-7.0.0.107/patches/patch-insns.py`)

sheng's client patches found again in our donor, and ours. Each is a byte patch at a checked location:

| Library | Patch |
|---|---|
| SceneBoard's clients | don't block the UI thread on services that can't come up (sheng) |
| libpowermgrservice | input-activity interval 0 (with 1000 ms nothing arrived and the screen dimmed under the finger) |
| libdisplay_composer_service_1.5 | present-fence Move NOPs ([display.md](display.md)) |
| librender_service | the composer thread frees the Skia surfaces and images it drew with; Huawei's callback held an empty weak pointer ([display.md](display.md), gaps L6) |
| libtime_system_ability | clock-12 timerfd failure no longer abandons the 7-timer setup (sheng) |
| libsensor_utils | Sensor::ReadFromParcel order (sheng) |
| ~~memmgr~~ | ~~ignore ReclaimStrategyManager::Init's failure~~: retired 2026-12-21, the kernel has the memcg files now (gaps.md D1, common/kernel/hyperhold) |
| libmovement_ar (msdp) | try the AR HDI once (20 retries × per type blocked past msdp's 5 s watchdog, msdp restarted every 10-20 s) |
| libhmos_fusion_manager | caller checks return 0 ([apps.md](apps.md)) |
| (rs-commit-sync, sheng) | still in the script, not applied: the kernel fix replaced it |

Also: sheng's no-TEE key shims, code-sign patch (fs-verity skip, `patch-code-sign.py`) and fallbacks in `common/framework/`;
`patch-key-enable.py` ([apps.md](apps.md)).

## Software replacements for Huawei's TEE

- HUKS: huks_service never published SA 3510 (its HDI is an iTrustee client). `common/framework/build-huks-engine.sh`
  builds OpenHarmony's software key engine (OpenSSL backend, root key in `/data/data/huks_service`) under the HDI's
  soname. Apps' key operations work (Weather imports its keys); key attestation can't.
- User auth: sheng's software useriam (`common/useriam/`, needs `ohos.boot.sn`, written by prep.sh from the Android
  serial) with our 4.1 adapter. PIN: [lockscreen.md](lockscreen.md).

## Device identity

- Name: prep.sh writes "Nothing Phone (3a)" / A059 (or "(3a) Pro" / A059P) into the hw_defaults.para it binds, by
  `androidboot.pbid` (Base/Pro) or else the device tree's model. This phone: Base, sku EEA. Brand and manufacturer stay
  HUAWEI (Huawei's services check them). Settings and About show the name and model A059.
- Chip: `ohos.boot.hardware` is HarmonyOS apps' `deviceInfo.chipType` and, through the Android container's
  `androidboot.hardware`, Android apps' `Build.HARDWARE`. M1 passes "asteroids"; prep.d/30-configs.sh writes
  device.conf `BOOT_HARDWARE` (asteroids: `qcom`, what Nothing's bootloader passes) into the cmdline and bootconfig it
  binds over /proc, plain ASCII only, as Huawei's own phones carry a token like `Kirin9010`. Settings shows no chip.
  Until 2026-12-21 it was the chip name with no-break spaces, which broke Instagram (gaps.md Q13).
- Serial: `ohos.boot.sn` from the Android serial number.

## Other framework fixes

- Time: network time syncs over Wi-Fi (checked by setting the clock back 5 minutes and toggling automatic time).
- Telephony, location, power HDI, vibrator, sensors: see their files.
- hidumper and powermgr refuse M1's root shell (no access token); `./port hsh` runs a command through the
  development service `asteroids_hsh`, which has one ([tooling.md](tooling.md)). `hidumper_service.cfg` is installed.

## sheng's pieces we don't use

- His storage_daemon preload (`storage_ram_no_tee.c`): user 100's storage stopped mounting with it.
- His memmgr meminfo patch: our donor already falls back to /proc/meminfo.
- His msdp patch: pinned to his donor's libdevicestatus_service; msdp runs fine here.
- His Android-container services (hmos_fusion_manager, rgm_*) from his thermal package.

## hiview, faultloggerd and the critical flag (2026-12-17)

- hiview, hiview_engine and hiview_broker are in the service set (desktop-services.txt): hisysevent's sockets, the
  faultlogger reports from faultloggerd's crash files, freeze detection. Local only: `hiview_upload` and
  `hiviewcare_manager_service` (which upload logs and events to Huawei) are left out on purpose, Huawei's telemetry
  plugins (CHR, radar, BLE receiver, xperf, xpower) are emptied, the event store total is capped at 256 MiB
  (build/asteroids/services.sh).
- `critical` stays removed from every donor service unless named in `ASTEROIDS_CRITICAL` (build/asteroids/services.sh,
  empty until a boot loop is shown to be recoverable without hands); `etc/critical-stripped.txt` lists them.
  svc/service-watch.sh logs every service restart and every new native crash file; health.sh counts them.
