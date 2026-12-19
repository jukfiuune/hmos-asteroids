# sharefs and hmdfs on the 6.6 kernel: feasibility and plan (2026-12-17)

A study only: no kernel was built for the phone, nothing was deployed, and the phone was only read. What exists today
is in [storage.md](storage.md), "Encryption and user storage" (the `distributed_file_property=false` switch and
booted.sh's Docs binds).

## Verdict

| Filesystem, use | Verdict |
|---|---|
| sharefs at `/mnt/share/<id>` (per-app share dirs, `user_id=` only) | **Feasible as is**: OpenHarmony's code as a module, two one-line build fixes |
| sharefs over Docs (`/mnt/user/<id>/currentUser/other`, `override_support_delete`) | **Not without implementing the override semantics ourselves**, plus a DEC stand-in for per-token grants to match HarmonyOS. This is the stage that fixes DroiTong's 660 APK install (section 4): the open code parses the option and ignores it, and its level-based permission model is wrong for Docs (below). About a 150-line patch to sharefs, our design |
| sharefs on appdata (`sniffer,...`) | **Not without reimplementing `sniffer`**: an unknown Huawei option that the open code rejects (EINVAL). Not needed: storage_daemon tolerates the failure |
| hmdfs, local (single-device) mode | **Done 2026-12-18 (stage 3, deployed). Feasible with listed patches**: four build fixes, one unexported symbol avoided, and the Huawei mount option `no_delete_name=` added. Without that last one the account mount fails, and with `distributed_file_property=true` the user's storage then doesn't mount at all |
| hmdfs, cross-device mode | Not needed here (no peer devices); untested; the donor also uses an ioctl the open code lacks |

Two findings outside the kernel come first (section 3) and need no kernel change: storage_daemon's
`PrepareAppdataDir` never runs after the first boot, and init's `/mnt` has no `/mnt/data`. The one container symptom
the kernel side does fix is the 660 APK that DroiTong can't read (section 4). It needs stage 0 plus the sharefs Docs
override (stage 2), and a DEC stand-in to keep HarmonyOS's per-grant limits.

## 1. Source and build

**Where.** `~/harmony-build/ref/ohos-kernel-6.6`: gitee `openharmony/kernel_linux_6.6`, commit `05abe5cb2815`
(2025-09-04, "6.0 Release" branch, shallow). It is the OpenHarmony 6.6 tree, not ours. `fs/hmdfs` and `fs/sharefs` are
self-contained there. Outside those two directories the only references are `fs/Kconfig:33-34` and
`fs/Makefile:67-68`. The master branch's `super.c` of both and `hmdfs.h` were also read on gitee: they have the same
option tables and ioctls as this tree. The 5.10 tree differs only by an extra hmdfs option, `developer`.

| | sharefs | hmdfs |
|---|---|---|
| Files / lines | 12 / 2,221 | 57 / 31,628 |
| Kconfig | `SHARE_FS` (tristate), `SHAREFS_SUPPORT_OVERRIDE`, `SHAREFS_SUPPORT_WRITE` (depends on OVERRIDE) | `HMDFS_FS` (tristate), `HMDFS_FS_PERMISSION`, `HMDFS_FS_ENCRYPTION` (depends on `TLS`), `HMDFS_FS_DEBUG` |
| Kernel features used | configfs (`/config/sharefs/<bundle>/appid`) | configfs (`/config/hmdfs/<bundle>/appid`), sysfs `/sys/fs/hmdfs/<dev>/cmd`, TCP sockets (comm/), kTLS only with `HMDFS_FS_ENCRYPTION`, user xattrs on the lower fs (`user.hmdfs.perm`, `user.hmdfs_cache`) |
| fscrypt | not used | not used |
| Hooks outside fs/ (mm, security, include) | none | none |

Our kernel already has every dependency (`src/out/kernel/.config` and the phone's `/proc/config.gz`):
`CONFIGFS_FS=y`, `TLS=m`, `NET=y`, `FS_ENCRYPTION=y`, `MODULE_SIG_FORCE` not set. `CONFIG_FORTIFY_SOURCE=y` and
`CONFIG_WERROR` are what break the build as it stands.

**Build test (done, scratch only).** Both were built as external modules against `src/out/kernel` with
`build/kernel-env.sh` (clang 23.1.3): `make O=../out/kernel M=<dir> modules`. Neither needs a built-in change. vermagic
`6.6.142-android15-8-4k-g5b57d0b0722e-dirty` is the phone's `uname -r`. Module sizes unstripped: sharefs.ko 824 KB,
hmdfs.ko 6.7 MB. These are the patch-sized items:

| # | Item | Fix | Why |
|---|---|---|---|
| S1 | `fs/sharefs/main.c:191` `MODULE_LICENSE("GPL V2")` | `"GPL v2"` | the capital V is not a GPL string to modpost, so the GPL-only symbols are refused |
| S2 | sharefs main.c | `MODULE_IMPORT_NS(VFS_internal_I_am_really_a_filesystem_and_am_NOT_a_driver)` | GKI puts VFS exports in that namespace (`fs/Makefile:10` of our tree). In-tree builds get it for free |
| H1 | hmdfs main.c | the same `MODULE_IMPORT_NS` | as S2 |
| H2 | `fs/hmdfs/comm/protocol.h` | the 19 `char x[0];` become flexible arrays `x[]` | FORTIFY_SOURCE: `__write_overflow_field` at `hmdfs_client.c:378` (memcpy into `buf[0]`) is an error under WERROR, and a runtime warning without WERROR |
| H3 | `fs/hmdfs/hmdfs_trace.h:588` | drop the stray `__entry->ret` argument from `TP_printk` | `-Wformat-extra-args` |
| H4 | `fs/hmdfs/inode_local.c:191` | `__maybe_unused` on `__lookup_nosensitive` | `-Wunused-function` |
| H5 | `fs/hmdfs/file_cloud.c:178` `filemap_remove_folio()` | in the readahead error path, leave the folio `!uptodate` and unlock it (the VFS rereads it through `read_folio`), as other filesystems do | not exported by our kernel (only `__filemap_remove_folio` is). The alternative is a one-line `EXPORT_SYMBOL` in `mm/filemap.c`, a boot-image change for a cloud-view error path |
| H7 | `no_delete_name=` (storage_daemon's account mount) | parsed, entries of that name not deletable or renamable (`0002-no-delete-name.patch`, done 2026-12-18) | without it the donor's first hmdfs mount fails EINVAL |
| H6 | the module's Kbuild | `ccflags-y += -DCONFIG_HMDFS_FS_PERMISSION` (and for sharefs `-DCONFIG_SHAREFS_SUPPORT_*` if used) | in an external build the Kconfig bools don't reach `autoconf.h` |

With these, `modinfo` shows `depends:` empty, license GPL v2, import_ns as above. The modules would be built like
kstate and hwlog (built with the asteroids partition, staged into vendor_boot by `build/assemble-boot.sh:45-57`, unsigned; the kernel doesn't force signatures) and loaded by M1 before
the handoff. They must be loaded before init's `storage_daemon.cfg` job, which does `mount configfs none /config`
and `chown foundation system /config/hmdfs` and `/config/sharefs`. BMS (`libbms.z.so`) then writes
`/config/{hmdfs,sharefs}/<bundle>/appid`, the layout both modules' configfs code expects.

## 2. What the donor expects, against the open code

Sources: the donor's `/system/etc/storage_daemon/storage_mount_info.json` (the mount table storage_daemon runs),
`storage_user_path.json`, `distributed_file.para`, `appdata-sandbox.json`, `strings` of `/system/bin/storage_daemon`,
`appspawn`, `libappspawn_*.z.so`, `hmos_bindfs`, and OpenHarmony's storage_service master on gitee
(`services/storage_daemon/user/src/mount_manager.cpp`, `ipc/src/storage_daemon.cpp`, `crypto/src/key_manager.cpp`).
The donor's storage_daemon is newer than OpenHarmony master: its mounts are table-driven (`UserPathResolver`,
`MountNodeInfo::MountDir`) where master hard-codes them. The paths and options are the same.

### Mount calls (all `MS_NODEV`, type strings `"hmdfs"` and `"sharefs"`)

| Source to target | Type | Data | Open code |
|---|---|---|---|
| `/data/service/el2/<id>/hmdfs/account` to `/mnt/hmdfs/<id>/account` | hmdfs | `local_dst=/mnt/hmdfs/<id>/account,user_id=<id>,ra_pages=512,cache_dir=/data/service/el2/<id>/hmdfs/cache/account_cache/,cloud_dir=/mnt/data/<id>/cloud,merge,no_delete_name=.remote_share` | **`no_delete_name=` not parsed: `hmdfs_parse_options` returns -EINVAL** (`fs/hmdfs/super.c:165`), so the mount fails. Everything else is parsed |
| `.../hmdfs/non_account` to `/mnt/hmdfs/<id>/non_account` | hmdfs | the same without `no_delete_name` | all parsed |
| `/mnt/data/<id>/cloud_fuse` to `/mnt/hmdfs/<id>/cloud` | hmdfs | `local_dst=...,user_id=,ra_pages=512,cache_dir=.../hmdfs/cloud/,cloud_disk` | all parsed; options `no_return` (failure tolerated). Needs cloudfiledaemon's FUSE at the source |
| `/data/service/el2/<id>/share` to `/mnt/share/<id>` | sharefs | `user_id=<id>` (from code, `SharefsMount`) | parsed; semantics match (bundle/`r`/`rw` levels) |
| `/storage/media/<id>/local/files/Docs` to `/mnt/user/<id>/currentUser/other` | sharefs | `override_support_delete,user_id=<id>` | parsed, **flag unused**: `sbi->override_support_delete` is set (`super.c:69`) and never read |
| `/mnt/user/<id>/nosharefs/appdata` to `.../currentUser/{other,filemgr}/appdata` | sharefs | `sniffer,override_support_delete,user_id=<id>` | **`sniffer` not parsed: -EINVAL** (`super.c` default case) |

After hmdfs mounts, binds: `account/device_view/` to `/storage/media/<id>`, `account/cloud_merge_view/` to
`/storage/cloud/<id>/`, `device_view/local/files/Docs` to `/storage/cloud/<id>/files/Docs`. With hmdfs off
(`SupportHmdfs()` false, our case) only `local_hmdfs` binds of `.../hmdfs/account` to `/storage/media/<id>/local/` and
`/storage/cloud/<id>/` are made. `nosharefs/docs/currentUser` is a **plain bind** of `currentUser/filemgr`, which is a
plain bind of Docs, on the donor too. So booted.sh's nosharefs bind is what HarmonyOS does. Only
`sharefs/docs/currentUser`, the path for ordinary apps, is a sharefs view.

**appspawn** mounts no hmdfs or sharefs itself. It binds `/mnt/user/<id>/{sharefs,nosharefs}/docs` (by
FILE_ACCESS_COMMON_DIR, FILE_ACCESS_MANAGER, FILE_CROSS_APP), `/mnt/hmdfs/<id>/account/merge_view/data/<bundle>/`
to an app's `el2/distributedfiles`, `/mnt/hmdfs/<id>/cloud/data/<bundle>/` to `el2/cloud`, and `/mnt/share/<id>/<bundle>`
to `el2/share`. `const.startup.appspawn_support_nosharefs.enable` is unset on the phone.

### ioctls, sysfs, xattrs

| | Donor | Open code |
|---|---|---|
| `HMDFS_IOC_SET_SHARE_PATH` `_IOW(0xf2,1,{u32 src_fd; char cid[]})`, `GET_WRITEOPEN_CNT` `_IOR(0xf2,2,u32)`, `GET_DST_PATH` `_IOR(0xf2,3,u32)` | dfs/file-share libraries | present. The struct sizes were not compared with the donor binaries (stripped; cross-device use only) |
| `HMDFS_IOC_FORBID_OPEN` `_IO(0xf2,12)` | storage_daemon `ForbidOpen` before unmounting a user ("forbid ioctl success/fail") | **absent**: returns ENOTTY, which storage_daemon only logs. Matters only at user stop |
| `_IOR(0xAC,77,int)` | storage_daemon `IsSysFsInUse`, on the hmdfs paths at unmount | absent (not an hmdfs number) |
| `/sys/fs/hmdfs/<st_dev>/cmd` | storage_daemon chowns it to dfs:system; libdistributedfiledaemon and libdfsutils use `/sys/fs/hmdfs/` | created (`comm/device_node.c:1402`). The cmd protocol for peers was not compared |
| `user.hmdfs.perm` | libcloudfiledaemon | the same name (`authority/authentication.h:35`) |
| `user.cloud.*` (cloudid, location, ...) | cloud daemons and media | not hmdfs: they live on cloudfiledaemon's FUSE |

### The Docs view: why the open sharefs doesn't fit

The open sharefs assigns permissions by depth (`authentication.c:fixup_perm_from_level`). Its root's children are
taken as bundle names: owner `user_id*200000 + appid` from configfs, mode 0550. Their children named `r` and `rw`
become read-only and read-write dirs. That is the `/mnt/share` layout. Mounted over Docs, `Desktop`, `Download` and
the rest would show as `20000000:20000000 0550`. With `SHAREFS_SUPPORT_OVERRIDE` (compile-time, meant for 2in1),
`sharefs_permission()` returns 0 for everyone. Lookups and creates then run with fsuid and fsgid set to that synthetic
owner, so new files in Docs would be owned by uid 20000000 on ext4. OVERRIDE also applies to every sharefs mount,
`/mnt/share` included. Huawei evidently made override a per-mount option (`override`, `override_support_delete`),
but the open code never acts on it.

Patch **S3** (our design): act on `sbi->override || sbi->override_support_delete` at run time instead of
`CONFIG_SHAREFS_SUPPORT_OVERRIDE`. In override mounts: copy the lower inode's owner and mode (no levels), let any
caller that has the mount pass `permission()` (the sandbox bind is the access control, as appspawn's flags already
decide who gets `sharefs/docs`), and run create/mkdir/unlink/rmdir/rename with fsuid and fsgid of the lower parent's
owner (Docs is `20001006:file_manager` with setgid). `_support_delete` allows unlink/rmdir/rename, plain `override`
doesn't. Build with `SHAREFS_SUPPORT_WRITE`'s code paths always compiled. Mounts without these options keep today's
behaviour. This can't be checked against Huawei's implementation: the HongMeng kernel is not Linux code.

`sniffer` (appdata views for the file manager) stays unsupported: storage_daemon logs the failure and goes on
(`MountAppdata` returns success). Accepting it as a no-op would be a workaround with unknown semantics.

### `no_delete_name=` for hmdfs

Patch **H7**: parse `no_delete_name=%s` into `sbi`, and in the local and merge-view unlink, rmdir and rename paths
return `-EPERM` when the victim's name equals it (`.remote_share`: the dfs share root inside the account tree). That
meaning is inferred from the name and the path. An alternative is to accept and ignore it, but that would be a loud
workaround. Without H7, hmdfs can't be enabled at all: the account mount is the first one, and `MountFileSystem`
returns on its failure, skipping non_account, sharefs and appdata.

## 3. Why storage_daemon made nothing under `/mnt/user/100` after the first boot

Found in the previous boot's kernel log in pstore (`/sys/fs/pstore/console-ramoops-0`): storage_daemon logs to kmsg.
Lines 1020-1254 and 4108-4540 of that file:

1. `11.85 s` init: `LoadFscryptPolicy: buf or fscrypt policy is empty`, `Init fscrypt failed, not enable fscrypt`
   (our fstab has no `fscrypt=`). `init_global_key` execs nothing.
2. `11.92 s` init runs `init_main_user` (sync `sdc`). In the donor's sdc that calls
   `InitGlobalUserKeys`, then `CheckServiceStatus serviceFlags=2`: `samgr is nullptr, retry`, 1000 tries over 20 s.
   `32.05 s`: `samgr retry failed`, `InitGlobalUserKeys: service check failed, err=13600012`, and init logs
   `bootfail DataSecretKey name: init_main_user, ret: 12` and `Execute command "init_main_user" took 20213 ms`.
   samgr isn't up yet at that point in our boot, so sdc can never succeed there.
3. `InitGlobalUserKeys` is the per-boot caller of `MountManager::PrepareAppdataDir`. It creates the `appdata`
   group of `storage_user_path.json` (all of `/mnt/user/<id>/...`) for every user found under `/data/app/el1`.
   OpenHarmony master shows the same: storage_daemon.cpp `InitGlobalUserKeys` returns before `PrepareAppdataDir` on
   any error. The only other caller is `StorageDaemon::PrepareUserDirs`, run when a user is created. That is why the
   first boot after the wipe (user 100 created by the wizard) had `/mnt/user/100` and later boots don't.
4. `35.16 s` `MountByUser(100)`: `CreateVirtualDirs` fails on `/mnt/data/100/...` (errno 2, see below). `LocalMount`
   succeeds, `MountSharefs` fails on `/mnt/share/100` with **errno 19 (ENODEV, no sharefs)**, and `MountAppdata`'s
   `MountDir` gets "dst path invalid" for every `/mnt/user/100/...` target (they were never made) yet returns success.

The fix belongs in the boot order, not the kernel: let `init_main_user` run once samgr is up, or re-run
`sdc filecrypt init_main_user` after samgr starts. The second would be a registered workaround in the boot scripts. It
also gives back 20 s of boot time. Test without a reboot (a phone write; needs the go-ahead): run
`nsenter -t 1 -m -- /system/bin/sdc filecrypt init_main_user` (as root, in init's namespace) and check that
`/mnt/user/100/{nosharefs/appdata,currentUser}` appear. One logged boot then confirms the order: the same pstore
lines, with `InitGlobalUserKeys` reaching `PrepareAppdataDir: >>> ENTER <<< userId=0`. booted.sh's Docs binds stay
needed until then. They are what HarmonyOS does for nosharefs either way.

**`/mnt/data` is missing.** Init's `/mnt` is M1's fresh tmpfs (`common/m1/init:169-171`, `hmos-mnt`). The donor's
init binary creates `/mnt/data` in a stage M1 replaces (`strings /system/bin/init`: "mkdir /mnt/data failed").
storage_daemon.cfg's `mkdir /mnt/data/external` and the rest aren't recursive and fail too. Nothing under
`/mnt/data/<id>` exists (`cloud`, `cloud_fuse`, `media_fuse`, `hmdfs`, `HO_MEDIA`), so `MountMediaFuse` fails
(errno 2, pstore). A one-line `mkdir` in M1 (mode as the donor's init sets it, to be checked) fixes it. It is a
prerequisite for hmdfs's `cloud_dir` and the cloud mount, and for the container's A2O mounts (section 4).

## 4. The Android container

The storage symptom measured by the anco session is in [anco.md](anco.md) (commit 4059111): an APK from Files >
Download installs only when it is world-readable. Its read path is traced at the end of this section. First, the
container's own storage mounts, as the config and the phone show them:

- iSulad's container config (`anco_override_hostconfig.json`) binds no hmdfs or sharefs path. The storage glue is
  `virt_device_broker.cfg`, `/system/etc/virt_service/xbind_server/xbind-mount.json` and `/system/bin/hmos_bindfs`,
  which runs `/system/bin/bindfs` (FUSE, libfuse).
- **O2A (HarmonyOS to Android)**, bind mounts from `/storage/media/<id>/local/files/{Photo,Docs}`, read-only, into
  `anco_hmos_data/media/0/{Pictures/oh_pictures, MyHarmonyOSDevice, 我的手机(鸿蒙)}`: present on the phone. They read
  through the LocalMount bind, so they work without hmdfs. With hmdfs they would read the `device_view` and see the
  same files.
- **A2O (Android to HarmonyOS)**: `anco_hmos_data/media/<ancoUser>/` bound to `/mnt/data/<id>/HO_MEDIA`, then a FUSE
  bindfs (uid mapping to user_data_rw/file_manager) onto `.../hmdfs/account/files/Docs/HO_DATA_EXT_MISC`. **Missing**:
  `Docs/HO_DATA_EXT_MISC` is an empty directory, not a mount, and there is no FUSE mount at all. The first step can't
  work without `/mnt/data`.
- **Media DB** `oh_mldb` (FUSE bindfs of medialibrary's rdb into the guest's MediaProvider): **missing**, no FUSE mount.
- `/dev/fuse` is `root:root 0660` in init's `/dev`. Whether hmos_bindfs runs as root was not checked.

### Installing an APK from Files (the user's symptom, [anco.md](anco.md) "Installing an Android app")

An APK in Files > Download with mode 660 (owner 20001006, group 1006 file_manager, as Docs files are created) fails
in DroiTong's FileTransformPage with `fileUri catch failed! {"code":13900012}`. `chmod 644` fixes it. The read path:

- It is **DroiTong's own HarmonyOS process** that reads the file, not the guest. DroiTong (`com.droi.tong`, uid
  20020201 on this phone, the owner of `/data/service/el2/100/share/com.droi.tong`) requests no file permission at all
  (module.json: INTERNET, GET_NETWORK_INFO, KEEP_BACKGROUND_RUNNING, ACCESS_FUSION_MANAGER). It gets the file as a
  `file://docs/storage/Users/currentUser/Download/...` URI that Files grants when it opens the APK. OpenHarmony's
  file URI code returns the sandbox path itself for the `docs` authority, and the app opens it there.
- 13900012 is EACCES. A missing path would be 13900002, ENOENT. So `/storage/Users` exists in DroiTong's sandbox.
  Without FILE_ACCESS_MANAGER, that is appspawn's FILE_ACCESS_COMMON_DIR bind of `/mnt/user/100/sharefs/docs`
  (`appdata-sandbox.json:802-811`). Other apps that request no file permission have the same bind on the phone
  (`/proc/<pid>/mountinfo`: com.huawei.hmos.files, `com.ohos.sceneboard:AodSettingsAbility`,
  `privacycenter:sys/commonUI`, all `/user/100/sharefs/docs`). On this port that path is booted.sh's plain bind of
  Docs, so ext4 modes decide. DroiTong's uid isn't the owner and it has no gid 1006 (no FILE_ACCESS_MANAGER), so a
  660 file is refused and a 644 one is readable (directories are `drwxrws--x`, so others can traverse). Not checked
  live: DroiTong wasn't running during this check, so its groups and mountinfo are inferred from the error code and
  the config.
- Not the other two routes. The `/mnt/share/100/<bundle>` file-share route: `share/com.droi.tong` is empty, no `r/`
  entry was made, and storage_daemon's sharefs mount there fails anyway (ENODEV). The guest's `MyHarmonyOSDevice`
  bind: the guest isn't involved until DroiTong has copied the APK, and that bind is a plain read-only bind on the
  donor too (`xbind-mount.json` O2A), so its modes are the same as here.
- What HarmonyOS presents there: `sharefs/docs/currentUser` is a bind of `currentUser/other`, a sharefs mount of Docs
  with `override_support_delete` (`storage_mount_info.json`). Its job is to let a 660 file through to apps that are
  neither owner nor group. Per-file access is then decided by the token's grant, not by modes. The donor's
  sandbox_manager and appspawn hold that per-token policy in the kernel through `/dev/dec`
  (`libsandbox_manager_service.z.so`: `/dev/dec`, `dec_permission`; `libappspawn_sandbox.z.so`: `/dev/dec`;
  `libappspawn_dec_util.z.so`: `dec-paths`, `/storage/Users/currentUser`). This kernel has no `/dev/dec`, and the
  open 6.6 tree has no DEC code. OpenHarmony's DEC module lives outside the kernel tree (not located in this study).
- Which stage fixes it: **stage 2 (S3, sharefs override over Docs)**, which needs **stage 0** so storage_daemon makes
  and mounts `currentUser/other` itself. Stage 1 (`/mnt/share`) isn't on this path. Stage 3 (hmdfs) only changes the
  view below sharefs (the lower is `/storage/media/100/local/files/Docs`); its permission mapping doesn't reach
  DroiTong. **The catch:** S3 without DEC lets every app that has the `sharefs/docs` bind read and write all of
  Docs, not just the granted file. That is wider than HarmonyOS. Parity needs a DEC stand-in (a small LSM-style
  check of path against token, as kstate and hwlog stand in for Huawei devices), or S3 limited to read-only
  for non-owners (registered as a workaround). The narrow alternative anco.md names, a mode rule for Download, is a
  workaround in userspace and leaves HarmonyOS's design aside.

**Checked on screen (2026-12-17, image 7696d31f, swipe lock, no PIN).** Panel captures are on the phone in
`/data/local/tmp/` (quarter-size PPM):
- `cap-files.ppm` (Browse), `cap-files-myphone.ppm`: Files > My phone lists Docs (Download, Compatible data, Sounds,
  Documents, Gallery), with no manual step after the boot.
- `cap-gallery.ppm`: Gallery (Photos) opens. The library is empty.
- `cap-files-download.ppm`: Download with `F-Droid.apk` (644) and `F-Droid-660.apk` (660, `20001006:1006`, made
  for this test).
- `cap-droitong-660.ppm`, `cap-droitong-660b.ppm`, `cap-droitong-644.ppm`: opening either APK from Files shows
  nothing. **The 660 baseline could not be taken: the open stalls before DroiTong reads the file.** Files' commonUI
  calls `openFileByOtherApp` and `startAbility`. foundation's AMS then blocks in a synchronous call into
  `libbundle_framework_broker_client` (`SERVICE_TIMEOUT_WARNING`, AbilityManagerService::StartAbility, 10 s), and
  bms_broker blocks in `libbms_broker_proxy_proxy` toward the guest
  (`BrokerXCollie_BmsBroker_OnRemoteRequest_66816`, 20 s). The first open also started the container, and later
  opens with the guest at `boot_completed=1` stall the same way, for the 644 file as well. Logs copied to
  `/data/local/tmp/SERVICE_TIMEOUT_WARNING-{6343,12862}-*.log`. anco.md recorded this route working on 99612dab, so
  this is a regression since then: stage 0 (e19acf84), the audit's 7696d31f, or container state. Not bisected here.
- **Re-checked 2026-12-17 (anco session, 7696d31f then ad8098b5): not an image regression; the 660 baseline.** With a
  freshly started Files the route works on both images: `F-Droid-660.apk` reaches DroiTong and fails there with
  `FileTransformPage ... fileUri catch failed! {"code":13900012}` ("File loading failed, please exit and retry"), and
  `F-Droid.apk` (644) reaches the guest installer ("Can't install: network verification failed" with the phone
  offline). This is the stage 2 baseline: 660 refused at DroiTong's open, 644 installs. What made opens "show nothing"
  is RSS's freezer: SUSPEND_MANAGER freezes a background app ~3 s after it leaves the screen (`/dev/frz/Frozen`: Files,
  `commonUI`, DroiTong), and starting it again doesn't thaw it. AMS's ScheduleAcceptWant to the frozen process waits,
  `LIFECYCLE_TIMEOUT` fires after 10 s, AMS kills it, and only then does SUSPEND_MANAGER log `ProcTransitThaw`. The
  same happens on 99612dab (deployed for the test: Files frozen at 3 s, relaunch thawed only at the kill), so it
  predates stage 0. RSS's low-power manager logs `SendMsgToKernel: netlink channel is not init` with each action; the
  thaw on an incoming call looks like it depends on that kernel channel (Huawei's), which our kernel lacks. Also seen:
  with the screen on and no Android app in front, RSS tries to pause the container every ~6 s (`pause anco result =
  141`, rolled back), sending PRE_FREEZE to every broker each time. `scripts/anco-check.sh` now reports any broker
  binder call outstanding for 5 s (`broker round-trip`).

So stage 0 and stage 2 fix the APK install. The other container gaps (A2O, media DB) need `/mnt/data` (section 3) and
a working FUSE bindfs (its log and `/dev/fuse` access). hmdfs would make `/storage/media/<id>` the device view the
O2A binds expect, with the same contents.

## 5. Encryption, `/dev/code_sign`, keys

- **fscrypt is in the kernel** (`CONFIG_FS_ENCRYPTION=y`, also `FS_ENCRYPTION_INLINE_CRYPT`). [kernel.md](kernel.md) and
  [storage.md](storage.md) say "no fscrypt", which is wrong for the kernel. What is missing is HarmonyOS's side:
  our fstab has no `fscrypt=` policy, so init logs "not enable fscrypt", the ext4 `/data` (sda13) is mounted without
  it, and storage_daemon logs `FscryptSyspara has not enabled` and skips every key
  (`ActiveCeSceSeceUserKey: ... skipping`). The donor's key path is Huawei's FBEX: `ioctl` on `/dev/fbex_cmd` and
  `/dev/fbex_uece` (strings: `InstallKeyToKernel: ioctl fbex_cmd failed`), keys from HUKS in the TEE. Neither device
  exists here, and the TEE is parked. The donor's own `/data` is `hmfs` with
  `fscrypt=1:aes-256-cts:aes-256-xts` (`fstab.Kirin9010`). Encryption is therefore not reachable through fscrypt alone.
- **hmdfs and sharefs need no encryption.** Both stack on any lower directory. Local mode on our unencrypted ext4
  works as far as the code shows: it needs user xattrs (ext4's default) and does case-insensitive lookups by scanning
  directories, since the donor mounts without `sensitive` and our ext4 has no casefold (the donor's hmfs has
  `fscasefold`). That costs lookups in large directories.
- **With `distributed_file_property.enabled=true` again**, storage_daemon's `MountByUser` checks `GetFileEncryptStatus`
  first. With no fscrypt policy that passes, as it does now, and only `MountFileSystem` changes branch (`HmdfsMount`
  account, `HmdfsTwiceMount`, non_account, cloud). No key handling changes. The risk is the hmdfs mounts themselves:
  if the account mount fails (H7 missing), `MountByUser` returns an error, the user's storage is not mounted, and the
  "App data is being decrypted" state that apply-storage-local-v1 got rid of comes back.
- **`/dev/code_sign`** is OpenHarmony's code-signing driver (`fs/code_sign`, not in the shallow tree: Kconfig
  references it at `fs/Kconfig:132`, it hooks `fs/verity`). It is unrelated to hmdfs and sharefs.

## 6. Staged plan

Every stage starts with a runtime test: `insmod` from `/data/local/tmp`, a manual mount on scratch directories,
`rmmod`. That needs no image and no reboot, only the user's go-ahead for phone writes.

### Stage 0: no kernel (implemented 2026-12-17)
The 20 s wait wasn't init and samgr racing. **samgr was dead.** M1's `mdev -s` makes every `/dev` node 0660 root,
and HarmonyOS's ueventd sets its modes (`/dev/urandom 0666`) only after the first services have started. On every boot
hilogd, samgr, hdf_devmgr, param_watcher and storage_manager abort within a second:
`random_device failed to open /dev/urandom: Permission denied` (their `cppcrash-*.json`, LAST_FATAL_MESSAGE). The
binder context manager then never appears ("transaction call to 0:0 failed"), and sdc's `CheckServiceStatus` retries
for 20 s while init is blocked in the synchronous `init_main_user`. init reaps the dead services only at 32.5 s and
starts samgr again: that is the 32 s start of samgr, foundation and the rest. With samgr up, the same command took no
measurable time on the running phone and reached `PrepareAppdataDir`. It then stopped at `/mnt/data/100/` (errno 2).
With `/mnt/data` made, it made every `/mnt/user/100/...` path and the startup binds (`nosharefs/docs`, `sharefs/docs`
self-binds made shared, `appdata/el1/base`). The fix keeps HarmonyOS's own order; no init.cfg change:

- Change: `common/boot/prep.d/50-devices.sh` sets null, zero, full, random, urandom, tty and ptmx to 0666 (the donor's
  ueventd modes) before the handoff. `common/boot/prep.d/40-data.sh` makes `/mnt/data` (0711 root) in the root's
  `/mnt`. Each logs one line. `svc/booted.sh` leaves a path alone that storage_daemon already bound to Docs and binds
  over storage_daemon's empty `currentUser/other` at sharefs (no sharefs), saying which. `scripts/storage-check.sh`
  (run by health.sh) checks all of it.
- Image: asteroids only (prep.d and svc are in asteroids.img). The same fix belongs in M1 eventually (an mdev.conf
  with these modes, `/mnt/data` next to the tmpfs), but that is init_boot and not needed while prep.d does it.
- Pass conditions, after a cold boot with no manual step:
  1. Files lists Docs. The commonUI process (`com.huawei.hmos.filemanager:sys/commonUI`) has `/storage/Users` from
     `nosharefs/docs` with `currentUser/Download` in it, and a Files screenshot shows the folders.
  2. storage_daemon provides `nosharefs/docs/currentUser` (booted.sh: "already mounted by storage_daemon");
     booted.sh's bind is at `sharefs/docs/currentUser` only, over storage_daemon's empty mount. One mechanism per path,
     each logged.
  3. No `/dev/urandom` aborts. `init_main_user` reports success and is not 20 s ("took" in the kernel log). samgr
     starts once, about 20 s earlier than 32.5 s.
  4. Gallery and media unaffected (the photos app opens; the media FUSE mount is present or fails no worse than before).
  5. The container still starts when DroiTong is opened, and its Photo and Docs binds appear (`scripts/anco-check.sh`).
  6. Boot to desktop ("desktop up" in the boot log) before and after: before 46.2 s.
  7. `scripts/health.sh` no worse. Before, it had 3 "!" lines: native crashes since boot (hdf_devmgr, hilogd, samgr,
     param_watcher, storage_manager: the urandom aborts, which this stage removes) and two cellular lines (SIM out, not
     this stage's).
- Result (asteroids.img e19acf84, deployed 2026-12-17, two reboots): pass 1 by sandbox. The phone has a PIN, so Files
  can't be opened from here. Docs is listed at `/storage/Users/currentUser` by a nosharefs app (com.ohos.FusionSearch,
  gid 1006: the bind commonUI gets) and by every sharefs app, with no manual step. Pass 2: booted.sh logged "user docs at
  .../nosharefs/docs/currentUser: already mounted by storage_daemon" and "user docs mounted at .../sharefs/docs/currentUser
  (over storage_daemon's mount of /user/100/currentUser/other)" on both boots. Pass 3: no urandom aborts; foundation
  started at 12.8 s (32.5 s before), and the console buffer from 12.27 s is already inside the service start that used
  to begin at 32.5 s. init_main_user's own line had rotated out of the kernel log, pstore and hilog. Pass 4: storage_daemon's media
  FUSE now mounts (`/mnt/data/100/media_fuse/Photo`, never before); medialibrary is running. Pass 5: the container
  started (guest init up, Play 3/3); the Photo and Docs binds are present, and A2O's `/mnt/data/100/HO_MEDIA` bind now
  exists (`HO_DATA_EXT_MISC`'s FUSE bindfs still doesn't). Pass 6: desktop up at 36.3 s and 36.2 s (46.2 s before).
  Pass 7: health.sh's crash line is gone. Its 3 "!" lines are all cellular with the SIM out: the two from before plus
  "WMS lists 0 stored messages (list failed)", cellular's area.
- Rollback: redeploy the previous asteroids.img (99612dab, copy in `~/harmony-scratch/asteroids-prev/`). Data risk:
  none (tmpfs directories, device modes, mounts).

### Stage 1: sharefs for `/mnt/share/<id>` (deployed 2026-12-17, efc8e2a9)
- Kernel: sharefs.ko, built by `common/kernel/sharefs/build-sharefs.sh`. It takes `fs/sharefs` from the pinned
  OpenHarmony tree (`ref/ohos-kernel-6.6` at 05abe5cb, build/fetch-sources.sh) and applies
  `0001-module-license-gpl-v2.patch` (S1) and `0002-import-gki-vfs-namespace.patch` (S2). It is built against
  `src/out/kernel` and left unsigned, like kstate.ko and hwlog.ko (the kernel doesn't force signatures). No Kconfig or
  kernel change.
- Image: **asteroids only.** `build/asteroids/kmod.sh` installs it as `/asteroids/modules/sharefs.ko`, and
  `prep.d/40-data.sh` insmods it before the handoff (one log line). vendor_boot and boot.img are unchanged. It must
  load before HarmonyOS starts: storage_daemon.cfg chowns `/config/sharefs`, and BMS writes every bundle's appid
  there when it loads its data (OpenHarmony `bundle_data_mgr.cpp`: `LoadDataFromPersistentStorage` calls
  `RestoreUidAndGid`, which calls `BundleUtil::MakeFsConfig(name, bundleId, "/config/sharefs/")` for each bundle on
  every boot). Without the appids, a live test (insmod, manual mount) showed every bundle dir as `20000000 0550`.
  Apps would then lose their own share directory.
- Side effect at Docs: storage_daemon's `currentUser/other` mount (sharefs over Docs, `override_support_delete`) now
  succeeds, with the open code's level semantics. booted.sh sees a mount that isn't Docs and binds Docs over it at
  `sharefs/docs/currentUser`, as before. The two appdata mounts with `sniffer` still fail (EINVAL), as designed.
- Test: `grep sharefs /proc/filesystems`; storage_daemon's `MountSharefs` for `/mnt/share/100` succeeds (its log
  line); `/mnt/share/100` is a sharefs mount (`scripts/storage-check.sh`); `/config/sharefs/<bundle>/appid` exists; an
  app's dir shows its own uid; it survives a reboot (unmount, load, mount again). Sharing a file between two apps by
  URI grant through `el2/share` needs a sender that uses the share route. The Files-to-DroiTong route doesn't
  (section 4).
- **Result (2026-12-17, asteroids.img dba1b915: faf9e69 + 2f9116b): rolled back.** prep logged "storage: sharefs
  loaded" at 8.64 s. storage_daemon mounted `/mnt/share/100` as sharefs (`rw`), and the Docs sharefs at
  `currentUser/other` mounted too (booted.sh bound Docs over it, "over storage_daemon's mount of /"). But
  **`/config/sharefs` stayed empty** (owned foundation:system by storage_daemon.cfg, 0 bundle entries), so every bundle
  dir showed as `20000000 0550` and apps lost their own `el2/share`. The phone was put back on 7696d31f the same hour
  (share dirs per-app again, desktop at 36.4 s). The donor's libbms does have the writes: three sites (0x1cb7ec,
  0x1cb958, 0x1cbb5c) pass `/config/hmdfs/`, then `/config/sharefs/`, then `/config/hmdfs/` to one helper
  (0x4154f4), the shape of OpenHarmony's `RestoreUidAndGid`. Not yet known: whether those sites run at boot on the
  donor build (they may be the install and clone paths only), or whether the helper fails here (configfs mkdir as uid
  5523; ordering against storage_daemon.cfg's chown). Next step, no deploy: insmod at runtime, chown `/config/sharefs`
  as storage_daemon.cfg does, install or update one app, and see whether its `appid` appears (BMS's
  "make bundle dir error"/"open file ... failed" in hilog if not). Stage 1 stays off until BMS's appids appear at
  boot: prep.d loads the module only when `/data/asteroids/sharefs` exists (off by default). Writing them from our own script would stand in for BMS and is not the plan. The two-app URI-grant test was
  not reached.
- **Why BMS wrote nothing, and the fix (2026-12-17).** The donor's BMS does write at every boot: its
  `RestoreUidAndGid` (the function after `AddAppHspBundleName` in libbms, next to `RestoreUidAndGidFromUninstallInfo`)
  calls `MakeFsConfig` (0x4154f4: access, mkdir, real path, open `appid`, as OpenHarmony's) for `/config/hmdfs/` and
  `/config/sharefs/`, with no gate. **foundation could not see configfs.** samgr, foundation and bms_broker run in
  init's system sandbox (mount namespace 4026533978, built by `mksandbox system` from `system-sandbox.json`, which
  binds `/config` rec and private). That sandbox had only the system image's empty `/config` directory. The donor's
  init.cfg mounts configfs in pre-init, before `mksandbox`. But M1 hands off with `mount --rbind $ROOT /` and then
  `chroot $ROOT init`, so init's early mounts land on the chroot tree (`/hmos-root`, where M1 still sees pre-init's
  `nosuid,nodev,noexec` configfs). After init's sandbox code re-enters the namespace (setns), its root is the rbind
  copy, which never got them. storage_daemon.cfg's post-fs mount reached init's view only. Not load order, not a
  param. **Fix:** `prep.d/40-data.sh` mounts configfs on `$R/config` before the handoff, so both trees have it. With
  it, BMS wrote 202 bundle ids at boot, on a test boot through `m2-test.sh` and again on the deployed image.
- **The same handoff issue drops other early init mounts** (pre-init and init jobs, made before the first setns):
  init.sched.cfg's and resource_schedule_service.cfg's cgroup mounts (`/dev/cpuctl`, `/dev/cpuset`, `/dev/blkio`,
  `/dev/workingset`, `/dev/frz`), appspawn's `/dev/pids`, memmgrservice's `/dev/memcg`, `/dev/shm`,
  `/mnt/sandbox/shm`, and init.cfg's pstore. This probably explains why cgroups.sh has to replay init.sched.cfg. The
  general fix is in M1 (make the chroot tree and the rbind copy one, e.g. `mount --make-rshared $ROOT` before the
  rbind, or a real switch_root). Done on 2026-12-18 (gaps.md F1): M1 shares the root, except `/sys`. prep.d no longer mounts configfs.
- **Result (asteroids.img efc8e2a9, deployed 2026-12-17):** prep logs "storage: configfs on /config" and "storage:
  sharefs loaded". storage-check: `/mnt/share/100` is sharefs, 202 ids, bundle dirs owned per app, configfs visible to
  foundation. An app's `/data/storage/el2/share` is now its sharefs dir (owned by the app, 0550, as on HarmonyOS;
  before it was the plain `drwxrws---` dir). Kernel-side share test: a file in `share/com.droi.tong/r/`, owned by
  another app 0660 on ext4, is read by DroiTong's uid through `/mnt/share/100/com.droi.tong/r/` but not on ext4
  directly. Another app's uid and the file's owner are refused through that path, and writes are refused (r/ is
  read-only). The userspace part (a sender app putting the file there through a URI grant) was not driven: no
  automation for two apps. Remount: mounted on the m2-test boot and the deploy boot. health.sh: the three cellular
  "!" lines, plus freezer's "suspend manager not registered (dmesg rotated?)". That registration predates the kernel
  log's start (34 s at 78 s uptime); lowpower_manager's (37.4 s) is present and kstate counts binder events.
  anco-check: the container is up. Previous image 4930a923 kept in `~/harmony-scratch/asteroids-prev/`.
- Rollback: redeploy the previous asteroids.img. Without the module the mount fails as before (ENODEV). Data risk:
  low. It is a view over `/data/service/el2/100/share`, and without OVERRIDE the module doesn't write as anyone
  but the caller.

### Stage 2: sharefs Docs view for ordinary apps (S3)
- Kernel: S3 in sharefs.ko (per-mount override).
- Image: as stage 1.
- Test: needs stage 0, so storage_daemon makes `currentUser/other`. An app with FILE_ACCESS_COMMON_DIR and no
  file_manager gid lists and creates files in `/storage/Users/currentUser/Download`; new files on ext4 are owned
  `20001006:1006` (Docs' owner); the file manager still lists them. Then booted.sh's sharefs bind can go.
  The user's case: a 660 APK in Files > Download (`20001006:1006`, no chmod) opens from Files in DroiTong and
  installs, with no `fileUri catch failed! {"code":13900012}` in hilog. Check also that an app that has the bind but
  no grant can't read it: without a DEC stand-in it can, and the stage must say so.
- Rollback: an S1+S2 module (override options ignored; the Docs mount gets level semantics, so booted.sh must bind
  over it again) or no module. Data risk: medium. Writes from many apps to the user's real Docs, with ownership
  decided by our code. Test first on a scratch lower dir with insmod.

### Stage 2 design (implemented 2026-12-18 as described below, "Stage 2: done"; kept for the reasoning)
Our own code in the kernel's permission path, so it is written down first.

**S3: per-mount override in sharefs.** Today the open code turns override on for the whole build
(`CONFIG_SHAREFS_SUPPORT_OVERRIDE`). Instead:
- `struct sharefs_sb_info` keeps `override` and `override_support_delete` (parsed already). Add a helper,
  `sharefs_is_override(sb) = sbi->override || sbi->override_support_delete`.
- `lookup.c` `sharefs_lookup` and `inode.c` `sharefs_iget` path: on override mounts, skip `fixup_perm_from_level`.
  Copy the lower inode's uid, gid and mode (`fsstack_copy_attr_all`, already used), so Docs keeps its real owners
  (`20001006:1006`, setgid dirs).
- `inode.c` `sharefs_permission`: on override mounts, return `generic_permission()` on the lower inode's attributes for
  the owner and the group, and **allow other callers only if the DEC check allows them** (below); `MAY_EXEC` on
  directories is allowed (traversal, as Docs' `--x` for others already does). Non-override mounts keep today's code.
- `inode.c` create, mkdir, unlink, rmdir, rename (compiled always, not only under `SHAREFS_SUPPORT_WRITE`). On override
  mounts they run with `override_creds` set to the lower parent's owner and group, so new files on ext4 are owned like
  the rest of Docs. unlink, rmdir and rename are refused with `-EPERM` unless `override_support_delete` is set (plain
  `override` adds but doesn't delete). On non-override mounts these entries stay absent, as now.
- About 150 lines in `inode.c`, `lookup.c`, `authentication.c` and `sharefs.h`, as `0003-per-mount-override.patch`.

**DEC stand-in.** The per-grant limit. Without it, S3 lets every app that has the `sharefs/docs` bind (all
FILE_ACCESS_COMMON_DIR apps, about 10 processes after boot on this phone) read and write all of Docs.
- What the donor does: sandbox_manager (`libsandbox_manager_service.z.so`: `/dev/dec`, `dec_permission`,
  `persisted_policy_table`) and appspawn (`libappspawn_sandbox.z.so`, `libappspawn_dec_util.z.so`: `dec-paths`) push
  per-token path policies into a kernel module through ioctls on `/dev/dec`. UPMS turns a URI grant into a
  `SetPolicy` for the grantee's token. The kernel then checks every open under the policed prefixes
  (`/storage/Users/currentUser`, `/storage/External`, ...) against the caller's token (`/dev/access_token_id` is in our
  kernel).
- Plan: (1) find OpenHarmony's DEC driver source and its ioctl ABI. It is not in the 6.6 tree. Look in gitee
  `openharmony/kernel_linux_common_modules` and `openharmony/security_sandbox_manager`'s `dec` client headers;
  then compare the donor's ioctl numbers and struct sizes (disassembly of `libsandbox_manager_service.z.so`'s ioctl
  calls). (2) If an open driver exists, build it as a module the way sharefs is built, loaded by prep.d before the
  handoff. (3) If not, a small stand-in module of our own: a misc device `/dev/dec` that takes the same ioctls
  (set, unset, check, destroy by token) and keeps a per-token prefix table; sharefs's override `permission()` asks it
  (an exported `dec_check(tokenid, path, mask)`), no LSM hook. Until (1) is done, the ABI is unknown and this is a
  design only.
- Without DEC, a narrower interim: S3 with non-owner access read-only (writes and deletes by owner and group only).
  That is still wider than HarmonyOS (any app with the bind reads all of Docs). It would be a registered
  workaround, not the target.

**Tests for review.** (a) insmod on a scratch lower dir: owner, group and other access, create owned by the lower
parent, delete refused without `_support_delete`. (b) On the phone: the 660 APK opens in DroiTong (once the APK-open
stall, section 4, is fixed); an app without a grant can't read Docs (with DEC) or is noted (without). (c) The file
manager still lists, creates and deletes in Docs. **Data risk:** writes into the user's real Docs by many apps under
our ownership rules. Test with a copy first.

### Stage 2: done (2026-12-18, asteroids.img a97ae648)

**DEC ABI** (what dec.ko implements; sources: OpenHarmony `accesscontrol_sandbox_manager`
`services/sandbox_manager/main/cpp/src/mac/mac_adapter.cpp`, `startup_appspawn` `modules/sandbox/sandbox_dec.{c,h}`;
`kernel_linux_common_modules/dec/dec_misc.c` only logs, so it is not usable):
- `/dev/dec`, `ioctl(fd, _IOWR('s', nr, struct dec_policy_info))`, the struct 0x2e0 bytes on arm64: u64 tokenId, u64
  timestamp, 8 x {char *path; u32 pathLen; u32 mode; bool result}, u32 pathNum, s32 userId, u64 reserved[64], bool
  persist. Per-path `result` is written back; sandbox_manager treats 0 as failure.
- Modes: READ 1, WRITE 2, CREATE 4, DELETE 8, RENAME 16, DENY_READ 32, DENY_WRITE 64; deny rules also carry
  DENY_RENAME 0x80, DENY_REMOVE 0x100, DENY_INHERIT 0x200.
- Commands seen in the donor's binaries (request constants in `libsandbox_manager_service.z.so` and
  `libappspawn_sandbox.z.so`, all 0xc2e073nn except one): 1 SET, 2 UNSET, 3 QUERY, 4 CHECK, 5 DESTROY (token +
  timestamp), 7 DEL_BY_USER, 9 DENY, 10 DEL_DENY (sandbox_manager); 1, 8 SET_PREFIX, 12 (ignore-case dirs) (appspawn).
  Not in the open code: 12 (accepted, not enforced) and sandbox_manager's 0x8010730d = `_IOR('s', 13, 16 bytes)`
  (refused; seen once per boot). appspawn on the phone also sends 6 (CONSTRAINT, open code; refused).
- Token ids: appspawn passes the full token (attribute bits such as system-app in the high half, as `current->token`
  holds it), sandbox_manager the 32-bit AccessTokenID UPMS grants to. dec.ko keys rules by the low 32 bits.
- "Mac not enable, default success": sandbox_manager found no `/dev/dec` when it started, and every policy call is a
  no-op returning success. With the node present but not openable it fails instead, so the node must exist and
  belong to sandbox_manager (uid 3076) before sandbox_manager starts: prep.d/40-data.sh makes it (mknod) and
  ueventd-asteroids.config keeps the owner.

**What appspawn and sandbox_manager put there** (`/sys/module/dec/parameters/rules`, root only): appspawn gives each
app read/write on its own `/storage/Users/currentUser/Download/<bundle>` and the permission dec-paths
(READ_WRITE_DOWNLOAD_DIRECTORY: Download, and so on); sandbox_manager's `file_deny_policy.json` puts no-rename/no-remove
rules on the top Docs directories; UPMS grants arrive as SET for the grantee's token and are destroyed when it exits.

**Enforcement**: sharefs patch 0003 on override mounts only (storage_daemon's `currentUser/other`, bound onto
`sharefs/docs/currentUser`, every ordinary app's `/storage/Users`): owner, group and root by the lower mode; other
callers' directory traversal by the mode; any read or write by other callers needs `dec_check(token,
"/storage/Users/currentUser/<path>", mask)`. booted.sh no longer binds ext4 over that view.

**Tests, hands-free** (inputs injected with `uinput`, apps started with `aa`, both under a borrowed native token through
a scratch helper that sets `/dev/access_token_id`, not part of the image):
- Default deny: as Notepad (its uid, groups and token, in its mount namespace) reading
  `/storage/Users/currentUser/Download/F-Droid-660.apk` and the 0644 `F-Droid.apk`, and listing Download: all
  "Permission denied" (before, the 0644 file and the listing were readable).
- DroiTong APK: Files, My phone, Download, F-Droid-660.apk: UPMS SetPolicy for DroiTong's token, sandbox_manager
  `SetPolicyToMac`, DroiTong `transformFile -> pre open file`, `transferApk ret:0`, the Android installer shows F-Droid
  ("No threats found"; cancelled, not installed), the grant destroyed when DroiTong exits.
- Notepad text: a 0660 `share-test.txt` shared from Files to Notepad: read through the grant, copied into Notepad's
  distributedfiles (step 1), saved as an "Attachment note".
- Not covered: creates, deletes and renames through the view (the module is built without SHAREFS_SUPPORT_WRITE);
  grants outside Docs (`/storage/External`, `/mnt/data/fuse`, ...); appspawn's prefix and ignore-case rules.

### Stage 2, write half (2026-12-19, asteroids.img 9249fbc7)

Stage 2 built sharefs without `SHAREFS_SUPPORT_WRITE`, so the Docs view had no create, mkdir, unlink, rmdir or rename:
an app with a DEC grant could read and rewrite files but not make one. The stock browser's downloads failed after the
transfer ("download failed. access deny", chromium error 2): it writes into `Download/com.huawei.hmos.browser`, which
it holds a read-write grant for. Never worked: before stage 2 the plain ext4 bind refused other apps by mode.
Patch 0004 adds those operations on override mounts only (other mounts refuse them, as without the option). The
access decision stays where 0003 put it, and the lower call runs as the lower folder's owner. hmdfs then creates the
file as its own directory inode's owner anyway (`hmdfs_override_file_fsids`), so new files are 20001006:file_manager
0660 like the Files app's. 0004 also takes the negative lookup's lower dentry through `lookup_one_len_unlocked`.
`d_lookup` returned hmdfs's stale dentry of a deleted name, and creating that name again failed with EEXIST.

An hmdfs trait found on the way: around each local create, unlink and rename, hmdfs sets the ext4 parent's in-memory
owner to the caller's fsuid (`hmdfs_override_inode_uid`) and puts it back afterwards. If the operation dirties the
inode, that temporary owner can reach the disk. Root deleting directly on the hmdfs path (`/storage/media/100/...`)
left `Download/com.huawei.hmos.browser` owned by 0 after a reboot. Apps go through sharefs or as their own uid, so this
is a test-tooling hazard: delete as root through the sharefs view (storage-check does) or on ext4, not on hmdfs.

### Stage 3: hmdfs local mode
- Kernel: hmdfs.ko with H1-H7 and `-DCONFIG_HMDFS_FS_PERMISSION`; no ENCRYPTION (no peers).
- Image: as stage 1, plus asteroids for dropping prep.sh's `distributed_file.para` bind (back to the donor's `true`).
- Test, in order: (a) insmod, manual mount on a copy under `/data/local/tmp` with the donor's exact data string, then
  list and write through `device_view/local` and `merge_view`; (b) a boot with the property true: pstore shows
  `MountHmdfs ... EXIT SUCCESS` for account and non_account, `/storage/media/100` is hmdfs's `device_view`, apps get
  `el2/distributedfiles`, no `*_preunlock` sandboxes; Files and the container's O2A binds still see Photo and Docs.
- Rollback: the property back to `false` (prep.sh bind) and the module out. Data risk: medium. hmdfs sets
  `user.hmdfs.perm` and `user.hmdfs_cache` xattrs on the real directories and creates files as `user_data_rw` (1008)
  on the lower fs. After a rollback to plain binds, files made during the hmdfs period are owned 1008, and Docs'
  group (file_manager) may not reach them. The rollback needs a recorded `chown` pass (a script in the repo) over
  `hmdfs/account/files`, or test (a) on a copy only until (b) is settled.

**Copy test (2026-12-18; hmdfs.ko from `common/kernel/hmdfs/build-hmdfs.sh`, loaded by hand, not in any image):** on a
fresh copy of user 100's account tree under /data/local/tmp (the real tree untouched; the real trees were also saved
to /data/asteroids/backup first, `scripts/phone-tools/docs-backup.sh`, restore proven on a scratch tree):
- The donor's exact mount data (`...,merge,no_delete_name=.remote_share`) is refused (EINVAL): **H7 is required**
  before storage_daemon can mount hmdfs.
- Without `no_delete_name` it mounts (`insensitive,merge_enable`). `device_view/local` shows the real files with their
  owners and modes; `merge_view/data/<bundle>` takes each folder's owner from `/config/hmdfs/<bundle>/appid` (20000000
  without it, as sharefs before stage 1: BMS writes both trees at boot, so hmdfs.ko must load before BMS, in prep.d).
- With Notepad's appid there, Notepad's uid writes and reads through `merge_view/data/com.huawei.hmos.notepad`. The
  lower file is owned by the app (20020068:1009, 0640) with an `user.hmdfs.perm` xattr. That new file was the only
  change on the copy: listing and reading re-owned nothing and set no xattr on existing files.
- Stopped there (the user's go is needed for the real tree).

**H7 done (2026-12-18, `common/kernel/hmdfs/0002-no-delete-name.patch`), proven on a copy:** hmdfs.ko parses
`no_delete_name=<name>`, shows it in /proc/mounts, and refuses (EPERM) unlink, rmdir, rename and rename-over of entries
with that name in the local and merge views. On a working copy made from the backup, both trees mounted with the
donor's exact data strings (account with `no_delete_name=.remote_share`, non_account without). As Notepad, removing,
renaming or renaming over `.remote_share` gave "Operation not permitted", while ordinary files could be created,
renamed and deleted. A full walk of both merge views (478 entries) took 0.2 s. The copies' manifests (owner, mode,
size, xattrs) were unchanged afterwards.

**The real conversion, for the user's yes or no.** What changes: asteroids.img loads hmdfs.ko in prep.d before
the handoff, so BMS fills `/config/hmdfs` at boot as it does `/config/sharefs`. The distributed-file property goes back to
the donor's `true`, so storage_daemon mounts hmdfs over `/data/service/el2/100/hmdfs/account` and `non_account` at
`/mnt/hmdfs/100/...` with the donor's options, and prep.d/42-hmdfs-local.sh (A6's binds) is dropped. No conversion
pass runs and nothing is re-owned at mount: the 35 MB account tree and its 27 MB of Docs keep their owners, modes and
xattrs, as the copy showed. From then on, files apps create through hmdfs are owned by the app (uid, group 1009) and
get a `user.hmdfs.perm` xattr; existing files only change when apps write them. Expected time: none beyond a boot.
Not proven until that boot: the cloud view (a third hmdfs mount over `cloud_fuse`, marked no_return by
storage_daemon, so a failure there doesn't stop the others), Docs created through Files on hmdfs (owner and group not
tested), and the account-verification and preunlock paths the property turns back on. If it fails: the user sees an
empty Files and Gallery, and apps may report "App data is being decrypted" (the state before the property was set
false), but the boot completes. Rollback: from M1's shell, put back asteroids.img a97ae648
(~/harmony-scratch/prev-stage2/) and reboot. Files made in the meantime stay usable, because the A6 binds give each
app the same folders. The backup (/data/asteroids/backup, `docs-backup.sh restore` + `verify`, proven on a scratch
tree) is only for damaged data, and it would revert files that existed on 2026-12-18 to that day's contents.

### Stage 3: done (2026-12-18, the user's "Yes, switch"; asteroids.img f4096b0d)
- Image: hmdfs.ko in `/asteroids/modules` (build/asteroids/kmod.sh), loaded by `prep.d/42-hmdfs.sh`; the
  distributed_file.para bind dropped (the donor's `true`). Fallback, logged "FALLBACK": `/data/asteroids/no-hmdfs` or
  a failed insmod binds `distributed_file-off.para` and the A6 binds as before. booted.sh leaves storage_daemon's hmdfs
  bind of Docs at `nosharefs/docs/currentUser` alone (the first deploy, fbdd255d, still bound ext4 over it).
- Before: both trees saved again (`/data/asteroids/backup/hmdfs-100-{account,non_account}-preswitch`, 35 MB and 816 KB,
  manifests), the running image's extent in super hashed (a97ae648) and kept in ~/harmony-scratch/prev-stage2/, and a
  rollback kit on the phone (`/data/asteroids/rollback`: asteroids.img a97ae648, super-head.img, layout.txt,
  write-super.sh). Rehearsed in M1's hold up to the write: super unmapped, every extent as layout.txt, the image's
  hash. Rollback: `sh /data/asteroids/rollback/write-super.sh /data/asteroids/rollback asteroids` from M1's shell
  (also under a running system), then reboot.
- Mounts as on the donor: account at `/mnt/hmdfs/100/account` with `insensitive,merge_enable,...,
  no_delete_name=.remote_share,offline_stash,dentry_cache`, non_account, and the cloud view over `cloud_fuse`
  (`merge_disable`; mounted, empty); `/storage/media/100` = device_view, `/storage/cloud/100` = cloud_merge_view,
  appdata `el2/distributedfiles`, Files' Docs. 202 appids in `/config/hmdfs`. No `*_preunlock` sandboxes, no hmdfs
  kernel errors, no new storage errors in hilog (one QuotaManager `GetFileData` realpath failure, storage statistics,
  not compared with the old image). User 0 is not mounted (gaps.md A8).
- The existing trees: manifest compare after each boot, nothing re-owned and no xattr added; the only changes were
  files apps wrote (Files' thumbnail database, Notepad's new attachment).
- Tests on the real tree, hands-free: see storage.md, "hmdfs local mode". Boot to desktop 39 s on both boots (38.9 s
  on a97ae648).
- One false rollback: on the first deploy, Gallery's grid was black and lookups in the cloud view failed for some
  names. Both were measurement errors: the grid is black on a97ae648 too (rendering, not storage), and the lookups
  ran from M1's shell, outside HarmonyOS's root. cloud_merge_view resolves `real_dst` (`/mnt/hmdfs/100/account`) by
  path in the caller's namespace (`inode_cloud_merge.c`, `cloud_merge_lookup_comrade`), so only names already cached
  resolved. Lookups from inside HarmonyOS's root resolve every entry. The image was rolled back (data verified
  against the manifest), then deployed once more.

### Not planned
Cross-device hmdfs (sockets, TLS, `/sys/fs/hmdfs` cmd protocol, FORBID_OPEN), the cloud view (Huawei account,
cloudfiledaemon's FUSE), sharefs `sniffer`, FBEX encryption.
