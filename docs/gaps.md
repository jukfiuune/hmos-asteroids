# Gaps register: workarounds, shims, patches, overrides, disabled features

Audit of 2026-12-17 (HEAD e397642), for the decision of the same day: a proper implementation wherever an open one exists,
a workaround only where the real thing is closed, and every workaround that stays logs each branch, has a check in
`scripts/health.sh` and is listed here with what the proper version would be.

Method: every file of `common/`, `platform/`, `device/`, `build/`, `donor/`, `scripts/` read (four parallel passes plus
the boot scripts and M1 by hand), every doc, TRIAGE.md, BUILD-REPRO.md and the git log scanned. Phone checks were
read-only (M1 shell: `/proc/mounts`, `lpmap -l`, `df`, boot log, `health.sh` at 13:00, uptime 2 h). The full per-row
working notes (about 500 raw rows, with every file:line) are outside the repo in the group's notes folder
(`gaps-raw/`). This file merges rows that one change would retire together.

Legend: **Fail**: L = logs a line or stops the build, S = at least one branch fails with no log; **H** = checked by
`health.sh`/`cellular-check.sh`; `-` = not. **Wipe**: survives a userdata wipe with no hand step. **Phone**: evidence
on 2026-12-17 (`ok` = seen working, `n/c` = not checked). **Verdict**: PROPER (open implementation named), KEEP
(closed; hardening missing listed), REMOVE (obsolete/redundant), DECIDE (the user's call), CONFIG (device
configuration; not debt). Paths: `OK66` = `~/harmony-build/ref/ohos-kernel-6.6` (OpenHarmony-6.0 `kernel_linux_6.6`,
05abe5c), `DP` = `~/harmony-build/ohos/src/drivers_peripheral`, `G2D` = `~/harmony-build/ohos/src/graphic_graphic_2d`.
"absent" = not on this machine (would be downloaded from gitee openharmony; not downloaded).

Counts at the audit (2026-12-17): PROPER 31 (plus 9 rows retired by those), KEEP 44, REMOVE 17, DECIDE 15, CONFIG 19 = 135.
Rows now (2026-12-20): 156 = the 151 below before this date's check (the 135 plus the additions listed next), the second Q7
renamed Q12, and five added for open items that had no row (G4, M9, M10, U1, U2). The per-verdict counts were not
redone.
Since the audit: F1, A1 and A6 DONE (2026-12-18), A7 added (KEEP), A8 added (DECIDE), A2 now a REMOVE candidate, R3a added (CONFIG), L14 added (KEEP, 2026-12-19), R1 extended to the ext boosts and power modes (2026-12-19), F9 and F10 added (2026-12-19), F9's m1/init private /data/storage tried and dropped (2026-12-20), L15 added (2026-12-19), A7 extended to writes through the Docs view and A9 added (DECIDE, 2026-12-19), A10 added (DECIDE, 2026-12-19), A9 DONE (PROPER, 2026-12-20, asteroids.img 3122c746), A11 added (KEEP, 2026-12-20), A12 added (DECIDE, 2026-12-20), A10 DONE (2026-12-20) and H2 listed in framework.md (2026-12-19).

## Measured on the phone today, worth knowing first

- `health.sh`: every DSP, helper and HarmonyOS service up, no helper restarts, all five QMI registrations on; **native
  crashes since boot in hdf_devmgr, hilogd, samgr, param_watcher, storage_manager** (one each). With `critical`
  stripped (row S1) none of them rebooted the phone and nothing else reported them.
- The phone's `svc/booted.sh` (sha256 `dcab6b23…`) is older than the repo's (`aa71fe54…`, e397642): the deployed
  asteroids.img lags HEAD. `cgroups.sh`, `65-anco.sh`, `30-configs.sh` match.
- `65-anco.sh` logs `anco: engine plugin not labelled` every boot: the chcon on the byte-patched rgm library fails
  (harmless only because SELinux is permissive).
- SELinux `enforce` = 0; 946 `avc: denied` lines in the live ring (top: telephony_sa and normal_hap on `dev_at_file`,
  limit_domain on `sh_exec`/`unlabeled`/`data_file`).
- `persist.window.screen.dpi` = 460 is set on the phone, not by any build file: lost on the next wipe.

## Rows a user notices, checked 2026-12-20 (laptop only: git log and the newer docs)

The rows that describe something seen in daily use, each against later commits and docs. A10 and F9 are being fixed
by other sessions and are not checked here. "Phone" = needs a read-only look on the phone to settle.

| Row | Verdict | Evidence |
|---|---|---|
| M2 | true | `asteroids_atd.c:1225-1231` still answers ^MONSC/^MONNC NONE; `HrilAct` (:485) reports NSA and 5G-core LTE as LTE (SA NR as NR, which this network doesn't offer); no emergency path; no modem commit touches it since |
| M6 | true | docs/modem.md "Not done": cell info, emergency calls, SIM PIN, slot 2, MMS; calls are CS fallback. (Its "sending SMS" there is stale: SMS out passes, STATE.md; T2) |
| M8 | true (open, seen once) | only 5ef7d44 (2026-12-18) since; no recurrence recorded. Phone: cellular-check's SMS line |
| N6 | true | `platform/qcom/boot/svc/bt-bridge.sh:19-21` still generates `22:22:...` once; no BT commit since |
| N7 | true | no GNSS commit since 03e6c79; `build-gnss.sh:19-20` still `\|\| true`; docs/location.md: no fix yet (needs the sky) |
| H6 | true | `build/build-etc.sh:43-45` still sets run-on-create true, auto-restart false |
| L4 | true | `build/asteroids/gpu.sh:28`, `build/build-etc.sh:31-33` unchanged |
| L11 | true in the repo | no dpi in `asteroids.para` or any build file; phone: is `persist.window.screen.dpi` still 460 |
| L15 | true | last updated 28c3052 (2026-12-20); screen recorder and `snapshot_display` failures not investigated since. Phone: re-try both |
| L16 | true (parked) | c9b22db (2026-12-20) |
| A3 | stale (row corrected) | storage_daemon mounts sharefs/hmdfs views since a68c237 and A6; booted.sh's bind is a fallback |
| A4 | stale (row corrected) | per-app access through DEC grants since A7 (0c2be1c, 3f9e072, cd76127) |
| D2 | true | D1's patch still at `patch-insns.py:89`; `common/kernel/harmony.config` has no memcg, zram or swap options; no kernel commit for it. Phone: `/proc/swaps` empty |
| E3 | partly (row corrected) | SceneBoard is placed by rss since the task-5 fix; touch to first frame 20-28 ms (round 2026-12-18); the ~150 ms is SceneBoard's UI thread. Phone: SceneBoard's cpuset |
| Q7 | true | nothing after ce60e97 (2026-12-17). Phone: anco-check's pause line |
| I7 | partly (row corrected) | thermal hosted (I8); flashlight works through the camera torch; fingerprint and USB MTP/OTG still missing (docs/hardware.md:37,41) |
| O4 | misleading (row corrected) | "35 mm" is the 35 mm-equivalent focal-length ability, not one lens: docs/camera.md:19,60-65 has ultrawide, main and tele through the zoom bar (0.66-10×), which the user confirms; Photo and Video are still the only modes (camera.md:102). Phone: re-measure lenses and modes |
| O4b | true | no camera commit since 03e6c79 |
| Q10 | true | no guest sensor work since |
| Q11 | true (by design) | unchanged |
| J8 | true | STATE.md "parked" |
| J10 | true | aa14526 (2026-12-18) is the latest Celia change and is in the row |
| B1 | partly (row corrected) | the 20 s stall was fixed by c396147 (2026-12-17, docs/storage.md:64-66); `/data` is still unencrypted |

Animation performance, for anyone reading older rows or docs: since UBWC screen buffers (asteroids.img 62c89207,
results 5616f63, 2026-12-19; docs/baseline/2026-12-16-graphics.md "UBWC screen buffers, stage 3") the animations run
at 101-118 fps on the 120 Hz panel (app open 101-104, app home 112-113, fast open/close 107-118, Control Center
106-110, unlock 118). The one still slow is the lock-screen wake (power key to the lock screen fading in): 63 fps, as
before UBWC, because it is render_service's CPU work per frame, not the GPU. Earlier figures (80-88 fps blur
transitions, "drops to about 30 fps") are from before this.

## Part 1+2. Register, grouped by what retires each group

### A. hmdfs / sharefs (user storage) — inventory only; source analysis belongs to the hmdfs study

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| A1 | ~~`const.distributed_file_property.enabled=false`~~ retired 2026-12-18 (asteroids.img f4096b0d): the donor's `true` is back and storage_daemon mounts hmdfs (A6). Kept as the fallback only: `build/build-etc.sh` makes `distributed_file-off.para`, `prep.d/42-hmdfs.sh` binds it when hmdfs.ko is off (`/data/asteroids/no-hmdfs`) or fails to load | (was: no hmdfs) | storage_daemon, account verify, appspawn `*_preunlock` sandboxes (none seen with true), every app's `/storage` | L (prep "storage: hmdfs off (...); FALLBACK") · H (storage-check hmdfs lines) | yes | ok (property true, 3 hmdfs mounts) | DONE |
| A2 | `mkdir /storage/media` 0711 (`prep.d/40-data.sh`) | hmdfs would provide it | storage_daemon | S · - | yes | n/c | REMOVE candidate: with hmdfs storage_daemon mounts device_view at `/storage/media/100`; not yet tested without it |
| A3 | **Stale as the main path (checked 2026-12-20):** since sharefs (a68c237, 2026-12-17) and hmdfs (A6, 2026-12-18) storage_daemon mounts both Docs views itself and booted.sh only logs which one it found; the bind below is now a fallback when neither view is there. Was: Docs bound over `sharefs/docs/currentUser` and `nosharefs/docs/currentUser`, paths made after 2 min (`svc/booted.sh:29-56`) | no sharefs; storage_daemon makes no `/mnt/user` after the setup wizard | Files (filemanager commonUI), every app's `/storage/Users` | L (one line per path) · - | yes | ok (both binds in `/proc/1/mountinfo`; phone runs the older script) | PROPER: sharefs `OK66/fs/sharefs`; until then KEEP + health check |
| A4 | **Stale (checked 2026-12-20):** apps reach Docs only through DEC grants on the sharefs view since A7 (0c2be1c, 3f9e072, 2026-12-18; writes cd76127, 2026-12-19), and the late bind is gone with A3. Was: All of Docs visible to every app (no per-app share); late bind invisible to running apps (`docs/storage.md:83-87`) | as A3 | apps | S · - | yes | n/c | retires with A3 |
| A5 | storage_daemon views never made: `nosharefs/appdata/el*/base`, `el2/cloud`, `currentUser/other|filemgr` (`docs/storage.md:88-94`) | as A3 | nothing seen (distributedfiles: A6) | S · - | - | n/c | retires with A3 |
| A6 | ~~The local hmdfs tree bound at `/mnt/hmdfs/<user>/account/merge_view`, `device_view/local` and `non_account/merge_view`~~ retired 2026-12-18 (asteroids.img f4096b0d): hmdfs.ko (OpenHarmony `OK66/fs/hmdfs` with H1-H7, `common/kernel/hmdfs`) loaded in `prep.d/42-hmdfs.sh`; storage_daemon mounts account (donor options incl. `no_delete_name=.remote_share`), non_account and the cloud view; BMS fills `/config/hmdfs`. The binds remain only as the fallback when hmdfs is off or fails to load (logged "FALLBACK", storage-check says so) | (was: no hmdfs) | Notepad attachments, any app writing distributedfiles, Files (nosharefs Docs is hmdfs's device_view), the Android container's MyHarmonyOSDevice and oh_pictures | L (prep "storage: hmdfs loaded" or "FALLBACK") · H (storage-check: three mounts with options, merge views, /config/hmdfs appids, per-app owner) | yes | ok (2026-12-18: Files, Gallery, Notepad share-in, DroiTong APK, container, two reboots) | DONE; `/data/asteroids/no-hmdfs` = fallback |
| A7 | DEC stand-in: `dec.ko` (`common/kernel/dec/dec.c`, our code; ABI from OpenHarmony's sandbox_manager/appspawn, checked against the donor's request numbers, docs/hmdfs-plan.md "DEC ABI") keeps the per-token path grants sandbox_manager and appspawn push; sharefs patch 0003 makes override mounts (storage_daemon's Docs view) keep the lower owner/mode and admit other apps only through those grants; booted.sh no longer binds ext4 over that view. Not enforced: appspawn's prefix (8) and ignore-case (12) rules, sandbox_manager's command 13 (refused), grants outside Docs (`/storage/External` etc.), the deny bits 0x80/0x100 sandbox_manager puts on the top folders (`Download`, `Desktop`, ...; presumably deny-delete and deny-rename: owner-only operations anyway). Writes through the view: sharefs patch 0004 (2026-12-19) adds create and mkdir (plus unlink, rmdir, rename with `override_support_delete`) on override mounts, run as the lower folder's owner once the DEC grant passed; before it no app but the owner could create in Docs (the browser's downloads into `Download/<bundle>` failed "access deny") | no Huawei DEC module; the open one only logs | every app reading Docs: DroiTong APK install, Notepad text share-in; apps without a grant lose mode-based reads of Docs (as on the donor) | L (prep "storage: dec loaded", booted.sh "storage_daemon's sharefs view") · H (storage-check: create and delete through the view) | - | ok (storage-check /dev/dec line with ioctl counts; browser download 2026-12-19) | KEEP (no open driver); `/data/asteroids/no-dec` turns it off |
| A8 | User 0 has no hmdfs mount: storage_daemon mounts hmdfs for started users (100) only, so user-0 apps (com.huawei.hmos.location) get an empty root 0711 `el2/distributedfiles` again, as before A6. While A6's binds served user 0 (2026-12-18), nothing was ever written there (0 files under `/data/service/el2/0/hmdfs/account/data`) | donor behaviour unknown | com.huawei.hmos.location (user 0) | S · - | - | ok (seen empty, unused) | DECIDE: check whether the donor mounts user 0; bind only if an app needs it |
| A9 | No activated theme for user 100: `/data/service/el1/public/themes/100/{a,b}/system` (SceneBoard's `/data/themes/{a,b}/system`) empty since the first boot, so SceneBoard's ThemeService refuses every wallpaper set ("Not found activated theme path", 110012 "set wallpaper not find userThemeList"; the UI says "Unable to apply."; the picked image is copied fine). Cause (2026-12-19, disassembly of `system/lib64/init/autorun/libhmos_cust_init.z.so`, fn at 0x7f08): cust init reads ` devmodel=` (-> `const.cust.devmodel`) and ` vendorcountry=<vendor>/<region>` (-> `const.cust.custPath`, `const.cust.vendor`, `const.cust.region`) from `/proc/cmdline`, which a stock phone's bootloader fills from OEMINFO; ours is M1's `/hmos-ram/cmdline` (common/m1/init) without them, so devmodel fell back to `factory` and the layer list (`system/etc/cust/baselayer.cfg`) had no `hw_oem/HBN-AL10` and so no region layer `region_comm/china` (named only in `hw_oem/HBN-*/etc/cust/parent_cust.cfg`), which holds the only default theme (`resource/themes/theme/default`). Fix, the stock way (branch a9-cust-region): `device.conf` `CUST_DEVMODEL=HBN-AL10`, `CUST_VENDORCOUNTRY=all/cn` (the donor is a China build; no other region exists in its images); `prep.d/30-configs.sh` appends them to the command line. The hand-added preload line in baselayer.cfg is gone (the stock `/preload/${devmodel}/${vendor}/${region}` line now selects it). Side effects of the selection, measured in the donor tree: the region's default theme, icons, wallpapers, fonts, AOD and lock styles, ringtones and haptics, Penglai themes, home grid rules and default workspace, Tips content, wake-word config, SAR/booster/telephony configs and params (inert without a SIM), certification e-labels (stock, kept); `cust/hw/cn` sets `const.cust.cversion=C91`; `const.cust.devmodel=HBN-AL10` is read by libGraphicsGameAware/game_acc_sched (graphics_game_system.json maps HBN to the Kirin CLT platform), libthermal_aware_plugin, libde_xml_parser_ext (display engine), libcamera_network_engine (cloud requests), libgameservice_server, libaam_connection_service, libhmos_fusion_manager (anco: `anco_spec/hw_product/hw_oem/HBN-AL10/parent_cust.cfg`). Kept ours over the stock files (build-etc.sh, bound in 30-configs.sh and re-bound by 65-anco.sh): `hw_oem/HBN-AL10/etc/param/hw_defaults.para` with our name and model (software.model and the satellite parameters left out: `const.telephony.satellite.supported=1` added a "Satellite network" page to Settings, measured 2026-12-20; this phone has no satellite radio), the region's `hw_defaults.para` without `const.product.device_radius=48` (ours stays 44.4). The region's apps: A11 | (nothing: missing input) | wallpaper and theme sets (Settings, Themes, Gallery), lock-screen style | L (prep "cust: devmodel=... vendorcountry=..." or "cust: NOT set") · H (health: cust params and region layer, model kept, theme activated; storage-check: activated theme) | yes | ok 2026-12-20 (asteroids.img 3122c746): layer list `.../sys_prod/variant/region_comm/china:/sys_prod/variant/hw_oem/HBN-AL10:/cust/hw/cn:/preload/HBN-AL10/all/cn`; theme_manager_service activated the default theme ("Stellar Blue", `themes/100/a/system`) by itself during the first boot with the layer, a non-first boot, nothing else needed; a built-in wallpaper and a Gallery photo set on home and lock ("Apply wallpaper to" lock + home, no "Unable to apply"), the photo kept over a reboot; model A059 and name kept, `device_radius` unset (44.4 real), satellite 0; parameter files of layers load low to high and the later wins (cversion C91, build.description from hw_oem/HBN-AL10). Before/after captures in ~/harmony-scratch/a9-theme/ | DONE (PROPER, stock mechanism) |
| A10 | ~~The donor's file indexer `file_monitor_service` (boot-started SA 66070) in none of the port's service lists, and the kernel without fanotify and open_by_handle_at~~ done 2026-12-20 (boot 04684163, vendor_boot fe62bd46, asteroids.img 1f07d523). It never ran, so the on-demand `index_insert_service` (SA 66074) had an empty index and Files' category and source views showed "No content". Now desktop-services.txt installs the donor's own config, whose boot job makes `/data/service/el1/public/file_monitor_service` and `el2/public/file_monitor_service/...`. It scans the raw hmdfs lower folder `/data/service/el2/<user>/hmdfs/account/files/Docs` once (scan.json) into `/data/service/el2/<user>/file_monitor_service/files_sqlite.db`, as user_data_rw with CAP_DAC_READ_SEARCH (no hmdfs, sharefs or DEC on its path), then follows changes with `fanotify_init(FAN_REPORT_DFID_NAME|FAN_UNLIMITED_QUEUE)` and a `FAN_MARK_FILESYSTEM` mark on /data, resolving each event with `open_by_handle_at`. Kernel: `CONFIG_FANOTIFY=y` (moves 7041 symbol CRCs: every module rebuilt) and `CONFIG_FHANDLE=y` (GKI leaves it out: ENOSYS, every event dropped, `processed=0` in its LogEventStats line). Measured: Downloads 2, Audio 1 after a reboot; a browser download in the index within 10 s and shown under Downloads without a reboot; a rename and a delete followed within 12 s. Files that appear while the indexer cannot follow (as between the two flashes) stay out until its next full scan: there is no rescan at boot | the donor's service (desktop-services.txt) and kernel options (harmony.config) | Files' category and source views, recent files, file search | L · H (storage-check.sh: service, index, kernel options, one line per Files view) | yes | ok 2026-12-20 (hands-free: download, rename, delete, views) | DONE (PROPER, the donor's own service; kernel options) |
| A11 | The region layer's nine preinstalled apps kept out (the user's choice, 2026-12-19): `region_comm/china/etc/app/install_list.json` names DroiTong (com.droi.tong), FeedbackAssistant (com.huawei.hmos.fut), HiSkyTone (com.huawei.hmos.hiskytone), HwAIEngine (com.huawei.hmsapp.hiai, 1.1 GB), HwMotionGesture (com.huawei.hmos.motiongesture), HwQuickPay (com.huawei.hmos.quickpay), newcallingdcsdk (com.huawei.hmos.newcallingdcsdk), PenglaiModeAssistant (com.huawei.hmos.penglaimodeassistant), SkyTone (com.huawei.hmos.skytone). build-etc.sh makes empty `install_list.json`, `install_list_capability.json` and `install_list_permissions.json` (the latter two exist for those apps), bound over the region's own by `prep.d/30-configs.sh` (re-bound by 65-anco.sh); the donor's files and the system's own install lists are untouched; the build stops if the region's list stops naming nine apps. Off switch: `/data/asteroids/region-apps` (the stock lists stay; the installer may add them). Not needed for themes: the theme service only allows Penglai as a caller; without HiAI the Themes/SceneBoard AI style, AI sticker and AI expand wallpaper features fail (they also need Huawei's NPU models). com.droi.tong was already installed (2026-12-17, a newer build, not the region's package) and is unaffected | stock installs them | (nothing uses them for themes) | L (prep "cust: region apps kept out", "NOT kept out: n of 3", or "ALLOWED") · H (health: none installed from the region's packages) | yes | ok 2026-12-20 (none of the nine installed from the region; prep "region apps kept out") | KEEP (policy); `/data/asteroids/region-apps` lets them in |
| A12 | `video_processing_service` aborts when a wallpaper is set ("Assertion failed: Can not find OpenCL driver implementation": `libdisplay_aipq_advanced_scale.so` InitGpuContext -> `/vendor/lib64/passthrough/libOpenCL.so` finds no OpenCL implementation, Turnip/Mesa has none here); 10 SIGABRTs on 2026-12-20 at the times of four wallpaper sets, none before (wallpaper sets failed until A9). The sets still succeed (the AI scaling is skipped when the service dies). Restarts of an on-demand service, not render_service/foundation | no OpenCL driver (rusticl/clvk or Qualcomm's would provide one) | wallpaper and photo AI picture-quality scaling | S · H (health: native crashes, service restarts) | - | measured 2026-12-20 | DECIDE (graphics session's list since 2026-12-20, not started): an OpenCL implementation, or keep the AI PQ scaler from loading |

### B. Encryption (fscrypt, EL2-EL5)

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| B1 | `/data` unencrypted (still true, 2026-12-20). The ~20 s stall is gone: init.cfg's `sdc filecrypt init_main_user` timed out because samgr aborted on M1's 0660 `/dev/urandom`; since c396147 (2026-12-17, prep.d/50-devices.sh) it passes and services start ~20 s earlier (`docs/storage.md:64-66`) | storage_daemon's fscrypt path (Huawei key ioctls + TEE) fails | boot time, every EL2+ directory | L (`init_main_user failed`) · - | yes | n/c | DECIDE: the built `.config` has `CONFIG_FS_ENCRYPTION=y` (docs/kernel.md says no fscrypt: stale); keys could come from the software HUKS (no TEE, so protection is against offline reads only). The stall part is done (above) |
| B2 | EL5 key calls answer ENOTSUP (`common/framework/el5_unavailable.c`, preload in installs `build/asteroids/services.sh:63-71`); `el5_filekey_manager` left out (`services.sh:22`) | EL5 needs TEE keys + kernel support | installs of apps declaring EL5 | L first 4 calls, then S · - | yes | n/c | KEEP (needs TEE); log every call or a counter |

### C. Code signing

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| C1 | libcode_sign_utils `mov w8,#-770 → #0`: installd skips fs-verity (`donor/…/patches/patch-code-sign.py:16`) | kernel lacks the code-sign fs-verity ioctl | every HAP install | S (no code integrity at all) · - | yes | ok (installs work) | PROPER: ioctl in `OK66/fs/verity/enable.c`, `include/linux/code_sign.h`; `fs/code_sign` driver and `security/xpm` live in `kernel_linux_common_modules`: absent |
| C2 | libkey_enable `EnableKeyInProfileByRust` → return 0 (`patch-key-enable.py:22-23`); key_enable, code_crypto, code_protect left out | no `/dev/code_sign` | debug-profile installs (our apps) | S · - | yes | ok | PROPER with C1 (common_modules code_sign: absent) |

### D. Memory management (memcg, reclaim, killer)

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| D1 | libmemmgrservice: `ReclaimStrategyManager::Init` failure ignored (`patch-insns.py:89`) | no `memory.app_score`, `memory.name`, per-app memcg | memmgr SA 1909 (IME waits 1.2 s without it), reclaim policy | S · - | yes | n/c | PROPER: `OK66/mm/memcg_control.c:409,423`, `mm/memcg_reclaim.c`, `mm/zswapd*.c` (`CONFIG_HYPERHOLD_MEMCG`) |
| D2 | No per-app memcg, no lmkd, no zram/swap: only the kernel OOM killer (`docs/baseline/2026-12-16.md:83-90`) | as D1 | background app management | S · - | - | n/c | retires with D1 |
| D3 | `/dev/memcg` and `/dev/blkio` are mounted by init's own cfgs since F1 (2026-12-18), without the Huawei memcg files | as D1 | memmgr | S · - | yes | ok (mounted in init, samgr, foundation) | retires with D1 |

### E. Scheduling (RTG, qos_ctrl, Huawei cgroup knobs)

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| E1 | cpuset graphic-high 0-7 → 4-7 (`device/asteroids/sched/cpuset-groups.tsv`, `apply-cpuset-groups.py`) | no CAPACITY placement (qos_ctrl/RTG) | render_service (+8-24 fps) | L at build · - | yes | ok (deployed d37cd038) | DECIDE: RTG is open (`OK66/kernel/sched/rtg/`) but collides with WALT (`CONFIG_SCHED_WALT=m`); qos_ctrl/auth_ctrl (common_modules) absent. Keeping WALT + the cpuset is the low-risk path |
| E2 | Huawei cpuctl knobs (`cpu.boost`, `cpu.top_task`, `timer_slack_*`), `/dev/workingset`, `/dev/iolimit`, Kirin devfreq writes fail (`cgroups.sh:43,49`; `services.sh:13-15`) | Huawei kernel | rss, init.sched.cfg | L (count in boot log: 96 failed of 371 today) · - | yes | ok (counted) | KEEP (Huawei-only); drop the Kirin lines from the cfg at build |
| E3 | **Partly stale (checked 2026-12-20).** Was: SceneBoard in no cpuset/cpu group; gesture start ~200 ms (`STATE.md`). Since the chown/chmod fix (graphics task 5, f21987b; then F1, init's own lines) resource_schedule_service places SceneBoard (graphic while an app is focused, top-app on the home screen). Touch to the first frame is 20-28 ms (graphics round 2026-12-18, "Gesture start"); the ~150 ms to visible motion is SceneBoard's UI thread deciding the transition, not placement | RTG/qos would give its UI thread a QoS level | UI latency | - | - | n/c (placement to confirm on the phone) | open: SceneBoard's UI-thread time; retires with E1 or a cfg rule |
| E4 | resource_schedule_service gets CAP_SYS_NICE (`services.sh:56-61`) | Linux v1 cgroups need it to move other uids | freezer | S · - | yes | n/c | CONFIG |

### F. M1 handoff: mount namespaces and the root

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| F1 | ~~cgroups.sh replay~~ removed 2026-12-18: M1 makes the root rshared before `mount --rbind $ROOT /` (`common/m1/init`), so init's pre-init/init mounts (configfs, /dev cgroup hierarchies, /dev/shm, /module_update, /mnt/sandbox/shm) reach every namespace; prep's configfs mount removed too. `$ROOT/sys` is kept rprivate: shared, netsysnative.cfg's `mount cgroup2 none /sys/fs/cgroup` lands over iSulad.cfg's tmpfs tree there (boot job runs first here) and the Android container gets no cgroup (`0::/`, test boot 1) | (was: no propagation at the handoff) | all cgroup placement, BMS's /config | S (M1 logs if propagation is not set) · - | yes | ok (health.sh "early mounts") | DONE; /sys: KEEP private until the /sys/fs/cgroup order is understood (donor order unknown) |
| F2 | tracefs mounted before the handoff, `trace_marker` 0222 (`prep.d/50-devices.sh:6-7`) | `/sys` stays private at the handoff (F1) | hitrace | L · - | yes | n/c | KEEP while `/sys` is private (F1) |
| F3 | `/system` = overlay over a 1.5 GiB tmpfs upper, `asteroids/system` copied in each boot (`common/m1/init:160-163`, `prep.d/20-overlays.sh:12`) | no rebuilt system image | everything | S · - | yes | ok (13.5 MB in the upper) | PROPER: read-only overlay with our files as a lower layer (Part 3) |
| F4 | `/proc/cmdline` and `/proc/bootconfig` replaced by bound RAM files: `ohos.boot.hardware`, selinux, chip name with NBSPs, `reboot_reason=normal` (`common/m1/init:199-204`, `30-configs.sh:28-37`, `65-anco.sh:11-16`) | params a Huawei bootloader would pass | init, deviceInfo, fusion manager | S · - | yes | ok | PROPER: put them in vendor_boot's bootconfig / boot cmdline (`build/assemble-boot.sh`) |
| F5 | Every partition's `etc/init` hidden, allowlisted set installed (`common/m1/init:189-194`, `20-overlays.sh:9`) | Kirin services | all | S · - | yes | ok | CONFIG (design) |
| F6 | `m2-test.sh`, `hold`, `blackbox` read from `/data/asteroids` by M1/prep as root (`prep.sh:19`, `common/m1/init:210-216`) | dev loop | dev | S · - | yes (absent after wipe) | n/c | DECIDE (dev build only; see group S) |
| F7 | `migrate-userdata.sh` (one-time move from the pre-2026-11-15 layout) | old layout | none now | L · - | yes | n/a | REMOVE |
| F8 | M1 fallback service set `common/m1/etc-init/` (used only if `/asteroids/init` is missing) | boot without asteroids | none | - | yes | n/a | REMOVE (or keep as rescue; one line) |
| F9 | Mount table doubling: HarmonyOS binds the arkwebcore bundle (`/app/el1/bundle/public/com.huawei.hmos.arkwebcore` onto `/data/storage/el1/bundle/arkwebcore` and `/data/app/el1/bundle/public/...`) on every foundation/appspawn start, inside a shared peer group (`shared:41`, root rshared since F1/8a13a1a): each bind propagates to every existing copy, so the count doubles per foundation restart (every render_service restart restarts foundation). 2026-12-19, uptime 10.4 h, after ~15 restarts: 65,881 mounts, 4 x 16,384 arkwebcore entries; reading /proc/mounts took 96 s, grep/umount on it spun, restart scripts timed out. Evidence: `~/harmony-scratch/evidence/mounts-20261219.txt`. A reboot clears it | nothing (a side effect of F1's rshared root) | every /proc/mounts reader, app spawn, health.sh | S · H (health: mount count) | yes | measured | PROPER: make `/data/storage` a private self-bind before HarmonyOS binds into it. Not from prep.d: tried 2026-12-20 (asteroids.img dd796cb8, `prep.d/41-storage-private.sh`), the bind was made private but `common/m1/init` runs `mount --make-rshared $ROOT` after prep.sh, just before the handoff, and both copies ended in a shared group again; dropped, phone back on 9249fbc7. Not from `common/m1/init` either: tried 2026-12-20 (init_boot 72eb47c7, a private self-bind of /data/storage after the rshared line, before the rbind onto /; /data/storage came up private), and the arkwebcore entries still went 3, 7, 15 over three spaced render_service restarts (/data/storage mounts 3, 5, 9). The binds are not children of /data/storage's propagation: each lands as a peer of /data itself (`shared:51`), one a self-bind on `/data/app/el1/bundle/public/com.huawei.hmos.arkwebcore`, one on `/data/storage/el1/bundle/arkwebcore`, each stacked on the copies before it. They are the `mount-paths` of appspawn's render sandbox in `/system/etc/sandbox/appdata-sandbox.json` (`sandbox-root /mnt/sandbox/com.ohos.render/<PackageName>`, nwebspawn's ArkWeb renderer, `bind rec` from `/data/app/el1/bundle/public/<arkWebPackageName>`), which reach init's namespace through the shared root. Rolled back to init_boot 5d4a5c0e (storage-check 27 ok, health 87 ok); branch deleted. Next to look at: how that sandbox's root is set up (it should be a slave or private copy, so its binds stay inside it), and whether /data needs to be shared at all after the handoff (only hmdfs/sharefs mounts under /mnt need to reach the apps) |
| F10 | `/dev/null` found as a regular file (2026-12-19 09:51, root 0644, 182 bytes, holding capture_scanout's stderr): something unlinked the node, then `svc/capture.sh`'s `>/dev/null 2>&1` recreated it as a file. The unlink is not found: not our scripts (searched for rm/mv/cp/output paths on it), netmanager_base.cfg only reads it (`cp -n /dev/null ...`); it fell within a render_service/foundation restart; `/dev` is one tmpfs shared by M1 and HarmonyOS (and seen by the anco container setup). Seen again at 10:56 (content: capture_scanout's output again; within a minute of tapping Control Center's Screenshot and Screen recorder tiles; a repeat of both taps did not reproduce it). Restored by hand both times (`mknod c 1 3`, `dev_null_file`); bogus files kept at `/data/asteroids/devnull-bogus-0951.txt` and `-1056.txt`. A kprobe on vfs_unlink filtered to the name `null` runs in trace instance `/sys/kernel/debug/tracing/instances/devnull` until the next reboot: `grep asteroids_unlink .../instances/devnull/trace` names the process | - | everything that writes to /dev/null | S · H (health: /dev/null is a character device) | yes | ok (health.sh "/dev/null") | DONE 2026-12-19: the unlinker was ours. The vfs_unlink probe caught `cp` removing `null` at the start of every anim-bench gesture run: `scripts/anim-bench-phone.sh` called its `hsh` helper with `/dev/null` as the output file, and busybox `cp` deletes a destination that is not a regular file and writes a new file there (the first writer afterwards, often capture.sh's `>/dev/null`, filled it). Fixed in the helper (no output file, no cp); the health line stays |

### G. Boot completion and display wake

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| G1 | Was: `setparam bootevent.boot.completed true` + `stop bootanimation` on `init.sceneboard.finish`. Measured 12-17: 18 of 19 boot events report; `bootanimation.finished` never did because the animation was stopped (177 of 241 frames) before its end, where it sets it | the forced job itself | powermgr, asteroids_booted, slot success | was S | yes | ok (measured) | PROPER, done in the repo (2026-12-17, not deployed): forced job removed, `svc/bootevents.sh` logs init's own boot completed or the missing events, health check; risk: if `launcher.ready`/`lockscreen.ready` wait for boot completed, it never comes and the 120 s fallback runs booted.sh |
| G2 | Display wake loop (`svc/booted.sh`) | G1's wake reached powermgr too early | first screen-on | L · H (fallback flagged) | yes | ok | kept as a logged fallback only |
| G3 | Direct scanout off during the boot animation via `/dev/sheng-display-route-mode` (`platform/qcom/boot/svc/route.sh`, `booted.sh:27`, `composer_vdi.cpp:26-33`) | render_service stalls the animation with direct scanout (cause unknown) | boot animation | S · - | yes | n/c | KEEP until G1/G3 root cause; add a log line when the composer reads the file |
| G4 | **Open (row added 2026-12-20; was only in docs/boot.md and TRIAGE.md):** the time from the handoff to samgr ready varies 15-35 s between boots with the same images (`ohos.boot.time.samgr.ready` 15.4 s on one boot, 31.8-35.0 s on the next three; docs/boot.md "Open"); not explained by prep | - | boot time, everything after samgr | - · - | - | measured 2026-12-16/17 | OPEN: a bootchart/hilog timeline of handoff to samgr over several boots (TRIAGE step 0) |

### H. Service set

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| H1 | `"critical"` stripped from every donor service, list sent to /dev/null (`build/make-services.py:28-30`, `services.sh:11-29`) | crash → reboot loops during bring-up | all | **S**: 5 native crashes today went unreported · H (crash count only) | yes | ok (stripped) | KEEP for now; harden: log the stripped list at build, health check per core service restart count; restore `critical` for samgr/foundation/render_service once stable |
| H2 | 70 of 290 (file_monitor_service added 2026-12-19) donor `system/etc/init` cfgs left out (`donor/…/{base,desktop,ondemand}-services.txt`); each one's dependants and status listed in framework.md, "Donor services in the image that we don't start" (2026-12-19) | bring-up allowlist; TEE/code-sign/hmdfs where known | callers wait out SA load timeouts (`scripts/missing-services.sh`) | S · - | yes | n/c | DECIDE per service; first look at hiview/hisysevent/faultlogger (SA 1201, 65850: telephony and wifi degrade), thermal_manager/protector, screenlock, accessibility, watchdog, satellite (doc says out, list has it in) |
| H3 | Only 9 of 43 chip_prod HDF hosts started (`services.sh:29-31`): no power, battery, sensor, vibrator, light, usb, codec, fingerprint, face, thermal hosts | Kirin drivers behind the donor's hosts | all HDIs | S · - | yes | n/c | PROPER per HDI (group I) |
| H4 | audio_server/audio_host, bluetooth, softbus, fusion_connectivity redefined with hand-copied permission lists and condition starts (`asteroids-desktop.cfg:46-100,190-300,416-525`) | HDIs come from Android-side bridges and must be up first | audio, BT, softbus | S (permission drift vs donor) · H (audio_server, bluetooth_service) | yes | ok | KEEP; generate the cfgs from the donor's at build instead of copying |
| H5 | `sensors` service disabled + condition start on `bootevent.sheng_sensor_hdi.ready` (`services.sh:41-47`, `sensors.sh:13`) | our sensor publisher comes up late | sensors | L · H | yes | ok | retires with I3 |
| H6 | bluetooth_service.json `run-on-create`, `auto-restart: false` (`build-etc.sh:37-38`) | BT SA started by our cfg | BT | S (a crash stays down) · H | yes | ok | KEEP; let it auto-restart or add to health restart counts |
| H7 | init.sched.cfg Kirin-only writes left in, failing (`services.sh:13-15`) | Kirin | - | S (init errors) · - | yes | n/c | REMOVE at build (with E2) |

### I. HDI services hosted outside HDF

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| I1 | Battery publisher: donor battery service registered by raw sbuf, `while(!stop) sleep(1)` (`common/battery/native_battery_hdi_publisher_v131.cpp`) + charge adapter (µA→mA, qcom-battery sysfs) | power_host not started | powermgr battery, UI level, charging badge | S (exit 2 if its log file is missing) · - | yes | n/c | PROPER: `DP/battery/interfaces/hdi_service` in our own HDF host; the sysfs mapping stays as device config |
| I2 | Power publisher (`common/power/native_power_hdi_publisher.cpp`), sysfs power chowns (`asteroids-desktop.cfg:35-43`) | as I1 | suspend, running locks | S · - (suspend-report.sh) | yes | n/c | PROPER: `DP/power/interfaces/hdi_service` |
| I3 | Sensor publisher + SSC backend over Android's sscrpcd (`platform/qcom/sensors/sheng/*`); proximity synthesised (0/5 cm) | sensor_host not started; Qualcomm sensors behind closed sscrpcd | sensors, SceneBoard | L · H | yes | ok | KEEP backend (closed SSC); PROPER host: `DP/sensor` service in HDF with our backend as its VDI |
| I4 | Vibrator publisher + RichTap server under agmplay (`device/asteroids/vibrator/*`) | closed RichTap engine | haptics | L · H | yes | ok | KEEP (closed engine); host via `DP/vibrator` |
| I5 | Motion VDI synthesising rotation from the accelerometer; `asteroids.motion.force_rotation` test hook (`platform/qcom/motion/motion_vdi.cpp:16-17`) | no motion HDI | auto-rotate | S · - | yes | n/c | KEEP (ours); remove the test hook from user builds |
| I6 | libmovement_ar AR-HDI retries 21 → 2 (`patch-insns.py:95`) | no activity-recognition HDI | msdp | S · - | yes | n/c | PROPER: IDL in `~/harmony-build/ohos/src/drivers_interface/activity_recognition`, implement over SSC |
| I7 | Fingerprint, USB (MTP/OTG), light HDIs missing (checked 2026-12-20: thermal is hosted since 2026-12-17, I8; the Control Center flashlight works through the camera torch, docs/camera.md, so the missing light HDI costs no flashlight) | hosts not started / Goodix TA in QSEE | fingerprint, USB file transfer and OTG, indicator lights | - | - | n/c | fingerprint KEEP-parked (closed TA); USB PROPER: `DP/usb` |
| I8 | Thermal: SA 3303 ran without an HDI (no temperatures) | power_host not started | skin/charger/USB temperature, apps' thermal level | S · - | yes | n/c | 2026-12-17: donor thermal HDI hosted, our config from `device/asteroids/thermal/*.tsv` with build guards (observe-only, deployed 7696d31f). 2026-12-18 (deployed, tested with emul_temp): ACTIVE: brightness caps through the kernel's `panel0-backlight` cooling device, battery-current caps through `/proc/charger/scenario_fcc` (Nothing's own charge-service node; the `battery` cooling device takes writes the firmware ignores) as node actions (the service's `lcd`/`current` reach no hardware here), Nothing OS's thresholds where known, shutdown at a 68 C battery held 60 s on both zones (build refuses < 60 C and the service's one-sample `shut_down`), no CPU caps; `svc/thermal.sh` logs every engage/release and mismatch, `scripts/thermal-test.sh` (emul_temp), health. Remaining: skin = board_ntc alone (Nothing's estimate is cam_ntc-weighted, 2 of its inputs aren't registered); the charger firmware's JEITA/stop limits unmeasured; a thermal shutdown skips powermgr's shutdown callbacks (`reboot shutdown`) |

### J. TEE replacements (HUKS, user auth, PIN, keys)

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| J1 | Software HUKS engine under `libhuks_ca_hdi.z.so`'s soname (`common/framework/build-huks-engine.sh`) | iTrustee CA | huks SA 3510, asset, app key APIs | L (hilog) · - | yes | n/c | PROPER already (`~/harmony-build/ohos/src/security_huks`); software-only by necessity. Add a health check (SA 3510 present) |
| J2 | `huks_engine_extra.c`: KEM encapsulate/decapsulate NOT_SUPPORTED | Huawei KEM extension | unknown callers | S · - | yes | n/c | KEEP; log each call |
| J3 | `libsheng_account_hmac.so` preloaded into accountmgr, plaintext key file (`common/framework/account_hmac.c`) | HUKS was dead when written | account file integrity | **S** (no log on any error) · - | yes | n/c | REMOVE after a test that accountmgr works on J1 (needs a wipe or key migration) |
| J4 | libdbkeys (`db_key.c`) + import renames in three donor DB libraries (`patch-huks-imports.py`, `prep.d/40-data.sh:22-29`) | as J3 | RDB/KV encryption, distributeddata | **S** · - | yes | n/c | REMOVE after the same test (migration hazard: existing encrypted DBs) |
| J5 | Software user_auth (OpenHarmony service + GetAllUserInfo fix) + 4.1→4.0 adapter dropping `credentialIdList`/`additionalInfo` (`common/useriam/*`) | TEE user auth | lock screen | L (IAM hilog) · - | yes | ok (PIN enrolled 12-16) | PROPER already (`DP/user_auth/hdi_service`); build the 4.1 backend to drop the adapter |
| J6 | Software PIN (OpenHarmony pin_auth), `PinAuth::Init` wrapper, 96→64-byte pinData patch (`common/pinauth/*`) | TEE PIN | lock screen | L · - | yes | ok | PROPER already (`DP/pin_auth/hdi_service`); a newer pin may drop the patch and the wrapper |
| J7 | Guest keymaster software-only: `const.tee.hwkeymaster.enable=false` (`65-anco.sh:85-89`), keystore_anco removed (`build-anco-adreno.sh:46`) | no iTrustee | Android apps' keys | L (bind failure) · - | yes | n/c | KEEP (closed TEE) |
| J8 | Huawei attestation, AppGallery, store apps | TEE-signed TA and keys | Weather, Maps, DroiTong download | - | - | - | KEEP-parked (`STATE.md`) |
| J9 | Celia Keyboard languages enabled by writing its `pref_active_language_list` and dropping AOSP LatinIME dictionaries into its el1 `files/dict` (`common/apps/celia/seed-celia.sh`, docs/apps.md) | language packs download behind attestation (J8) | Celia: en_US, ru, bg | L (`health.sh` keyboard lines) · - | yes | ok (2026-12-17: all three switch and predict, survive a reboot) | KEEP until packs can be obtained |
| J10 | Celia's main HAP patched (rawfile only: Bulgarian in place of Filipino, `patch-celia.py`), re-signed with ours, bound over /system/app/CeliaKeyboard at boot (`common/boot/prep.d/25-celia.sh`, only over donor HAP 13f0e24f) | Celia has no Bulgarian; a re-signed install is refused (capability list pins Huawei's signature) | Celia keyboard, IMF subtype InputFilService | L (prep logs every branch; `health.sh`: donor hash, bind active) · - | staged copy and dictionary are on /data (yes) | ok (2026-12-17, reboot survived; 2026-12-18 no-celia rollback tested both ways: donor HAP runs, en/ru fine, bg item stays in Manage but leaves the switcher, no crash) | KEEP as a workaround on a closed app: redo per Celia version, Filipino unusable, space bar says Русский. PROPER: our own keyboard with the LatinIME engine |

### K. SceneBoard and framework client patches (donor binaries)

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| K1 | libaudio_policy_client non-blocking (`patch-insns.py:18`) | audio_server late | SceneBoard | S · - | yes | n/c | REMOVE after a boot test (audio is up now) |
| K2 | libsensor_client Load→Check SA (`:24`) | sensors late | every sensor client | S (no retry) · - | yes | n/c | REMOVE after test |
| K3 | libwifi_sdk Get→Check (`:32`) | Wi-Fi SA late | SceneBoard speed widget | S · - | yes | n/c | REMOVE after test |
| K4 | libnet_tether_manager_if Get→Check, SA 1154 (`:36`) | tether SA absent | SceneBoard | S · - | yes | n/c | REMOVE after test (check SA 1154 runs) |
| K5 | libsps_privacy_indicator Get→Check, SA 0x1022a (`:28`) | Huawei SA never runs | SceneBoard | S · - | yes | n/c | KEEP (Huawei SA) |
| K6 | libcli_tool_client load wait 4 s → 100 ms (`:52-53`) | CliToolMgr SA absent | callers | S · - | yes | n/c | KEEP |
| K7 | libsensor_utils ReadFromParcel order (`:63-65`) | donor bug | sensor ranges | S · - | yes | n/c | KEEP (bug fix in closed code) |
| K8 | libtime_system_ability clock-12 timerfd skipped (`:71-73`) | HongMeng clock 12 (not in Linux or OK66) | time_service timers | S · - | yes | n/c | KEEP |
| K9 | libpowermgrservice input-active interval → 0 (`:98`; comment misplaced at `:55-58`) | screen dimmed under the finger; root cause unknown | screen-off timer | S · - | yes | n/c | DECIDE-investigate (multimodalinput SubscribeInputActive); KEEP meanwhile |
| K10 | librender_service_base TF_SYNC: in the table, never applied (`patch-insns.py:105-107`, `check-known.txt`) | superseded by the binder one-way pid | none | - | - | - | REMOVE |
| K11 | `libsheng_sceneboard_optional_sa.so`, `libsheng_wifi_ui_unavailable.so` built and shipped, preloaded nowhere (`build/asteroids/framework.sh:60-68`) | - | none | - | - | - | REMOVE |
| K12 | `patch-insns.py` accepts an already-patched word silently; three patchers use a hard-coded TEXT_DELTA (TRIAGE) | - | build | S · check.py | - | - | KEEP; fail on already-patched unless asked |

### L. Display, GPU, boot animation

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| L1 | libdisplay_composer_service_1.5: two `HdifdParcelable::Move` NOPed (`patch-insns.py:81-82`) | Huawei build leaks a present-fence fd per frame | composer_host, render_service | S (would show as an fd leak) · - | yes | n/c | PROPER: build the community composer service from `DP/display` |
| L2 | Boot animation: launcher + Vulkan shim writing the Skia context at a hard-coded offset +328 (`common/services/bootanimation_*`), donor binary patched full-screen (`patch-bootanimation-fullpic.py`) | donor bootanimation never sets the Vulkan context | boot animation | L · - | yes | ok (21.6 fps) | PROPER: OpenHarmony bootanimation from `G2D/frameworks/bootanimation` |
| L3 | DDGR off `persist.rosen.disableddgr.enabled=1` (`device/asteroids/asteroids.para:2`) | Huawei-only Vulkan extensions | render_service | S · - | yes | n/c | KEEP (closed extensions) |
| L4 | HDR off: hdrimage/hdrvideo 0, hdr_picture/AI-HDR false (`gpu.sh:28-29`, `build-etc.sh:27-29`) | no RGBA_1010102/P010 in allocator and Turnip | Gallery, render_service | S · - | yes | n/c | PROPER later: 10-bit formats in our buffer VDI + Mesa |
| L5 | HGM: 120 Hz strategy fixed, LTPO off (`device/asteroids/display/patch-hgm-policy.py`) | no LTPO | refresh policy | L at build · - | yes | n/c | CONFIG |
| L6 | Turnip: OHOS imports outside the heap budget, one BO per dma-buf, orphan release every 16 imports (`platform/qcom/gpu/patches/turnip-asteroids.patch`) | render_service never frees imports (donor leak) | render_service memory | S (counters in render-mesa.log) · - | yes | n/c | KEEP (donor leak); log the orphan count to the boot log, health threshold |
| L7 | Mesa/Zink OHOS platform patches (`turnip-asteroids.patch`, `zink-ohos.patch`, `build-zink.sh` seds: preTransform identity, extent, sync gate, usage bit 15) | no Mali; OHOS window system | every GL/Vulkan client | L at build | yes | ok | CONFIG/ours (upstreamable); two sources of truth: `port-turnip-ohos.py` is never run → REMOVE it or mark historical |
| L8 | Turnip as `vulkan.hvgr_v200.so`, Zink as `libEGL_impl`/`libGLESv*_impl` (`gpu.sh:13-18`) | donor wrapper loads by fixed names | all | L · - | yes | ok | CONFIG |
| L9 | render_service launched via `render_service_launcher` (`common/services/render_service_launcher.c`): stderr to `/data/local/tmp/render-stderr.log` (opened with O_CREAT since 2026-12-18; starts without it if it can't), `MESA_LOG_FILE`, Turnip's pipeline cache in `/data/service/el0/render_service/mesa_cache`; `MESA_LOG_LEVEL=debug` dropped (it logged nothing) | capture Turnip stderr; the shader cache | the whole UI | S · - | yes | ok | KEEP (dev build: stderr capture goes with the S2 dev/user flag); health.sh GPU shader cache line |
| L10 | Composer vsync thread 5 ms poll while vsync off (`composer_vdi.cpp:286`); software vsync (no chipset_vsync_service) | - | CPU | S · - | yes | n/c | KEEP (ours; fix in the VDI) |
| L11 | `persist.window.screen.dpi=460` set by hand (`docs/display.md:42`) | donor default 540 | UI scale | S · - | **no** | ok (460) | REMOVE as hand state: put it in `asteroids.para` (CONFIG) |
| L12 | Anco display: guest UBWC off, guest libgui patched to the old delegator protocol, QTI gralloc handle conversion (`build-anco-adreno.sh:42,189-205`, `platform/qcom/display/gralloc_priv.cpp`) | Kirin broker/libdelegator | Android apps' display | L at build · - | yes | n/c | KEEP (closed broker) |
| L13 | Composer direct scanout: a commit that finds the previous one still pending (EBUSY) is retried blocking; a failed direct commit falls back to client composition (a GPU redraw) for that frame (`composer_vdi.cpp` SubmitDirect, CommitFrame) | one in-flight atomic commit per CRTC in DRM | render_service frame pacing | S (shows as `busy_total`, `direct_failures` in the composer's hilog submit line) · - | yes | ok | KEEP (standard DRM pacing); `health.sh` display line |
| L14 | Drawing particle backend on the CPU: `libasteroids_particles.so` (`common/services/particle_preload.cpp`), preloaded into render_service by `render_service_launcher`, interposes `ParticleBuilder`/`ParticleEffect` and `CoreCanvas::DrawParticle`; runs a C++ port of `GEParticleAblationFilter`'s one SkSL compute program (pinned by hash) and DDGR's particle draw (recovered from the donor's `libddgr.z.so`: soft disc, PLUS) | particles exist only in DDGR (L3); without it notification delete and clear-all draw the raw card ~2x over the shade for ~0.6 s | notification delete/clear-all (any other particle program: logged, still glitches) | L · H | yes | ok (67bf2b14: delete and clear-all dissolve; mask read on the GPU at 1/4 size, one frame late: ~5 ms render-thread CPU per frame for ~0.5 s, was ~7) | KEEP (closed: DDGR is Huawei's; proper = DDGR or a Ganesh compute path); self-check pins the donor code by hash and disables itself, loudly, on a mismatch; health.sh particles line |
| L15 | UBWC screen buffers: the allocator (`buffer_vdi.cpp`) lays out RGBA8888 buffers requested with exactly HW_RENDER\|HW_TEXTURE\|HW_COMPOSER\|MEM_DMA (render_service's screen buffers: OpenHarmony's AFBC request) as Qualcomm UBWC and puts DRM_FORMAT_MOD_QCOM_COMPRESSED in the handle's two reserve ints; Turnip's OHOS import (turnip-asteroids.patch) and the composer (AddFB2 with the modifier) read it. Fallback: `/data/asteroids/no-ubwc`, or a `failed-*` marker in `/data/asteroids/ubwc` left by the composer (AddFB2 refused) or Turnip (bind refused): new screen buffers linear. Kept workarounds inside it: (a) the allocator gives a CPU map of a UBWC buffer (render_service maps every buffer it allocates and fails the allocation otherwise) and logs it: a CPU reader would see compressed bytes; (b) `capture_scanout` reads UBWC through a Turnip readback (`common/services/ubwc_readback.c`). `snapshot_display` fails to write and the Control Center screen recorder says "Recording failed", both with or without UBWC (2026-12-19, not investigated; the screenshot tile works); `capture_scanout` sometimes returns an old frame while the screen is idle (2026-12-20: the same 3-minute-old picture from two of render_service's screen buffers while the panel showed the current one; frames taken during motion are current), not investigated | Kirin's AFBC screen buffers | Turnip, SDE, render_service | L · H (health: scan-out modifier, off-switch, markers) | yes | ok (MISR check equal; deployed) | PROPER (open paths: Mesa's modifier import, SDE's AB24/5/1); the reserve-int convention is ours, documented in buffer_vdi.cpp |
| L16 | **Parked by the user's decision (2026-12-20): Batteries card cut in half on the leftmost page.** Reproduce: leftmost page (negative screen) with the two-card stack showing Batteries in front (the stack rotates its front card with "Live service updates" on a timer, and is sometimes absent after a reboot until a pull-down refresh); 15 s of right-swipe overscroll nudges (`tap swipe 620 1500 520 1500 400; sleep 0.15; tap swipe 520 1500 620 1500 400`) while capturing with `capture_scanout <f> 3`; `detect2.py` flags frames whose top card has < 0.75x the median card rows. Frequency: single frames, ~2-5% of captures (0-4 per 15 s run of ~35-40 captures; 5 in 6 runs on 2026-12-20). Established: on cut frames the stack's offscreen is allocated 1024x256 instead of 1024x1024 (Turnip dump, rd2 submits 05873/05875 vs 05871), i.e. ~254 rows (555 - 301) instead of 555, and everything below is lost; that offscreen is the stack's blend layer, `RSPaintFilterCanvasBase::SaveLayer+0x18c` calling SaveLayer without bounds, so Skia sizes it from the device clip, which on cut frames ends at screen y 555. The rect/irect/rrect clip sequence on that canvas is the same in cut and normal frames. Hides it (not a fix): `persist.sys.graphic.filterCacheEnabled 0` (render_service restart): cc-open 108-110 -> 62 fps, app-open GPU 6.5 -> 8.4 ms. No effect: partial render, UIFirst, occlusion, `rosen.cachedblurpartialrender.enabled`; TU_DEBUG=sysmem only rarer. Ruled out: Turnip and Skia (the GPU executes the scissor it is given), a GPU/display race (only one layer, full-width bins), a shifted transform at the stack's clip (read from the wrong SkCanvas record; the current MCRec is at SkCanvas+0xc40, SkM44 at +0x18, tx/ty at +0x48/+0x4c), layer-part render and upstream's `IsTransparentNode` fix (21ecd3bb70, f9cf38ca98, 06ca625e5e: never called on this page). Next step planned: `probe5.sh` (one ~15 min run): ClipRegion, ClipPath, ClipRoundRect(RectF) and ResetClip (not yet recorded; RS applies dirty/occlusion regions through ClipRegion), the stack's clip and SaveLayer with the real MCRec, and Skia's device clip bounds inside `SkCanvas::computeDeviceClipBounds` (libskia_canvaskit file 0x40e694) with the caller; then compare with upstream graphic_2d and fix per the workaround rules. Where: `docs/baseline/2026-12-16-graphics.md` section "Batteries card cut in half on the leftmost page"; scratch `~/harmony-scratch/widget/` (probe*.sh, repro-probe15.sh, detect2.py, seq.py, tm.py, sym.py with maps-new.txt and the *.syms exports; recordings lp1-4, tm1-3, cd1-3 with traces; Turnip dump rd2); copies of the scripts as `widget-*` in the boss's side-session notes folder. Uprobe gotcha: read the instance buffer before deleting the events (deleting clears it) | none (the cut is the fault) | render_service (donor), SceneBoard negative screen | S · - | - | measured 2026-12-20 | PARKED (user, 2026-12-20) |

### M. Telephony

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| M1 | AT proxy `asteroids_atd` speaking Huawei's AT dialect over the modem's 3GPP AT channel, with QMI voice/WMS/NAS/UIM events replacing the polls (`platform/qcom/modem/asteroids_atd.c`) | no Balong modem; OpenHarmony's reference RIL vendor lib speaks AT | all telephony | L · H (cellular-check) | yes | ok (5 QMI registrations, registered) | PROPER (in progress): native QMI vendor lib; the QMI side is open (libqmi service definitions at `~/harmony-build-ref/tmp-libqmi`, read-only; ModemManager absent) and ours |
| M2 | Faked answers: `^MONSC/^MONNC` NONE, NR reported as LTE, no-subscription ERROR → "not registered", emergency never reported (`asteroids_atd.c:470-483,789,1160-1166`) | SceneBoard draws nothing for NR; no cell info source | status bar, emergency calls | **S** · - | yes | n/c | PROPER with M1 (QMI NAS cell info, real RAT) |
| M3 | ril-vendor source patches (per-slot channel, CGMR, both-slot radio state, IMSI/operator lengths, data iface/auth/link info, CME 10/13, slot-2 CFUN) (`patch-ril-vendor.py`) | reference lib vs donor libhril and this modem | telephony | L at build (asserts) | yes | ok | CONFIG/ours; upstreamable bug fixes; retire with a QMI vendor lib |
| M4 | rmtfs patched to msm_sharedmem UIO (`patch-rmtfs.py`); tqftpserv path sed (`build-modem.sh:37`) | vendor kernel exposes the carveout as UIO | modem EFS | L · H (mss running) | yes | ok | CONFIG |
| M5 | rmtfs, tqftpserv, asteroids_uim, pd-mapper started as M1 orphans with log-grep readiness, never restarted (`svc/modem.sh`, `prep.d/70-audio-dsp.sh`) | no supervisor before the handoff | modem, audio | S (a death stays dead; pd-mapper's publish timeout ignored, `70-audio-dsp.sh:8`) · H (remoteproc state only) | yes | ok | KEEP (open code, ours to supervise); harden: log the timeout, health check each pid, respawn or init services |
| M6 | VoLTE/IMS absent (CS fallback); SIM PIN, slot 2, MMS, emergency calls not done (`docs/modem.md`) | AP-side IMS services | 4G-only networks | - | - | - | DECIDE later (needs carrier config, read-only study first) |
| M8 | **Open fault**: the long-running Messages process (`com.ohos.mms`, Huawei app) stopped storing received SMS about an hour into a boot (2026-12-17 22:07 to the 23:12 reboot, ~6 messages): telephony acked, the `com.ohos.mms:staticSubscriber` process parsed and handed over (`SmartMmsServiceRpcService: connectService startAbility`, main process ran `parseSmsType`), but no `handleNotification`/`sendNotification` and no row in `sms_mms_info`; the subscriber died after 15 s and the message was lost. Freezer: not involved where sampled (23:07-23:12, nothing mms/sms/telephony in the Frozen group every 0.5 s); onset at 22:07 not sampled. Cleared by reboot, not seen in the rest of the round | nothing (not ours) | SMS in | **S** (messages lost silently) · H (cellular-check: SMS store vs acked) | - | seen once | OPEN: next time capture full hilog of `com.ohos.mms` and foundation around one lost message; not chased (2026-12-18) |
| M7 | `/data/asteroids/modem-state` holds IMEI/IMSI/ICCID in clear for anco_vrild (`asteroids_atd.c:684-685`) | anco virtual RIL reads a file | anco | S · H (age) | yes | ok | KEEP; mode 600 root is set; move to a socket later |
| M9 | **Open (row added 2026-12-20):** no calls or SMS reached the phone for ~10 min while mobile data was off (Wi-Fi on), 2026-12-17, image 99612dab: the modem sent no call or WMS event at all while +CREG/+CGREG said registered on LTE; the operator's missed-call SMS came when data came back. A second spell, 2026-12-18, 6 min with data on and Wi-Fi off, after a declined call (callers heard "not reachable", NAS CS+PS throughout). Reading: network-side reachability, suspected the internet PDN being the LTE attach default bearer (profile 1 empty APN). The data-off reproduction (2026-12-18, Wi-Fi off, data off 3.6 min; Wi-Fi on 2.3 min) rang both times, CS+PS throughout: not reproduced; the asteroids_data teardown change was not made (docs/baseline/2026-12-16-telephony-tests.md) | - | incoming calls and SMS | S (nothing reaches the AP) · H (cellular-check flags an LTE service domain other than CS+PS) | - | seen twice, not reproduced | OPEN: next time note the time, with asteroids_voicelog and the NAS service-domain sampler running |
| M10 | **Telephony tests not yet run (row added 2026-12-20).** The 2026-12-16 deferred tests (S1 x3 on the WMS path, network steps L and B) ran on 2026-12-17/18 and passed. Still not run: an SMS to the phone with mobile data off (the user could not send one in the data-off test), +CLCC's slow-retry branch (needs a call while +CLCC fails), a waiting call's reject on its own (only inside the conference sequence), a SIM in slot 2 | - | SMS in, calls | - · - | - | - | OPEN (tests, the user's time) |

### N. Wi-Fi, Bluetooth, GNSS

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| N1 | Country code: libwifi_hal_hw `SetCountryCodeCommand` patched in wifi_host's memory by an LD_PRELOAD thread (`platform/qcom/wifi/sheng/country_code_v134.c`, `runtime_patches.py:59`) | Huawei vendor command qcacld lacks | hotspot | L (`wifi-country-code.txt`) · - | yes | ok ("left to the driver") | PROPER: nl80211 regulatory in an OpenHarmony WLAN HAL (`DP/wlan`) |
| N2 | `CMD_WIFI_CATEGORY` private ioctl answered (`wifi_category_ioctl_v134.c`) | Huawei HAL ioctl | Wi-Fi 6/7 label | S · - | yes | n/c | retires with N1; else KEEP |
| N3 | icnss2: no wait for the modem's DMS MAC (`platform/qcom/wifi/icnss2-no-dms-mac.patch`) | "no modem" (stale: the modem runs now) | Wi-Fi bring-up; chip MAC used instead of NV MAC | L · - | yes | n/c | REMOVE-test: drop the patch and check Wi-Fi start time with the modem up |
| N4 | Wake-on-WLAN "any" set after polling phy0 up to 120 s (`platform/qcom/wifi/wowlan.c`, `booted.sh:24-26`) | qcacld teardown aborts suspend | suspend | L · - | yes | n/c | KEEP (device need); health check |
| N5 | Bluetooth: QTI HAL under the agmplay bridge, sheng's libbt_vendor bound over the donor's, restart chain in shell (`platform/qcom/bluetooth/sheng/*`, `svc/bt-bridge.sh`) | closed QTI BT HAL | BT | L · H | yes | ok | PROPER (larger): upstream `hci_qca` supports WCN6750 (`~/harmony-build/src/kernel/drivers/bluetooth/hci_qca.c`) + OpenHarmony HCI HDI (`DP/bluetooth/hci/hdi_service`); needs serdev DT and kernel BT config instead of btpower/ttyHS0 (unverified for this DT). KEEP meanwhile |
| N6 | BD address random `22:22:xx`, generated once (`bt-bridge.sh:3-22`) | real address in NV not read | BT pairing identity | S · - | **no** (regenerated: devices must re-pair) | n/c | PROPER: read it from NV over QMI (ours, as the modem is up) |
| N7 | GNSS vendor adapter over QMI LOC; no fix yet; NMEA unsupported (`platform/qcom/gnss/asteroids_gnss.c`); build hides compile errors (`build-gnss.sh:19-20`) | Huawei GNSS chip | location | L · - | yes | n/c | KEEP (ours, proper shape); ephemeris/position injection accepted and dropped with success (`asteroids_gnss.c:636-675`): return not-supported or implement QMI LOC inject; fix the build pipe |
| N8 | NearLink off (`build-etc.sh:26`) | no radio | - | S · - | yes | - | CONFIG |

### O. Audio, camera, media (Android-side bridges and fakes)

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| O1 | PAL server under agmplay's `__libc_init`, PAL context manager off, mixer/backend RAM overlay, `pal_no_hwbinder` (`platform/qcom/audio/*`, `svc/android-root.sh:42-51`) | closed AudioReach/PAL needing Android | audio | L · H | yes | ok | KEEP (closed); respawn and health present |
| O2 | ADSP restarted if no sound card in 5 s (microphones then dead) (`prep.d/70-audio-dsp.sh:9-11`) | pd-mapper race | audio | L · H (write failures) | yes | ok | KEEP; health line for "ADSP restarted" |
| O3 | Audio policy without offload (`build-etc.sh:41-43`) | VDI implements plain render only | music power | S · - | yes | n/c | KEEP (ours to extend) |
| O4 | Camera: CamX bridge in a tmpfs root with a copied `/dev`, ICP firmware copied to /data and prepended to `firmware_class.path`, CamX overrides (MFNR off), faked abilities (the 35 mm-equivalent focal length the app needs, Photo/Video modes only; all three back lenses, ultrawide/main/tele, through the zoom bar W/1×/2×/4×, docs/camera.md: per the user, 2026-12-20, "the camera has all the lenses"; to be re-measured) (`platform/qcom/boot/svc/camera.sh`, `camera_host.cpp`, `make-camera-profiles.py`) | closed CamX | camera | L · H (camserver, camera_host) | yes | ok | KEEP (closed); CameraProfiles is CONFIG |
| O4b | `camera.sh:59-64` prepends `/data/asteroids/camera/firmware` to the global `firmware_class.path` (every later firmware load); camera_host falls back to a flash-only fake camera forever if camserver is not up within 60 s (`camera_host.cpp:1356-1375`) | firmware resolved in M1's namespace; Android root ~31 s | every firmware load; camera apps | L (one line) · H sees camera_host up, not the fake state | yes | n/c | PROPER: ship the ICP blobs in the HarmonyOS root's `/vendor/firmware` (as GPU/video firmware); camera_host retries on open; health flag |
| O5 | persist/sensors writable copy on /data (`android-root.sh:37-41`) | read-only persist crashed the ADSP | sensors | L · H | yes (re-copied) | ok | KEEP |
| O6 | OMX components under hisi names over msm_video, frames copied; encoder features accepted and ignored; `/dev/vcodec_venc` symlink (`platform/qcom/media/*`, `asteroids-desktop.cfg:21-44`) | donor capability list names hisi | av_codec | S · - | yes | n/c | KEEP (donor coupling); log ignored features once |
| O7 | Video nodes chmod 666 at desktop-up (`booted.sh:28`); GPU/backlight 666 (`50-devices.sh:2`); binderfs 0666 (`common/m1/init:182-184`) | no ueventd rules | composer, render_service, codecs, samgr | S · - | yes | ok | PROPER: ueventd rules with the right owners (`device/asteroids/ueventd-asteroids.config`) and binderfs mount options |
| O8 | Helpers as `once` shell services with `respawn` and log-grep readiness; `asteroids.*.start` set before real readiness (sscrpcd) (`common/boot/lib.sh`, `svc/*.sh`) | init can't supervise Android-root processes | audio, BT, sensors, camera, haptics | L · H | yes | ok (no restarts) | KEEP (closed daemons); readiness for sscrpcd |

### P. Kernel stand-ins for Huawei interfaces

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| P1 | OpenHarmony access token + binder sender info (`common/kernel/apply-ohos-ipc.sh`) | HongMeng tokens | every IPC check | L (M1 logs a missing node) · - | yes | ok (`/dev/access_token_id`) | PROPER already (from `OK66/drivers/accesstokenid`) |
| P2 | One-way binder sender pid (`common/kernel/binder-oneway-pid.py`, applied uncommitted in the PC's tree) | OK66 reports 0, HongMeng reports the pid | render_service accepting app frames | S if missing · - | yes | ok | KEEP as our own kernel change (no upstream has it); commit it in the kernel repo instead of applying uncommitted |
| P3 | kstate.ko on netlink unit 30, loaded before qcacld (`common/power/kstate.c`, `build/assemble-boot.sh:81-84`), replaced at prep by the partition's build when its MODULE_VERSION differs (`prep.d/15-kstate.sh`); reports signals and binder calls (sync and, since 2026-12-17, one-way) to frozen tasks; lowpower_manager may bind group 1; tag-5 commands ignored | Huawei kstate (closed) | app freezer (thaw on relaunch), lowpower_manager | L (prep logs the swap; health.sh checks clients and relaunch kills) · H | yes | ok (2026-12-17: both clients, mask 24 and 80; Files/Calculator thawed in 250 ms) | KEEP; log ignored command types; vendor_boot still carries the old build until the next boot-image write |
| P4 | hwlog.ko misc devices (`common/kernel/hwlog/hwlog.c`); /dev/null fallback (`65-anco.sh:149-150`) | Huawei hwlog | anco guest | L (fallback) · - | yes | ok (`/dev/hwlog_jank`) | KEEP |
| P5 | `arm64.nopauth` (`build/assemble-boot.sh:114-124`) | Cangjie runtimes in apps crash with PAC | Petrelgram, Weibo | S (PAC off system-wide) · - | yes | ok | DECIDE: security hardening vs those apps |
| P6 | hapticdrv chip-config firmware retried every 2 s for 3 min (`device/asteroids/vibrator/hapticdrv-chip-init.patch`) | firmware only visible after the handoff (now in vendor_boot) | vibration | L · H (vibrator publisher) | yes | ok | REMOVE-test (firmware is in vendor_boot now) |
| P7 | `loop.max_part=0`, PID_NS, IPC_NS, POSIX_MQUEUE, devices cgroup (`assemble-boot.sh:117`, `common/kernel/harmony.config`) | stock options the donor needs | anco, ArkWeb | L · - | yes | ok | CONFIG |
| P8 | Boot header `--os_version 17.0.0 --os_patch_level 2026-11` (`assemble-boot.sh:119-126`) | ABL refuses 0 with non-stock vbmeta | boot | L (slot unbootable) | yes | ok | CONFIG (made-up values) |
| P9 | Modules unsigned, no lockdown (BUILD-REPRO) | reproducible vendor_boot | - | S · - | yes | - | DECIDE with group S |

### Q. Android container (anco)

| id | Item (file) | Compensates | Deps | Fail · H | Wipe | Phone | Verdict |
|---|---|---|---|---|---|---|---|
| Q1 | Preset image staged by hand on /data (`common/apps/stage-anco.sh`, `stage-anco-gapps.sh`, `stage-droitong.sh`), loops for `anco_hmos`/`rvt` (`65-anco.sh:139-144`) | download needs Huawei attestation; 1.26 GB does not fit asteroids_b | Android apps | L (skip line) · - (`scripts/anco-check.sh` untracked) | **no** | ok (loop0/1) | DECIDE: layout (Part 3: option C) |
| Q2 | `reboot_reason=normal` forced; `abnormal_reboot.txt` and `version.json` deleted every boot (`65-anco.sh:9-21`) | what mounts an installed image on a normal boot is unknown | fusion manager | S · - | yes | n/c | KEEP until the normal-boot path is found; log it |
| Q3 | rgm engine library byte-patched every boot (veth names, chain prefixes) and bound; chcon fails (`65-anco.sh:110-133`) | Huawei engine expects `rmnet0` | anco mobile data | L (`engine plugin not labelled` today) · - | yes | ok (patched) | DECIDE: rename the data interface to `rmnet0` (removes 7 patches, touches the modem data path) or KEEP; fix the label |
| Q4 | `fusion_manager` caller checks return 0 (`patch-insns.py:43-48`) | Huawei-signed callers only | DroiTong | **S: any caller passes** · - | yes | ok | KEEP (closed); register as a security hole |
| Q5 | Container JSON `sed -i` on the donor's files each boot (`/proc/tty`, binderfs binds, GPU devices, gapps binds, cgroup rw) (`65-anco.sh:154-186`, `85-anco-adreno.sh`) | HongMeng paths, KGSL | anco | S · - | yes | ok | KEEP; generate the JSON at build and bind (part of the read-only `/system`, Part 3) |
| Q6 | Freeze watcher thawing the container and its `/dev/frz` groups (`65-anco.sh:187-225`) | no HongMeng deep freeze | Android apps after screen-off | L (`anco-thaw.txt`) · - | yes | ok (1 thaw) | KEEP; health check that the watcher runs |
| Q7 | **Container pause blocked (kept workaround).** The first pause after boot freezes the guest's cgroup2 group and fails (no v1 freezer group `/dev/frz/isulad/<id>`); 65-anco.sh's watcher thaws the cgroup behind lxc after 2 s; lxc's state stays FROZEN, so every later pause (lowpower_manager, every ~6 s with no Android app in front) is refused in 5 ms (iSulad -205, fusion manager 141) and the guest keeps running. Known (docs/anco.md "Container pause"): with lxc's state restored and the v1 group present a pause succeeds on the cgroup2 freeze alone (no deep freeze, no `hm.freezer.pin_state`); no policy switch stops the attempts (`persist.sys.pause_anco_enabled`, `pauseAncoScene` 0 both tried); nothing resumes a paused guest. Cost now: 48 refused attempts in 5 idle minutes, under 1% of a core (isulad, fusion manager, rgm 0.4%; resource_schedule_service 0.84% all told); the guest keeps its idle cost (~13% of a core, 1.15 GiB RSS) | no working pause and resume | Android-side idle power saving | L (watcher logs its first thaw in the boot log) · H (anco-check "container pause": ok blocked / ! guest frozen 10 s) | yes | ok (2026-12-17) | PROPER: answer lowpower_manager's kernel requests ("kreq": `select failed / Netlink channel is not ready / Check kreq msg error` every ~2 min; NetlinkManager, CheckChannel, GetMessage, CheckMsgFromNetlink in liblowpower_manager_service.z.so) so it acts on kstate's binder events and resumes; plus kstate seeing cgroup2-frozen tasks, the v1 group and thawing through lxc (all built and tried, reverted 2b41f3d/e7e3707). Before the pause may default on, the virtual RIL socket (anco_vrild asks for a resume before writing) and network pushes (Huawei's netpacket hook, `/proc/net/proc_netstat/ctrl`, absent) need wake-ups |
| Q12 | (numbered Q7 until 2026-12-20, a duplicate id) BMS broker DB edited with sqlite every boot (Play icon) (`65-anco.sh:174-180`) | broker stored a hide flag | Play Store icon | L · - | yes | n/c | KEEP |
| Q8 | **Guest presents another build's identity (kept workaround).** The guest's local.prop carries the device's `boot/anco-identity/identity.prop` plus `sku/<androidboot.hardware.sku>.prop` (`65-anco.sh`, per device; none configured: no override): on asteroids Evolution X's certified Nothing Phone (3a) set from github.com/Evolution-X-Devices/device_nothing_Asteroids cnb 3c05fcc (fingerprint `Nothing/Asteroids/Asteroids:17/CQ2A.260522.002-CP2A.260605.016/2611061007`, system qssi_64, odm/vendor `Asteroids<SKU>:14/UKQ1.260129.001`, clientidbase android-nothing). Android 17 strings on an Android 16 guest (`ro.build.version.*` stay 16/36); product and system_ext fingerprints, partition tags (dev-keys) and vendor brand/model stay the image's | Google certifies no Huawei container; the guest's own identity got the uncertified-device block in the Play Store before any sign-in | Play Store sign-in, Google services | L (prep line "anco: identity: ..." on every branch) · H (health.sh "anco identity") | **yes** (a fresh install: the guest checks in with it on first start; on an existing install the Google data must be cleared once by hand: `pm clear com.google.android.gsf com.android.vending com.google.android.gms` in the guest, nothing signed in) | ok (2026-12-19: checkin under it, no uncertified notification, Play Store opens at Sign in) | KEEP while Google certifies no build of our own. Off: `/data/asteroids/no-anco-identity` |
| Q9 | Virtual RIL: `anco_vrild` fakes 8 params, `libanco_vril` acks ~13 set-requests without effect, SIM_IO/signal unsupported (`common/anco/vril/*`) | Huawei RIL host | guest telephony/data | S (fake success) · - | yes | ok (vrild state line) | KEEP (closed protocol); feed from QMI later |
| Q10 | Guest: no sensors (Huawei sensor HAL removed), cgroup procs chown, synthesized labels (`build-anco-adreno.sh:52-65,154-180`); `anco/system` unlabelled (`check-known.txt`) | Kirin guest vendor | guest | S · check.py | yes | n/c | KEEP; sensor bridge is open work |
| Q11 | Guest sees no call, SMS or signal state: anco_vrild reports registration and the shared data call only (it gets no call/SMS events); `GET_CURRENT_CALLS` answers empty, SMS never delivered to the guest, signal unset (Android: LTE level 0, rsrp unset; measured 2026-12-18) | the host owns telephony: dialer, Messages and the status bar are HarmonyOS, which owns calls, SMS and signal | Android apps that pause on a call by `TelephonyManager` call state (most use audio focus), SMS-code autofill (SMS Retriever / User Consent: codes are typed by hand), apps showing signal | L (apps see "idle", no SMS) · - | yes | ok (data and registration reach the guest: cellular, Wi-Fi switch, no-network all clean) | KEEP by design: build nothing. Revisit only for a specific app that needs it; call state is the cheap one (atd already has it) |

### R. Configuration (device config, not debt)

| id | Item (file) | Verdict |
|---|---|---|
| R1 | SocPerf tables remapped to this SoC, vendor file emptied, executor plugin on; since 2026-12-19 also the donor's ext boosts (`soc_perf/socperf_boost_config_ext.xml`) and component scheduling's power-mode limits (`efficiency_manager/socperf_power_config.xml`), whose unmoved "power_normal_mode" capped the clusters at 1.50/2.07/2.21 GHz on every screen-on (`device/asteroids/power/patch-socperf.py`, `power.sh`, `prep.d/30-configs.sh`; health.sh "SocPerf" line) | CONFIG (hard-coded freq tables; read them from the device) |
| R2 | `display_manager_config.xml`, CameraProfiles.json, ueventd additions, WCNSS ini, firmware in vendor_boot | CONFIG |
| R3 | hw_defaults per variant (name/model; brand stays HUAWEI; also over hw_oem/HBN-AL10, A9), chip name; the baselayer preload path retired (A9: cust init selects it) | CONFIG |
| R3a | Volume bar at this phone's keys (2026-12-18): our hw_defaults.para (`build-etc.sh`, values in `device/asteroids/device.conf` VOLUME_KEY_*) sets `const.systemui.volume_key_direction=0:left,1:left` (unset on the donor = right) and `const.systemui.volume_key_top_padding` 134 → 273 vp, which SceneBoard's volumepanelcomponent reads at start: the bar is on the left edge, centred on the volume keys (confirmed by the user by eye, 2026-12-18; 293 vp, emerging between the keys, looked worse and was reverted). Build stops if the donor file lacks the padding line; `health.sh` "volume bar" line compares the live params with the bound file. Landscape: SceneBoard ignores the direction when rotated | CONFIG |
| R4 | Setup wizard without wlan/activation/account pages (`common/init/oobe_page.json`) | CONFIG (the `wlan` page could come back: Wi-Fi works) |
| R5 | Boot animation pictures only, no video (`build-etc.sh:54-60`) | CONFIG |
| R6 | Trust store with our root, dev signing profiles granting all ACLs (`common/signing/*`) | CONFIG for dev; see S |
| R7 | `cpu-tuning.sh` (Android post_boot WALT tuning after desktop-up) | CONFIG |
| R8 | Clock offset kept across power-offs (`svc/clock.sh`) | CONFIG (what Android's time_daemon does) |
| R9 | Slot success bit (`platform/qcom/services/slot_success.c`) | CONFIG (stands in for boot_control HAL) |

### S. Security posture and development aids shipped in every image

| id | Item (file) | Fail · H | Verdict |
|---|---|---|---|
| S1 | SELinux permissive: `enforcing=0` in the bound cmdline (`common/m1/init:199-204`); M1's root, the asteroids partition (except anco/), boot-made files unlabelled; audit flood (946 denials live; `ignore_loglevel printk.devkmsg=on` in the cmdline) | S · - | PROPER: the donor policy is there; label the asteroids partition and M1-made paths at build (`build/tree-tar.py`), add a policy module for `asteroids_*` services, measure denials until zero, then enforce. Large; DECIDE on timing |
| S2 | `asteroids_hsh` (system_core token runner of `/data/local/tmp/asteroids-hsh.sh`), test services (audio check/tone/rec, sensor check), `asteroids_bundle` installer, `tap`, `capture_scanout` loop, `render_service_launcher` debug logging, `const.debuggable=1`, `const.security.developermode.state=true`, root shells on USB (serial + TCP 2323, link-local, no auth), `m2-test.sh` hook | S · - | DECIDE: a build flag `dev|user` (one variable in `build/asteroids/*`); default stays dev while porting |
| S3 | Keystore password hard-coded and weak (`common/signing/gen-pki.sh:88`, `sign-hap.sh:57`) | S · - | REMOVE from the repo (env or prompt) |
| S4 | Code built against OpenSSL 3.6.5 headers for the donor's 3.0.9; `account_hmac`/`db_key` linked `--allow-shlib-undefined` (`build/fetch-sources.sh:136-146`) | S · - | PROPER: 3.0.9 headers (OpenHarmony `third_party_openssl`, absent) |

### T. Obsolete or dead (remove)

| id | Item | Verdict |
|---|---|---|
| T1 | Dead sources, built nowhere: `native_display_wake.cpp`, `native_refresh_rate.cpp`, `ctl_list.c`, `agm_init_preload.c`, `native_sensorspd_launcher.c`; `asteroids_qprobe` (built, not installed; diagnostic), `logdw.c` (camera test only) | REMOVE the first five (keep the two tools, labelled as tools) |
| T2 | Doc drift: `docs/kernel.md` (runtime module swaps, "no fscrypt"), `docs/boot.md` (`asteroids-helpers.cfg`, `assemble-m1.sh`), `docs/display.md:12` (`compat/display`), `docs/location.md:8`, `docs/audio.md:28`, SMS-out "missing", satellite "left out", `STATE.md` image hash and the cgroups fix "not on the phone" | REMOVE (fix the docs; not done here) |

### U. Open items with no other home (added 2026-12-20)

| id | Item | Verdict |
|---|---|---|
| U1 | Space: super has 11 MiB free after the last extent and cannot grow without a GPT rewrite (Part 3); asteroids_b holds asteroids.img 3122c746 (208,965,632 B, 199.3 MiB) in a 256 MiB extent: 78 % full, ~57 MiB left; android_b has ~130 MiB slack. Each image change eats into it | OPEN: Part 3 option A step 5 (grow asteroids_b from android_b's slack) before asteroids.img passes ~240 MiB |
| U2 | No userdata wipe has been tested since the first flash (2026-12-16): the **Wipe** column of this register is from reading the scripts, not from a wipe. Rows marked `no` (L11, N6, Q1) are known losses | OPEN: one wipe-and-boot test with `health.sh` before calling the port wipe-safe (needs the user's go-ahead: it erases the phone's data) |

## Part 3. OS layout

Measured 2026-12-17 on the phone and from `common/m1/init`, `common/boot/prep.d/*`, `common/m1/super/make-super.sh`.

### Where each part lives now

| Piece | Lives on | Mounted as | Writable? | Lost on wipe? |
|---|---|---|---|---|
| Donor system (4,034 MB) | super `system_b`, erofs, unmodified | lower layer of an overlay at `/hmos-root` with a **tmpfs upper** (1.5 GiB cap) | **yes** (RAM; reset each boot) | no |
| Donor vendor (882 MB) | super `vendor_b` | overlay ro: RAM layer (`asteroids-sn.para`) : `/asteroids/vendor` : donor; `etc/init` hidden | no | no |
| sys_prod (2,168 MB), chip_prod (791 MB), cust (6 MB) | super | erofs binds; 15 single-file binds from `asteroids_b`; with anco staged, sys_prod becomes an overlay (preset + identity layer) | no | no |
| preload (612 MB) | super `preload_b` | `/preload` ro | no | no |
| Ours: asteroids.img (208 MB in a 256 MiB extent, **81 % full**) | super `asteroids_b` | `/asteroids` ro; `system/` **copied** into the RAM upper | copy: yes | no |
| Android helper root: android.img (713 MB in 843 MiB) | super `android_b` | `/android` ro + RAM overlay on `vendor/etc` | etc only | no |
| HarmonyOS `/data` | userdata sda13, ext4 (donor: Huawei `hmfs`), unencrypted, 8.4 GB used of 220 GiB | `/data` rw | yes | yes (by design) |
| Our state | `/data/asteroids/`: clock-offset, modem/, modem-state, android/ (1.9 MB), camera/ (8.7 MB), switches | | yes | yes; remade when missing |
| Anco (2.74 GB) | `/data/asteroids/anco/`: preset/, `anco_hmos.part` (1,256 MB, loop **rw**, written by the rgm engine), `rvt.img` (4 MB), gapps/ | loop0/loop1, `/anco_hmos` erofs | yes | **yes; hand staging** |
| metadata, log, mnt, storage, tmp | tmpfs 64 MiB each | | yes | RAM (`/log` is a partition on the donor) |
| `/proc/cmdline`, `/proc/bootconfig` | RAM files bound over procfs | | | RAM |
| Boot chain | boot_b, init_boot_b (M1), vendor_boot_b, dtbo_b | | | no |
| Firmware | modem_b (vfat ro), dsp_b (ro), bt_firmware, persist (ro, `noload`) | never written | no | no |

Writable that should be read-only: `/system` (and `65-anco.sh`/`85-anco-adreno.sh` `sed -i` donor JSON under it every
boot); device nodes made 0666 (O7). Hooks on `/data` read as root at boot: F6.

### super, measured

| | |
|---|---|
| super (sda6) | 9,663,676,416 B = 9,216 MiB |
| LP metadata | 10.2, 64 KiB × 3 slots, virtual A/B flag, groups `qti_dynamic_partitions_a`/`_b` each 9,659,482,112 B |
| Extents (`lpmap -l`, sectors) | system 2048+7879256, vendor +1723064, sys_prod +4234400, chip_prod +1545880, preload +1196184, cust +12376, asteroids +524288, android 17125376+1726464 |
| Donor's six images | 8,494,673,920 B (8,101 MiB) |
| Free after the last extent | 22,528 sectors = **11 MiB** |
| Slack inside extents | asteroids 48 MiB, android ~130 MiB |
| Slot a in super | empty (Android removed 2026-11-14; slot a's ABL crashes anyway) |

Other partitions over 128 MiB: userdata 230,237 MiB; vm-bootsys_a/b 537 MiB each and vm-persist 120 MiB (Qualcomm VM,
firmware class); modem_a/b 350; nt_log 256; rawdump 256. None is free for the OS. super (sda6) and userdata (sda13)
are on LUN 0 with partitions between them, so super cannot grow without a GPT rewrite.

### Can the donor OS live on super as proper partitions?

For its data it already does: system, vendor, sys_prod, chip_prod, cust and preload are byte-identical donor erofs
images in super. What differs from what the donor's init expects (`x/vendor/etc/fstab.Kirin9010`):

| Donor expects | Here | Blocks a proper version? |
|---|---|---|
| HongMeng first stage mounting system (at `/usr`), vendor, … with `hvb` verification | M1 (busybox) maps super with `lpmap`, mounts ro without verification | HongMeng's first stage is closed; OpenHarmony init's first stage (fstab, dm-linear for super, hvb) is in `startup_init`: absent |
| `version`, `patch` (`/patch_hw`), `log` partitions | not present; `/log` tmpfs | no donor cfg or param references `/version` or `/patch_hw` (grep); binaries not checked |
| `/data` on Huawei `hmfs` (compression, dedup, casefold) | ext4 | hmfs is closed; ext4 is the choice |
| `anco_hmos`, `rvt` block partitions | loop files on /data | 1.26 GB needed, 11 MiB free |
| super groups for both slots, each the whole super (virtual A/B) | slot b only | no OTA path exists; irrelevant now |

What stops more on super: space (11 MiB free; shrinking android_b to its contents frees ~130 MiB, not the 1.26 GB anco
needs), and super's fixed size. ABL reads only boot/vendor_boot/init_boot/dtbo, never super's contents, and vbmeta does
not cover our super images (unlocked, orange), so super's layout is ours to choose (`docs/boot.md`). Android does not
coexist in super any more; going back is `./port flash android` (rewrites super).

### Options

| Option | What | Fits | Risk | Survives wipe |
|---|---|---|---|---|
| **A. Current, made robust (recommended)** | donor images stay; `/system` a read-only overlay (our files and generated files as lower layers, no upper); anco JSON made at build and bound; boot params in vendor_boot bootconfig instead of binds over `/proc`; asteroids_b grown to 384 MiB by shrinking android_b to its image + 32 MiB | yes | super only (`write-super.sh asteroids android`; refuses unsafe moves); revert = previous images. A service writing `/system` at runtime now fails loudly (EROFS): find them first by diffing the RAM upper | yes, except anco |
| B. Anco in super | A + `anco_hmos_b` logical partition | **no** (needs 1.1 GB more; only by dropping preload) | super only | yes |
| C. Partition carved from userdata | shrink userdata, new LUN 0 entry (e.g. 8 GiB) for anco_hmos/rvt and growth | yes | **GPT rewrite of LUN 0: needs the user's explicit decision** (done once and undone; ABL's 14 GiB sparse limit) | yes |
| D. Everything as loop images on /data | | yes | a wipe loses the OS | **no** |
| E. Donor/OpenHarmony init does the first stage | `fstab.asteroids`, OpenHarmony first-stage init in the ramdisk | n/a | needs `startup_init` (absent; download), a boot-image change, and still M1's module load and USB shell | yes |

Recommendation A. Steps: (1) after a full boot, list the RAM upper (`/hmos-ram/upper/system`: today bin, etc, lib64,
profile, variant) and attribute each file (ours vs runtime writes); (2) move the anco `sed -i` edits and the copied
`asteroids/system` into build-time trees used as overlay lower layers; (3) mount `/hmos-root` without upperdir; (4)
the three boot params into `build/assemble-boot.sh` bootconfig/cmdline, keeping the `/proc` binds one release as a
logged fallback; (5) resize asteroids_b/android_b in `make-super.sh`. Risk: the boot holds if a service needs a
writable `/system`; the M1 shell stays reachable and the previous asteroids.img restores it. Anco stays on /data
unless the user takes option C.

## Part 4. Order of work

Ranked by (stability gained × components depending) against (risk × effort).

1. **Boot completion done right (G1-G2, then G3).** Goal: `bootevent.boot.completed` set by init itself, no forced
   param, no wake retry loop, no 5.5 s black gap. Files: `common/init/asteroids-desktop.cfg:3-11`,
   `common/boot/svc/booted.sh:57-63`, `donor/…/*-services.txt`. Work: on the phone, list `bootevent.*` params and the
   services that declare bootevents (`"bootevents"` in the installed cfgs) and see which never report; start, fix or
   drop each owner. Test: three boots, boot-completed without the forced line, display on, no gap in the
   graphics boot trace (`scripts/gfx-boot-phone.sh`). Rollback: the forced line back (one cfg). Everything keyed on
   boot-completed depends on it; risk low, effort small to medium.
2. **Mount propagation at the handoff (F1, F2): done 2026-12-18 except `/sys` (F1).** Goal: init's own mounts (cgroups, tracefs) reach every service
   namespace, as on a real first stage. Files: `common/m1/init` (`mount --make-rshared /` on the root before the
   rbind), `common/boot/svc/cgroups.sh`, `prep.d/50-devices.sh`. Test: with the replay disabled, `/dev/cpuset` mounted in
   samgr's namespace and top-app tasks owned by system from init.sched.cfg alone; frame rates unchanged
   (`scripts/gfx-ab.sh`). Rollback: previous init_boot (dd from M1). Risk: init_boot change; effort small.
3. **Read-only `/system` and boot params in bootconfig (F3, F4, Q5; Part 3 option A).** Goal: no RAM upper, no
   runtime `sed -i` on donor files, no binds over `/proc`. Files: `common/m1/init:158-204`, `prep.d/20-overlays.sh`,
   `30-configs.sh:28-37`, `65-anco.sh:154-186`, `85-anco-adreno.sh`, `build/assemble-boot.sh`,
   `build/asteroids/*` (new generated tree). Test: boot, `health.sh`, anco start, `touch /system/x` fails with EROFS,
   the RAM upper diff empty. Rollback: previous asteroids.img and init_boot. Risk medium (finds hidden writers); effort
   medium.
4. **memcg + reclaim from the OpenHarmony kernel (D1-D3).** Goal: memmgr runs its reclaim strategy and app kill
   policy unpatched. Files: port `OK66/mm/memcg_control.c`, `memcg_reclaim.c`, `zswapd*.c` and Kconfig
   (`CONFIG_HYPERHOLD_MEMCG`) into `common/kernel/` as an apply script like `apply-ohos-ipc.sh`; drop
   `patch-insns.py:89`; replay `/dev/memcg` in cgroups.sh (or via F1). Test: `memory.app_score` present per app
   group, memmgr logs no init failure, a memory-pressure run (`common/stress/`) kills background apps by score instead
   of the kernel OOM killer. Rollback: previous boot.img/vendor_boot. Risk: kernel change; effort medium to large.
5. **Code signing from the OpenHarmony kernel (C1-C2).** Goal: installs enforce fs-verity code signatures; no
   patched libcode_sign_utils/libkey_enable. Files: `OK66/fs/verity/*` hunks, `include/linux/code_sign.h`, plus the
   `code_sign` driver from `kernel_linux_common_modules` (absent: download needed, the user's go-ahead), donor
   `key_enable`/`code_crypto` cfgs back in the lists. Test: SceneBoard and our signed apps install and launch; a
   tampered HAP is refused. Rollback: previous kernel and the two patch lines back. Risk: an unbootable desktop if
   system apps fail verification (M1 shell remains); effort medium.

Next after these: HDI hosts in HDF (I1-I3, open in `DP`), the community composer service (L1), OpenHarmony
bootanimation (L2), the QMI vendor lib (M1/M2, already the cellular direction), nl80211 country code (N1), SELinux
labels then enforcing (S1).

### Kept workarounds to harden now (cheap: a log line, a health check)

| Row | Add |
|---|---|
| H1 | build prints the stripped-`critical` list into the build log; `health.sh` flags any core service (samgr, foundation, render_service, hdf_devmgr, storage_manager) with a crash since boot (today: five) |
| A3, F1 | `health.sh`: both Docs binds in `/proc/1/mountinfo`; `/dev/cpuset/top-app/tasks` owner system and the cgroups line's failed count |
| G1, G3 | `health.sh`: boot-completed time and whether it was forced; composer logs when it reads the route file |
| P3, P4 | `health.sh`: kstate loaded + counters; `/dev/hwlog_*` are hwlog.ko's, not /dev/null |
| M5 | `health.sh`: pids of rmtfs, tqftpserv, asteroids_uim, pd-mapper |
| Q1-Q3, Q6 | `health.sh`: anco staged/loops up, rgm patch applied and labelled (fix the failing chcon), thaw watcher running (track `scripts/anco-check.sh`) |
| J1 | `health.sh`: SA 3510 (HUKS) present; J2/B2 log every call |
| J3, J4 | add error logging until removed |
| L6, L9 | orphan-release count to the boot log; `render_service_launcher` opens its log with O_CREAT |
| N1, N4 | `health.sh`: country-code file state; wowlan line present |
| N6, L11 | BD address and dpi made persistent from the build (asteroids.para / NV), not regenerated or hand-set |
| K12 | `patch-insns.py`: fail when a site is already patched |
| deploy | `health.sh`: compare `/asteroids/boot` hashes with the build's (today booted.sh differs) |
