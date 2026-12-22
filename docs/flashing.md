# Flashing the port

What a flash changes: slot b's boot chain (boot_b, vendor_boot_b, init_boot_b, dtbo_b), super and userdata. super is
shared by both slots, so Android on slot a stops booting as well; userdata is erased, so everything on the phone is
lost. Nothing else is written: not the firmware (xbl, abl, tz, modem, ...: a bad one can hard-brick the phone), not
the partitions that hold this phone's own data (below), not slot a's boot chain, recovery or vbmeta.
`scripts/flash.py` (`./port flash`) refuses any other partition.

All commands run on the machine the phone is plugged into, in the repo, with the build tree local
(`port.conf`: `BUILD_HOST=local`, `BUILD_ROOT=harmony-build`).

## Before you start

**1. This phone's unique partitions.** These hold data made for this unit at the factory or on first setup. No
firmware download restores them, and losing modemst/fsg or persist can leave the phone without IMEI, mobile network,
calibrated sensors or Widevine/attestation keys for good.

| Partition | LUN | Size | Why it is unique |
|---|---|---|---|
| modemst1, modemst2 | sdf | 4 MiB each | the modem's live EFS: IMEI, NV items, RF calibration (the modem rewrites them as it runs) |
| fsg | sdf | 4 MiB | the factory golden copy of the EFS the modem restores from |
| fsc | sdf | 128 KiB | the EFS cookie that tells the modem when to restore from fsg |
| persist | sda | 32 MiB | sensor calibration and registry, Wi-Fi/BT data, DRM/attestation provisioning (mounted read-only by the port) |
| vm-persist | sde | 120 MiB | the trusted VM's own persistent store (keys kept by the protected VM) |
| devinfo | sde | 4 KiB | bootloader state: unlock and tamper flags, the unit's settings ABL keeps |
| frp, keystore, misc | sda | 512 KiB, 512 KiB, 1 MiB | factory-reset protection, keystore blobs, bootloader messages: small, per-unit, cheap to keep |
| ssd, secdata, storsec, uefivarstore, spunvm, connsec, tzsc | sda/sde | 8 KiB to 32 MiB | TrustZone and secure-processor state: RPMB key provisioning, UEFI variables, Strongbox NVM, secure-channel data |
| binfo, nt_reserve1, nt_reserve2 | sde | 16 KiB, 64 MiB each | Nothing's own partitions; what they hold isn't documented, so treat them as factory data |
| cdt, ddr | sdd | small | the board's configuration table and DDR training data (ddr is retrained if lost; cdt is not) |
| qweslicstore_a/_b, apdp, apdpb | sde/sdb/sdc | small | Qualcomm feature licences and the debug policy, issued per unit |
| each LUN's GPT | sda-sdf | 44 KiB each | the partition table (stock; earlier copies of LUN 0's and LUN 4's are in the backup) |

Not unique: everything with an _a/_b suffix (firmware, boot chain: in the stock download), super, userdata, metadata,
rawdump, and the logs (logfs, nt_log, nt_kmsg, nt_uefi; `dump-unique.sh` keeps them anyway, for diagnosis).

**What is backed up** (2026-12-16): `~/harmony-secrets/phone-backup/` (mode 700, sha256 in its `SHA256SUMS`; the
original stays in the reference tree's `phone-backup/`): `efs-backup/{modemst1,modemst2,fsg}.img` (4 MiB each, data
in the first 2.5 MiB) and `fsc.img` (128 KiB, all zero, which is normal for fsc), dumped 2026-11-13; LUN 0's and LUN 4's
GPT (`m1/`, and the reference tree's `m1/gpt/`). **Not backed up: persist, vm-persist, devinfo and every other row
above.**

**How to take the rest.** Pick one, and do it before you flash, or as the very first thing after the first boot:

- *Before flashing, if Android has root* (KernelSU or Magisk; Developer options, USB debugging on): for each partition,

  ```bash
  mkdir -p -m 700 ~/harmony-secrets/phone-backup/unique-android && cd ~/harmony-secrets/phone-backup/unique-android
  for n in modemst1 modemst2 fsg fsc persist vm-persist devinfo frp keystore misc ssd secdata storsec uefivarstore spunvm connsec tzsc binfo cdt ddr apdp apdpb qweslicstore_a qweslicstore_b nt_reserve1 nt_reserve2; do adb exec-out su -c "dd if=/dev/block/by-name/$n bs=1M 2>/dev/null" > $n.img; done
  sha256sum *.img > SHA256SUMS && ls -l
  ```

  It worked if every file's size matches the table and none is empty. `adb` has to be allowed on the phone first.

- *Without root on Android*: flash the port (below) and run `scripts/dump-unique.sh` straight after the first boot,
  before anything else. The flash itself writes none of these partitions, so they are the same then as now. The port's
  only writer among them is rmtfs, which serves modemst1/modemst2 to the modem as Android's rmt_storage does; the
  2026-11-13 EFS backup covers that.

  ```bash
  ./port sh 'uname -a'          # M1's root shell answers over USB
  scripts/dump-unique.sh        # -> ~/harmony-secrets/phone-backup/unique-<date>/
  ```

  It worked if it prints about 40 files and no "not dumped" line. Copy the folder off this machine.

Never put these files in a git repository or `./port backup`.

**2. Your data.** userdata is erased. Copy off photos, 2FA seeds, chats first.

**3. Battery and cable.** Charge to at least 50 %. Use a USB-C data cable straight into the computer (no hub). Check
`fastboot --version` works and that `fastboot devices` lists the phone once it is in the bootloader (Vol- and Power
held while it starts; or `adb reboot bootloader` from Android).

**4. The build.** On this machine:

```bash
./port build boot asteroids android   # the boot images, asteroids.img, android.img
./port check                           # host-side checks; must end with no failures
./port flash make-super                # super.img (9.4 GB sparse) from the donor's images, asteroids.img, android.img
```

The images a build of this commit gives (`build/expected-hashes.txt`; boot.img's depends on the builder's kernel
signing key, `~/.local/share/hmos-asteroids/kernel_signing_key.pem`; super.img is reproducible from these):

| Image | sha256 |
|---|---|
| boot.img | `04684163e79247bfa9c6f37eb5027dada0bb1938d7b731dd33fe5dbcf92cf356` (CONFIG_FANOTIFY and CONFIG_FHANDLE, gaps A10; flashed 2026-12-20. Previous 62a05b50 (FANOTIFY only, flashed the same night) and 7e423689 (before A10) in ~/harmony-build/m2/keep/{fanotify-set,pre-fanotify}/) |
| vendor_boot.img | `fe62bd46f2c821a4b403fac1a3809e142e4a9272c9ccde6a6e4fafe13635b4e0` (every module rebuilt for CONFIG_FANOTIFY, gaps A10; flashed 2026-12-20. Previous on the phone 17a76b27, in ~/harmony-build/m2/keep/pre-fanotify/; e70497e4 was the repo's image before) |
| init_boot.img | `5d4a5c0ef60b7b2245c83f6b1bcff9d5cc1f042c09eed4e760ddc55ba2e41230` (M1 shares the root at the handoff; deployed 2026-12-18. Previous 1778e7f5) |
| dtbo.img | `ccce2522e0f344aeb1de44b6398c383453316c44084ef9ff277feed4ca7ca466` |
| asteroids.img | `1f07d52349e1e8022b11ca2c3e6ff277e275fdc26b5f158ba72095f5f243121d` (deployed 2026-12-20: the file indexer file_monitor_service, and hmdfs, sharefs, dec and kstate built for the CONFIG_FANOTIFY kernel; needs boot 04684163 (or 62a05b50) and vendor_boot fe62bd46: on an older kernel those modules refuse to load. Previous 3122c746 (customisation, gaps A9, A11) in ~/harmony-scratch/asteroids-prev/; before it 9249fbc7) |
| android.img | `e6f2ec3032945e92e05eac738be9969227ceef6a29d33ea6519a89491a277212` |
| super.img (sparse) | `c81a2977e99883860766758ed81bf9e39cac9bf936e74ce955159dc65d0680db` (made with the previous asteroids.img, b65cf94d; not remade since) |

The kernel carries the one-way binder sender pid (`common/kernel/binder-oneway-pid.py`, applied by
`build/fetch-sources.sh`, so it is in every reproducible build) and has a 48-bit user address space
(`common/kernel/harmony.config`; until 2026-12-20 it booted with `arm64.nopauth` instead, gaps.md P5).

**5. The stock set, to come back** (once; 5 GB): see "Go back to Android" below. Do it now, so you are not without it
if the port doesn't boot.

## Flash

```bash
./port flash port --dry-run
```

It checks every image against the hashes above and prints the commands. It worked if it ends with "Dry run: every
image is present and matches; nothing was sent to a phone." Then put the phone in the bootloader and:

```bash
./port flash port --confirm-flash-the-phone
```

It checks there is exactly one phone, in the bootloader (not fastbootd), unlocked, then runs:

```
fastboot flash boot_b        src/out/images-m1/boot.img
fastboot flash vendor_boot_b src/out/images-m1/vendor_boot.img
fastboot flash init_boot_b   src/out/images-m1/init_boot.img
fastboot flash dtbo_b        src/out/images-m1/dtbo.img
fastboot flash super         flash/super.img
fastboot erase userdata
fastboot --set-active=b
fastboot reboot
```

It worked if every line ends `OKAY` and the script returns without an error. super is written from the bootloader as
one sparse image, under ABL's 14 GiB limit (below); done on 2026-12-16 it took 13 sparse chunks and 210 s, and M1
mounted all six of the donor's partitions. If the phone doesn't come up, read ABL's log (docs/boot.md, `nt_uefi`),
go back to Android (below) if needed, and report what you saw.

## First boot

M1 (the port's first-stage init) formats the blank userdata as ext4, maps super, assembles `/hmos-root` and hands
over to HarmonyOS's init, which shows the setup wizard. The first boot takes a few minutes.

```bash
./port sh 'uname -a'                    # M1's USB network shell: it worked if a Linux 6.6 line comes back
./port log                              # the hmos-* kernel log lines: M1's steps, then the helpers
```

Then, before anything else, `scripts/dump-unique.sh` if the unique partitions weren't taken from Android (above).
After that the desktop or setup wizard on the screen means it worked. `./port reboot` reboots and waits for the
desktop.

To stop at `root ready` instead of handing over (to look at a root HarmonyOS's init chokes on), create
`/data/asteroids/hold` (`./port sh 'touch /data/asteroids/hold'`) and reboot; `./port sh 'touch /tmp/m1-go'` then
hands over. `/data/asteroids/blackbox` (a directory) makes M1 write the kernel log, processes and mounts there every
2 seconds. `scripts/m0sh.py` is the same shell over the serial gadget when USB networking is down.

Later updates don't need the bootloader: `./port build <part>` and `./port deploy <part>...` write only what changed
(super's partitions in place, checked against layout.txt; boot, init_boot and vendor_boot into their _b partitions).

## Go back to Android

Nothing OS `Asteroids_C5.0-261023-2146`, the build the port's Android pieces come from, from Nothing Archive
(github.com/spike0en/nothing_archive, release `Asteroids_C5.0-261023-2146`). Once:

```bash
mkdir -p ~/harmony-build/restore-android/dl && cd ~/harmony-build/restore-android/dl
gh release download Asteroids_C5.0-261023-2146 -R spike0en/nothing_archive
gh api repos/spike0en/nothing_archive/releases/tags/Asteroids_C5.0-261023-2146 --jq '.assets[] | (.digest|sub("sha256:";""))+"  "+.name' | sha256sum -c
cd - && ./port flash android-prep
```

It worked if every file is `OK` and android-prep ends `ok: images/ and super_empty.img`. android-prep unpacks the
boot chain and the seven logical images, checks each against the release's hash file, and makes super_empty.img
(stock super's geometry with empty logical partitions). system, system_ext, vendor and odm also match
`device/asteroids/android/inputs.sha256`, the slot b images the port's Android helpers were cut from.

```bash
./port flash android --dry-run          # add --ksu for KernelSU's init_boot (root) instead of the stock one
./port flash android --confirm-flash-the-phone
```

From the bootloader it writes the stock boot_b, vendor_boot_b, init_boot_b and dtbo_b, sets slot b active and
reboots into fastbootd (the stock recovery, which the port never wrote); there it wipes super's metadata, writes
system, system_ext, product, vendor, odm, system_dlkm and vendor_dlkm, erases userdata and metadata, and reboots
into Android's setup. It worked when Android's setup wizard shows. Slot a stays as the port left it (no logical
partitions in super): stay on slot b.

Nothing Archive's `flash_all.sh` (github.com/spike0en/nothing_flasher, branch asteroids) is **not** used: it writes
every firmware partition (xbl, abl, tz, modem, ...) to the inactive slot and then switches to it, which the port
never needs and this guide never does.

## Things the bootloader and fastbootd do

- **The bootloader (ABL) silently drops every part of a sparse image past 14 GiB** and reports OKAY. super (9.66 GB)
  is under that; userdata isn't, so never flash a userdata image from the bootloader (erasing is fine).
- **fastbootd** (Android's userspace fastboot, in the stock recovery) writes large sparse images correctly, but it only
  opens partitions its SELinux policy allows: `userdata` and `metadata` yes; a new partition, `persist` or `rawdump` no.
  It needs the stock boot chain on the slot (boot, vendor_boot, recovery).
- **Reaching the bootloader from the port**: M1's busybox can't reboot into the bootloader. Hold Vol- and Power (a
  hard reset: it clears pstore). `reboot -f` from M1's shell is a warm reboot back into M1.
- From M1's root shell boot_b and init_boot_b can be written in place (`./port deploy boot init_boot vendor_boot`
  does this: by PARTNAME, `dd ... conv=fsync`), and super's partitions too (`./port deploy <part>`).
- The partition table is stock (the 64 GiB userdata split was undone).

## Flash log

- 2026-12-20, gaps P5 experiment B (approved by the user for this one image and its rollback): boot_b written from M1's
  shell (`dd`, read back) with `04684163` repacked by `unpack_bootimg`/`mkbootimg` with the cmdline `loop.max_part=0`
  (`arm64.nopauth` removed; the repack with the original cmdline gives `04684163` exactly, the test image `2213fba9`
  differs in 29 header bytes, offsets 45-73). Booted normally (desktop 33 s), PAC on; rolled back to `04684163` (read
  back, desktop 37 s, health 90 ok, storage-check clean). Both images: `~/harmony-build/m2/keep/p5-pac-on/`. Only
  the first 12918784 bytes of boot_b are compared: the rest of the 96 MiB partition holds 1.3 MB of an older image.
- 2026-12-20, gaps P5 fix (approved by the user): first `2213fba9` on boot_b again (Petrelgram crash evidence), then the
  48-bit set written from M1's shell, each image pushed and hash-checked on the phone before its write, each read back:
  asteroids_b `40260e63` (write-super.sh), boot_b `936ab89d`, vendor_boot_b `45baf818`. A first `./port deploy` was cut
  by the USB link dropping during the asteroids push (host port 1-11 failed; nothing had been written). Boots to the
  desktop in 34 s. Previous set (boot `04684163`, vendor_boot `fe62bd46`, asteroids `1f07d523`, checked against the
  phone's read-back): `~/harmony-build/m2/keep/pre-va48/`; the new set: `m2/keep/va48/`. Rollback is the whole previous
  set together (modules only load on their own kernel).
- 2026-12-21, gaps D1-D7 (approved by the user for the night, through the coordinating session): no hands-free way back
  to fastboot exists for a kernel that dies before M1 (boot_b's successful bit stops ABL's retries, slot a is dead, the
  bit was not touched: a GPT write), so the Image was booted on QEMU first (`scripts/kernel-qemu-smoke.sh`) and a PC
  loop watched `fastboot devices` during each first boot. Written from M1's shell, each read back: asteroids_b
  `38187d1c`, vendor_boot_b `217d7898`, boot_b `f969783e` (desktop 33.5 s); asteroids_b `6da66d17`, `b088ade9`, `844b1b6b`
  (stages 3-4); boot_b `22ac9e74` (0003, desktop 39 s). Previous set: `~/harmony-build/m2/keep/pre-hyperhold/`; final:
  `m2/keep/hyperhold-final/`.
- 2026-12-21, gaps D7 and P10-P12 (the same night's approval, through the coordinating session): Image booted on QEMU
  first (the exact boot.img kernel, 38 checks), 349 modules checked against Module.symvers (0 CRC/vermagic mismatches),
  the fastboot watch loop running. `./port deploy boot vendor_boot asteroids` from a worktree at 981e627, each read
  back: boot_b `2621a737`, vendor_boot_b `1ab80471`, asteroids_b `d55d7c10` (desktop 35 s). Previous set:
  `m2/keep/pre-d7/`; final: `m2/keep/d7-final/`.
- 2026-12-22, gaps L18, LRZ flush test (approved by the user, through the coordinating session): vendor_boot_b alone, from M1's
  shell, read back: `35371caf`, which is `1ab80471` with msm_kgsl.ko swapped (a repack with the original module gives
  `1ab80471` exactly; both modules loaded in QEMU on this kernel first). Desktop 34.5 s. No fewer faults (display.md), so rolled
  back to `1ab80471`: desktop 33.7 s, boot_b, vendor_boot_b, init_boot_b and dtbo_b whole-partition hashes as before the test.
- 2026-12-22, gaps Q16 (approved through the coordinating session): boot_b alone, `bb45225d` (the kernel of `2621a737` plus
  `common/kernel/freezer-killed-tasks.patch`; no exported symbol's CRC moves, so the modules stay), QEMU first, `./port deploy`'s
  code from M1's shell, read back. Desktop 36 s, health.sh without new lines. Stays installed. The image is in
  `~/harmony-scratch/q16/`, the previous whole partition (`8d715b39`) with its fastboot command in `rollback/` there.
