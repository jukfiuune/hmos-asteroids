# Storage and partitions

## Layout (UFS, LUNs sda-sdf)

| Partition | Use |
|---|---|
| super (sda6, 9.66 GB) | everything that boots: the donor's images, asteroids, android (below) |
| userdata (sda13, 225 GB) | HarmonyOS's `/data` and nothing else; a blank one is formatted at boot |
| boot_b, init_boot_b, vendor_boot_b, dtbo_b | our boot chain ([boot.md](boot.md)) |
| modem_b (vfat) | modem, WPSS, ADSP firmware; mounted read-only by M1 |
| dsp_b | the DSP's dynamic modules, for audioadsprpcd ([audio.md](audio.md)) |
| modemst1, modemst2, fsg, fsc | the modem's EFS, served by rmtfs ([modem.md](modem.md)) |
| persist | read-only; the sensors' registry gets a writable copy ([sensors.md](sensors.md)) |

Never written: xbl, abl, tz, modem. The partition table is stock: the 64 GiB userdata split was undone (original GPT
in `device/asteroids/gpt/`). LUN 0's GPT has 32 entries but Qualcomm reserves 16 KiB, so the backup entries start at N-5. LUN 4's
GPT attribute bytes are written for the slot-success bit ([boot.md](boot.md)).

## super

Logical partitions on slot b, group qti_dynamic_partitions_b, LP metadata 10.2 as stock (64 KiB, 3 slots, virtual
A/B flag, groups qti_dynamic_partitions_a/_b of 9,659,482,112 bytes, 1 MiB-aligned extents). All read-only EROFS:

| Partition | Size | Contents, built by |
|---|---|---|
| system_b, vendor_b, sys_prod_b, chip_prod_b, preload_b, cust_b | 8.5 GB | the donor's images, unmodified (PC `~/harmony-build/donor/pura70proplus-7.0.0.107/images`, `preload-pkg/x/preload.img`) |
| asteroids_b | 256 MiB (53 MB used) | ours: the M2 bundle, the service set, M1's busybox for scripts that outlive the ramdisk, the USB DHCP server; `build/build-asteroids.sh` |
| android_b | the rest | the Android files the audio, sensor, Bluetooth and vibration helpers use, cut down from Android's slot b system, system_ext, vendor and odm; `platform/qcom/android/build-android-helpers.sh` |

`common/m1/super/make-super.sh` (laptop) makes the metadata from the image sizes on the build PC; `common/m1/super/write-super.sh`
(phone, M1's shell) writes the images it is given and the metadata, refuses if a partition it doesn't write would
move, and checks the metadata and every written image afterwards. Partitions are laid out in that order, so updating
asteroids (the one that changes) rewrites only its extent. M1 maps them with `lpmap` (common/m1/lpmap.c, device-mapper,
read-only) and mounts `/dev/mapper/<name>_b`: the donor's under `/hmos`, asteroids at `/asteroids`; prep.sh mounts
preload, the asteroids_android service android at `/android`.

Android's own partitions are gone from super (since 2026-11-14). Their slot b images (system_b, system_ext_b,
vendor_b, odm_b, as they were in super) are kept on the build PC in `~/harmony-build/android-b/` (SHA256SUMS there),
the input of build-android-helpers.sh. The whole of Android's super is not kept.

## userdata

HarmonyOS's `/data`, nothing else: M1 mounts it at `/data` and binds it into the root. Our own state lives in
`/data/asteroids/`: `android/` (the Android helpers' `/data`: the Bluetooth address, the sensor registry copy, audio),
`modem/` (the modem's read-write files, tqftpserv), `clock-offset`, and the switches `hold` (M1 waits for
`/tmp/m1-go` before the handoff), `blackbox` (start common/boot/blackbox.sh, logs in `blackbox/`), `no-capture` (no panel
captures), `no-sharefs` (don't load sharefs.ko, [hmdfs-plan.md](hmdfs-plan.md) stage 1) and
`m2-test.sh` (sourced by prep.sh). All of it is made again when missing.

A blank userdata (its first 8 KiB zeros and no filesystem found, as after `fastboot erase userdata`) is formatted
ext4 by M1 with the donor's `mke2fs`; an f2fs one (`fastboot -w` may make one) is mounted as it is. HarmonyOS then
starts as on a first boot: setup wizard, preload apps. Anything else that doesn't mount holds the boot rather than
being formatted.

Before 2026-11-15 userdata was "hmosdata": HarmonyOS's data in `data/`, beside the donor's image files, copies of
Android's images, the bundle (unpacked on every boot) and backups. `common/m1/migrate-userdata.sh` (run by M1 when it finds
that layout) moved HarmonyOS's data to the top and our state into `/data/asteroids`, and the rest into
`/data/asteroids/old-hmosdata`.

## Encryption and user storage

- `/data` is unencrypted. The kernel has fscrypt (`CONFIG_FS_ENCRYPTION=y`), but our fstab sets no `fscrypt=`
  policy, and the donor's keys come from Huawei's FBEX devices and TEE ([hmdfs-plan.md](hmdfs-plan.md) section 5).
  init.cfg's synchronous `sdc filecrypt init_main_user` used to hold init 20 s and fail. samgr had aborted on
  `/dev/urandom` (M1's mdev made it 0660), and sdc waited for it. Since 2026-12-17, prep.d/50-devices.sh sets the
  memory and tty nodes to 0666 before the handoff, and it passes. Services start about 20 s earlier.
- User 100's storage needs hmdfs, which the kernel image lacks (ENODEV). Until 2026-12-18, as sheng
  (apply-storage-local-v1.sh): `const.distributed_file_property.enabled=false` (a bound copy of
  distributed_file.para), so storage_daemon mounted user storage locally; the account was then verified and appspawn
  stopped building `*_preunlock` sandboxes ("App data is being decrypted"). Since then hmdfs.ko (OpenHarmony's, H1-H7)
  is loaded in prep.d/42-hmdfs.sh, the donor's `true` stands and storage_daemon mounts hmdfs as on the donor (below,
  "hmdfs local mode"). The `false` copy is the fallback when hmdfs.ko is off or fails to load.
- Files showed only the gallery folder. Apps' `/storage/Users` is a sandbox bind of one of two storage_daemon paths
  (`/system/etc/sandbox/appdata-sandbox.json`): `/mnt/user/<id>/sharefs/docs` for ordinary apps (flag
  FILE_ACCESS_COMMON_DIR), `/mnt/user/<id>/nosharefs/docs` for apps with ohos.permission.FILE_ACCESS_MANAGER (gids
  file_manager and 1008, plus a bind of `.Recent`) or the FILE_CROSS_APP flag. The kernel has no sharefs. The Files app
  com.huawei.hmos.files lists nothing itself: its home page is a UIExtension served by
  `com.huawei.hmos.filemanager:sys/commonUI`, which holds FILE_ACCESS_MANAGER and reads the nosharefs path. Its own
  code has no `/storage` paths. Docs is 20001006:file_manager drwxrws--x, so commonUI's gid file_manager is what lets
  it list. svc/booted.sh binds the real Docs (`/data/service/el2/100/hmdfs/account/files/Docs`) at both
  `.../sharefs/docs/currentUser` and `.../nosharefs/docs/currentUser` in init's namespace, over storage_daemon's (empty)
  mount when it makes one. After the setup wizard, storage_daemon made nothing under `/mnt/user`. The per-boot
  maker of those paths, `PrepareAppdataDir`, runs from `init_main_user` (which failed, above) and stopped at the
  missing `/mnt/data/100` (init's `/mnt` is M1's tmpfs). Both were fixed on 2026-12-17 (prep.d/40-data.sh makes
  `/mnt/data`; hmdfs-plan.md stage 0). Now storage_daemon makes every `/mnt/user/100/...` path and binds Docs at
  nosharefs itself (booted.sh: "already mounted by storage_daemon"). At sharefs it binds `currentUser/other`, which
  without sharefs is empty, and booted.sh binds Docs over it. If storage_daemon makes nothing, booted.sh still waits
  2 minutes, then makes the paths (0711 root, as the donor's `storage_user_path.json`) and binds both.
  `scripts/storage-check.sh` (in health.sh) checks this. Each path gets one `after-boot: user docs ...` line in the boot
  log. Sandboxes are built at app start: an app already running when the bind is made doesn't see it until it is
  restarted. An app that gets the sharefs path without gid file_manager sees `currentUser` but can't list it (others
  have x only). sharefs would have presented Docs to it per app. Apps that need the files go through the
  filemanager extension or the picker. These mounts live in init's namespace: look through `/proc/1/root` or
  `/proc/1/mountinfo`, not M1's `/hmos-root/mnt`.
- Known gaps, `/mnt/user/<id>/...` paths that storage_daemon would make and nothing makes now. No app sandbox binds
  them: appdata-sandbox.json references only the two docs paths, and the donor's other configs only these. They are
  storage_daemon's own sharefs views (`storage_daemon/storage_mount_info.json`): `nosharefs/appdata/el1|el2|el5/base`,
  `el2/cloud` and `el2/distributedfiles` (binds of `/data/app/elN/<id>/base` and hmdfs), and `currentUser/other`,
  `currentUser/filemgr` and their `appdata` (sharefs mounts of Docs and appdata). Without sharefs they can't be what
  they were meant to be, and nothing on this port is seen to miss them. `.Recent` is bound by appspawn straight from
  `/storage/media/<id>/local/files/.Recent`, which exists. No `.Trash` path is referenced in the sandbox config.

## Sharing between apps (traced 2026-12-18, sharefs on, image 68ae1215)

The user shared by hand while hilog ran. The capture script is in the session notes: `share-trace.sh`, plus a
snapshot of `/mnt/share/100/<bundle>`.

| Case | Grant (UriPermMgr) | Target reads | Result |
|---|---|---|---|
| Photo from Camera's viewer → share panel → Notepad | media URI, via MediaLibrary's grant table: `GrantPhotoUriPermissionInner ret:0` | yes (fd opened, thumbnail shown) | **fails at save**: Notepad copies attachments into `/data/storage/el2/distributedfiles/...`; `mkdir` → 13900012 (EACCES), "copy file failed", no note |
| `share-test.txt` (0660 20001006:file_manager) from Files → Notepad | docs URI → sandbox_manager `SetPolicy`: "Mac not enable, default success" (no `/dev/dec`) | **no**: "Permission denied. Open failed" | fails at read and save; the user saw the share-in preview only |
| `F-Droid-660.apk` from Files → DroiTong | docs URI, flag 67 → SetPolicy as above; AMS starts DroiTong (no AMS stall this time) | **no**: `fileUri catch failed! {"code":13900012}` | DroiTong's error page (the known 660 failure) |

What is behind each failure:
- **distributedfiles**: appspawn binds `/mnt/hmdfs/100/account/merge_view/data/<bundle>` there, and the bind fails
  with errno 2: there is no hmdfs, and nothing makes `merge_view`. The sandbox keeps an empty root 0711 tmpfs dir.
  The backing dirs exist: `/data/service/el2/100/hmdfs/account/data/<bundle>`, one per app (189), owned by each
  app, gid 1009. Any app that keeps files there can't write. Notepad's share-in is the one seen. gaps.md A6.
  This is hmdfs territory (stage 3), but a local stand-in bind of that backing tree at `merge_view` would serve
  single-device use.
- **Docs files by grant**: ordinary apps (Notepad, DroiTong: groups 1097 3099, no file_manager) see Docs through
  `/mnt/user/100/sharefs/docs`. That is a plain bind here, so a granted file is readable only if its mode lets
  "others" read it. On the donor that path is sharefs with `override` over hmdfs, and the grant is enforced by DEC.
  Here sandbox_manager has no `/dev/dec`, so the grant changes nothing. 0644 files work; 0660 files fail.
  gaps.md A7, [hmdfs-plan.md](hmdfs-plan.md) stage 2 (S3 override, DEC stand-in).
- Since sharefs loads, storage_daemon mounts a sharefs over the real Docs at `sharefs/docs/currentUser` and
  `currentUser/other` (source `/storage/media/100/local/files/Docs`). booted.sh's ext4 bind still lands on top at
  `sharefs/docs/currentUser`. It changes nothing for apps: the open sharefs has no `override`, so it shows Docs
  files with their own owner and mode (0660 stays 0660), as the bind does.
- **sharefs** (`/mnt/share/100`, each app's `el2/share`) was not used by any of the three. Media and Docs URIs
  have their own paths. Its per-app directories stayed empty before and after. It serves app-sandbox URIs
  (`file://<bundle>/data/storage/...`), which none of these flows produced.
- Files' "Downloads" category shows nothing, while My phone → Download lists the files (the user's report).
  Fixed 2026-12-20: the categories come from the donor's file indexer (file_monitor_service, SA 66070, with
  index_insert_service, SA 66074), which the port never started; it also needs CONFIG_FANOTIFY and CONFIG_FHANDLE.
  It reads the raw lower folder `/data/service/el2/<user>/hmdfs/account/files/Docs` (gaps.md A10).

`scripts/storage-check.sh` reports the two gaps as "!" lines until they are fixed.

**A6, interim fix (2026-12-18, asteroids.img c54b8aaa):** `prep.d/42-hmdfs-local.sh` (since stage 3 the fallback in `prep.d/42-hmdfs.sh`) bound the local hmdfs tree at
`/mnt/hmdfs/<user>/account/merge_view` and `account/device_view/local`, and the `non_account` tree at its merge view.
Both binds are needed: appspawn makes `el2/distributedfiles` from `merge_view/data/<bundle>`, and file_api's LOCAL
`access()` on a distributedfiles path checks `device_view/local/data/<bundle>/...` instead. With merge_view alone,
Notepad copied the photo in, then found it "not exist" and dropped the note. Tested hands-free: input injected with
`uinput` and apps started with `aa`, both under a borrowed native token (a scratch helper, not in the image). The
photo shared from Gallery to Notepad was saved as an "Image note"; on reopening, Notepad decoded the image from its
distributedfiles. The test note is still in Notepad.

**hmdfs local mode (2026-12-18, asteroids.img f4096b0d; A6's binds retired, kept as the fallback):** prep.d/42-hmdfs.sh
loads hmdfs.ko before the handoff, BMS writes each bundle's appid to `/config/hmdfs`, and storage_daemon mounts
`/data/service/el2/100/hmdfs/account` at `/mnt/hmdfs/100/account` (the donor's options:
`insensitive,merge_enable,...,no_delete_name=.remote_share`), `non_account`, and the cloud view over
`/mnt/data/100/cloud_fuse` (empty: no cloudfiledaemon content). From those it binds `/storage/media/100` (device_view),
`/storage/cloud/100` (cloud_merge_view), Files' `nosharefs/docs` (device_view/local/files/Docs) and appdata's
`el2/distributedfiles`; the Android container binds Docs and Photo from the same views. Nothing was converted: the
existing tree kept every owner, mode and xattr (manifest compare). New files made by apps through hmdfs are owned by
the app (Notepad's attachment 20020068:1009, Files' new folder 20001006:1006, as Download's other entries) and carry
`user.hmdfs.perm`. booted.sh leaves storage_daemon's hmdfs bind of Docs alone. Tested hands-free on two boots: Files'
My phone lists the existing folders (counts and hashes as the backup), Gallery as before the switch (albums, the
Dec 17 photo opens; its picture renders black on the old image too, not storage), Notepad share-in of a 0660 text
saved and reopened through the DEC grant, default deny for apps without one, the DroiTong APK to the installer
(cancelled), deletes through Files. Not seen: user 0 (A8: no hmdfs mount, its distributedfiles empty again).

**A7, the DEC stand-in (2026-12-18, asteroids.img a97ae648):** dec.ko keeps the per-app grants sandbox_manager and
appspawn push into `/dev/dec`, and storage_daemon's sharefs view of Docs (now uncovered: booted.sh no longer binds over it) lets
apps other than the owner and group in only through them, as on the donor ([hmdfs-plan.md](hmdfs-plan.md), "Stage 2:
done"). The 660 APK now opens in DroiTong (the Android installer comes up), and a 0660 text shared to Notepad is
saved as an attachment note. Apps without a grant no longer read Docs by mode, the 0644 files included: that is the
donor's behaviour. Files (`nosharefs`, FILE_ACCESS_MANAGER) is unaffected. `/data/asteroids/no-dec` keeps dec.ko out.

## Backups

- This phone's unique partitions (EFS, and what is still to be taken): [flashing.md](flashing.md), "Before you start".
  Kept outside any repo in `~/harmony-secrets/phone-backup/` (mode 700).
- Android's slot b images: `$HARMONY_BUILD/android-b/`. The stock set to go back to Android:
  `$HARMONY_BUILD/restore-android/` (`./port flash android-prep`).
