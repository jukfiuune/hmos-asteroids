# Kernel and modules

## Sources (build PC, `~/harmony-build/src`)

NullDebris LineageOS for this phone, built from source with every Qualcomm module, so the stock KMI doesn't matter:

- Kernel `android_kernel_nothing_sm7635`, branch `6.6/lineage-24.0` (release `6.6.142-android15-8-4k`).
- Modules `-modules` `6.6/lineage-24.0`; device trees `-devicetrees` `6.6/lineage-23.2`; device config
  `android_device_nothing_asteroids` `6.6/lineage-24.0` (module load order, fstab, init rc, firmware paths, cmdline).
- Blobs: gitlab `nulldebris/proprietary_vendor_nothing_asteroids`, branch `lineage-24.0` (GPU firmware gen80300
  SQE/GMU/zap, Wi-Fi and ADSP firmware). The LFS radio images are never flashed.
- Laptop copies: `~/Documents/iosasteroids/refs/nulldebris-*`. Build scripts: `build/build-kernel.sh`,
  `build/build-ext-modules.sh`.

## Our changes

**Before the next boot.img build** (2026-12-22): the shared kernel tree (`~/harmony-build/src/kernel`) and its Image.gz don't
have `freezer-killed-tasks.patch` (gaps.md Q16) yet, the phone does. `./port build boot` only packs the Image.gz that is
there, so it would drop the fix without a word. First `build/fetch-sources.sh` (applies the patch), then
`build/build-kernel.sh`, then `./port build boot`; check: `grep wake_frozen_dying ~/harmony-build/src/out/kernel/System.map`,
and on the phone anco-check's "dead guest's frozen apps" line. Delete this note once that is done.

| Change | Where | Why |
|---|---|---|
| OHOS IPC (access token, binder changes) | `common/kernel/apply-ohos-ipc.sh` | samgr and every service check callers' tokens |
| `CONFIG_PID_NS=y` | `common/kernel/harmony.config` (PC: `arch/arm64/configs/vendor/harmony.config`) | ArkWeb's renderer spawns with CLONE_NEWPID |
| One-way binder sender pid | `common/kernel/binder-oneway-pid.py` (applied uncommitted in the PC's tree, so the release string and vermagic stay) | render_service drops non-system apps' one-way commits from pid 0 ([apps.md](apps.md)) |
| `CONFIG_ARM64_VA_BITS_48` (was GKI's 39; replaced `arm64.nopauth` on 2026-12-20) | `common/kernel/harmony.config` | the Cangjie runtimes in apps strip pointer-authentication codes with a fixed 48-bit mask; with a 39-bit user address space bits 47..39 of a signed return address survived it and their stack walk crashed (Petrelgram, SIGSEGV in `StackInfo::AnalyseAndSetFrameType`, gaps.md P5). PAC is on now. 4-level page tables; every module rebuilt with it (PAGE_OFFSET and the vmemmap move) |
| icnss2 without the modem's MAC wait | `platform/qcom/wifi/icnss2-no-dms-mac.patch` | Wi-Fi came up too late for wifi_manager ([wifi.md](wifi.md)) |
| RT6010 haptic chip init | `device/asteroids/vibrator/hapticdrv-chip-init.patch` | [vibration.md](vibration.md) |
| Killed tasks leave a frozen v1 freezer group (on the phone since 2026-12-22) | `common/kernel/freezer-killed-tasks.patch` (fetch-sources.sh); test: `scripts/kernel-frzkill-test.sh` (QEMU, 30 s) | an Android container that died with a frozen app never ended ([gaps.md](gaps.md) Q16). Only `kernel/freezer.c`, `signal.c` and a declaration: no exported symbol's CRC moves, so boot.img alone changes |
| kstate (netlink unit 30) | `common/power/kstate.c` (module) | the background-app freezer ([power.md](power.md)) |
| `CONFIG_FANOTIFY=y`, `CONFIG_FHANDLE=y` | `common/kernel/harmony.config` | the donor's file indexer (file_monitor_service) follows the user's files with it: Files' category views ([gaps.md](gaps.md) A10). It moves 7041 of 18916 exported symbol CRCs (struct user_namespace, fsnotify_group), so boot.img, vendor_boot.img (all modules) and asteroids.img (hmdfs, sharefs, dec, kstate) change together. It resolves each event with open_by_handle_at(2), which GKI's defconfig leaves out (`# CONFIG_FHANDLE is not set`: ENOSYS); FHANDLE adds fs/fhandle.c only (no CRC moves, boot.img alone) |
| `CONFIG_CGROUP_PIDS=y` (2026-12-21) | `common/kernel/harmony.config` | the donor's appspawn mounts the pids cgroup on /dev/pids for init's per-service and its per-app groups ([gaps.md](gaps.md) P10) |
| `CONFIG_BINDER_TRANSACTION_PROC_BRIEF=y` (2026-12-21) | `common/kernel/harmony.config` | /proc/transaction_proc for samgr, suspend_manager, hicollie and others; struct binder_transaction gains a field, so kstate is rebuilt with it (P11) |
| access_token_id: foreign ioctls get -ENOTTY, no log line (2026-12-21) | `common/kernel/accesstokenid-quiet-foreign-ioctl.patch` (fetch-sources.sh) | a tty ioctl on the token fd logged `magic fail` thousands of times per boot (P12) |
| hwlog_exception, hwlog_jank, hwlog_dubai (misc devices) | `common/kernel/hwlog/hwlog.c` (module, after kstate in vendor_dlkm's list) | the anco container requires them; writes dropped, reads block (as /dev/null, hiview_anco spun on hwlog_jank) |
| OpenHarmony memory management: memcg extensions (`memory.app_score`, `memory.name`, `zswapd_*`, `avail_buffers`, `force_shrink_anon`, ...), zswapd, `/proc/kswapd_monitor`, the hyperhold driver (no device: eswap off), zram groups (`CONFIG_HYPERHOLD`, `HYPERHOLD_MEMCG`, `HYPERHOLD_ZSWAPD`, `MEMORY_MONITOR`, `ZRAM_GROUP`) | `common/kernel/hyperhold/0001-0004` (applied by fetch-sources.sh, README there) + `harmony.config` | the donor's memory manager (SA 1909) runs its reclaim strategy unpatched (gaps.md D1-D7). OpenHarmony's 6.6 tree lacks the headers this code needs and never built it: headers from kernel_linux_5.10, GKI API fixes, three OpenHarmony bugs fixed. Our own on top: anon reclaim that works under MGLRU (0002, D4) the donor's misspelt `zswapd_presure_show` (0003, D6) and its "key value" format, which memmgr's low-memory killer parses (0004, D7). `struct mem_cgroup` +128 bytes, `pglist_data` +64, 14 vm events appended, 1269 of 18916 export CRCs move: boot, vendor_boot and asteroids.img change together. Smoke test before flashing any kernel: `scripts/kernel-qemu-smoke.sh` (QEMU `-M virt`, busybox initramfs, memmgr's writes, zram, a pressure run) |

Previous boot.img: `images/boot-pre-oneway.img`, `boot-pre-nopauth.img`; `images/prev-nopidns/` keeps only
boot.img from before PID_NS.

The kernel has no fscrypt, `/dev/code_sign`, qos_ctrl/RTG or Huawei's own memcg interfaces (OpenHarmony's are in since
2026-12-21; hmdfs and sharefs are modules); each is worked around where it mattered ([storage.md](storage.md), [apps.md](apps.md), [performance.md](performance.md)).

## Modules

M1 loads 341 modules (vendor_boot + recovery + vendor_dlkm lists and dependencies). zram.ko and zsmalloc.ko (GKI builds them as modules)
are in no list: asteroids.img carries them and prep.d/44-zram.sh loads them for the swap (gaps.md D2). prep.sh replaces three at runtime:
icnss2 (patched; only while WPSS is off), hapticdrv (patched; after M1's module made its one firmware attempt) and
loads kstate while the WLAN driver is out, so kstate gets netlink unit 30 first. (M1 loads vendor_boot's kstate before the WLAN driver; prep.d/15-kstate.sh then swaps
in `/asteroids/modules/kstate.ko` from the partition when its MODULE_VERSION differs, so kstate changes ship with asteroids.img.)

## Facts (carried over from the iOS port, `~/Documents/iosasteroids`)

- ramoops: a fixed 4 MiB carve-out at 0x81f20000 (console and pmsg), survives a warm reset; the ABL/UEFI log is at
  0x81ce4000.
- Watchdog: Gunyah's virtual watchdog (`gh_virt_wdt`, first stage), 11 s bark, bite 3 s later. Never unload it.
- The kernel's firmware lookups follow init's root, so after the handoff firmware comes from HarmonyOS's `/vendor`
  (our overlay); `firmware_class.path` lists `/vendor/firmware` and `/vendor/firmware_mnt/image`.
