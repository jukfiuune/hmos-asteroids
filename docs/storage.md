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
captures) and `m2-test.sh` (sourced by prep.sh). All of it is made again when missing.

A blank userdata (its first 8 KiB zeros and no filesystem found, as after `fastboot erase userdata`) is formatted
ext4 by M1 with the donor's `mke2fs`; an f2fs one (`fastboot -w` may make one) is mounted as it is. HarmonyOS then
starts as on a first boot: setup wizard, preload apps. Anything else that doesn't mount holds the boot rather than
being formatted.

Before 2026-11-15 userdata was "hmosdata": HarmonyOS's data in `data/`, beside the donor's image files, copies of
Android's images, the bundle (unpacked on every boot) and backups. `common/m1/migrate-userdata.sh` (run by M1 when it finds
that layout) moved HarmonyOS's data to the top and our state into `/data/asteroids`, and the rest into
`/data/asteroids/old-hmosdata`.

## Encryption and user storage

- `/data` is unencrypted: the kernel has no fscrypt, and init.cfg's synchronous `sdc filecrypt init_main_user` times
  out (`init_main_user failed`) after holding init ~20 s at M1 time.
- User 100's storage needs hmdfs, which this kernel lacks (ENODEV). As sheng (apply-storage-local-v1.sh):
  `const.distributed_file_property.enabled=false` (prep.sh binds a copy of distributed_file.para), so storage_daemon
  mounts user storage locally; the account is then verified and appspawn stops building `*_preunlock` sandboxes
  ("App data is being decrypted").
- Files showed only the gallery folder: apps' `/storage/Users` is a sandbox bind of `/mnt/user/100/sharefs/docs`, and
  the kernel has no sharefs either. svc/booted.sh binds the real Docs (`/data/service/el2/100/hmdfs/account/files/Docs`)
  at `/mnt/user/100/sharefs/docs/currentUser` in init's namespace, over storage_daemon's (empty) mount when it makes
  one. On the first boot of the 2026-12-16 userdata it did (bind at 55.65 s); after the setup wizard (a lock-screen PIN
  is enrolled) it makes nothing, not even `/mnt/user`, while `/mnt/hmdfs/100`, `/mnt/share/100` and the local binds at
  `/storage/media/100/local` and `/storage/cloud/100` are there; appspawn then logs `errno:2 bind mount
  /mnt/user/100/sharefs/docs` for every app and Files is empty. Which storage_daemon step skips it is not known (its
  boot-time hilog had rotated away). So booted.sh waits up to 2 minutes for that mount and the Docs directory, then
  makes the path itself (0711 root, as the donor's `storage_daemon/storage_user_path.json`) and binds; each outcome is
  one `after-boot: user docs ...` line in the boot log. Sandboxes are built at app start: an app already running
  when the bind is made doesn't see it until it is restarted.
- The bind keeps Docs' owner and modes (20001006:file_manager, drwxrws--x, others x only), which sharefs would have
  presented per app. Only apps with gid file_manager (ohos.permission.FILE_ACCESS_MANAGER, which appspawn maps to gid
  1006) can list it. com.huawei.hmos.filemanager has the permission. The Files app com.huawei.hmos.files requests it
  but isn't granted it: there is no row for it in access_token.db, and its groups are netsys_socket and shader_cache.
  Until 2026-12-17 only com.huawei.hmos.filemanager was installed on this userdata, so the bind alone was enough.
  com.huawei.hmos.files (`/system/app/HmFiles`, removable in install_list.json) was installed by a boot at 06:47 UTC
  that day. booted.sh therefore gives Files' uid (the owner of `/data/app/el1/100/base/com.huawei.hmos.files`) a POSIX
  ACL entry on Docs and everything under it, rwx on directories and rw on files, inherited by new files through
  default ACLs. HO_DATA_EXT_MISC and appdata are skipped. Owner, group and mode bits stay as they are. This is done by
  `/asteroids/bin/user_acl` (common/services/user_acl.c); `user_acl -x <path>` removes the ACLs from one path. Other apps
  still see only what Docs' modes allow them. sharefs would have limited each app to its share. These mounts live in init's namespace: look through `/proc/1/root` or `/proc/1/mountinfo`, not
  M1's `/hmos-root/mnt`.

## Backups

- This phone's unique partitions (EFS, and what is still to be taken): [flashing.md](flashing.md), "Before you start".
  Kept outside any repo in `~/harmony-secrets/phone-backup/` (mode 700).
- Android's slot b images: `$HARMONY_BUILD/android-b/`. The stock set to go back to Android:
  `$HARMONY_BUILD/restore-android/` (`./port flash android-prep`).
