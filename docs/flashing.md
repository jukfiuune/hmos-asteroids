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
| boot.img | `62a05b50bc0c810c9ccb265d4c17bf010b2d7c1a608873462fd183b198c2628c` (CONFIG_FANOTIFY, gaps A10; not yet flashed: the phone runs 7e423689, kept in ~/harmony-build/m2/keep/pre-fanotify/) |
| vendor_boot.img | `fe62bd46f2c821a4b403fac1a3809e142e4a9272c9ccde6a6e4fafe13635b4e0` (every module rebuilt for CONFIG_FANOTIFY, gaps A10; not yet flashed. Before it e70497e4: kstate.ko with MODULE_VERSION, df22f4a; the phone's vendor_boot_b is still the older 17a76b27, and prep.d/15-kstate.sh loads asteroids' kstate over it) |
| init_boot.img | `5d4a5c0ef60b7b2245c83f6b1bcff9d5cc1f042c09eed4e760ddc55ba2e41230` (M1 shares the root at the handoff; deployed 2026-12-18. Previous 1778e7f5) |
| dtbo.img | `ccce2522e0f344aeb1de44b6398c383453316c44084ef9ff277feed4ca7ca466` |
| asteroids.img | `3122c746b868eeb4d410b0dbc237daad3f18d079e14f37de51456f001cac5071` (deployed 2026-12-20: Huawei customisation the stock way, devmodel/vendorcountry in the command line, the region layer with the default theme, the region apps kept out (gaps A9, A11); previous 9249fbc7 kept in ~/harmony-scratch/asteroids-prev/. Before that 9249fbc7a0124c48fa18ad8c6a59df21201bc5cde35f9c30896cf7f14ab58a8e, deployed 2026-12-19: sharefs patch 0004, writes through the apps' Docs view (browser downloads land in Download/<bundle>; gaps A7); previous 124c5639 (HEAD at a250ef1) kept in ~/harmony-build/m2/keep/. Before that 62c89207, deployed 2026-12-19: UBWC screen buffers (gaps L15: allocator, Turnip import, composer modifier, capture_scanout GPU readback; off-switch /data/asteroids/no-ubwc), on top of acae41da: SocPerf's ext boosts and power-mode limits moved to this SoC (gaps R1; the donor's normal-mode limit no longer caps gold and prime at screen-on), on top of 67bf2b14's particle backend (gaps L14), 332d7f6d's Turnip shader cache, non-blocking composer direct scanout, ec1fddab's volume bar, thermal, hmdfs local mode; needs init_boot 5d4a5c0e or later. Previous acae41da, 67bf2b14, 40f32cc7, 332d7f6d, 834c616d, ec1fddab, 728af6df, f4096b0d in ~/harmony-scratch/asteroids-prev/; a97ae648 also on the phone as /data/asteroids/rollback) |
| android.img | `e6f2ec3032945e92e05eac738be9969227ceef6a29d33ea6519a89491a277212` |
| super.img (sparse) | `c81a2977e99883860766758ed81bf9e39cac9bf936e74ce955159dc65d0680db` (made with the previous asteroids.img, b65cf94d; not remade since) |

The kernel carries the one-way binder sender pid (`common/kernel/binder-oneway-pid.py`, applied by
`build/fetch-sources.sh`, so it is in every reproducible build) and boots with `arm64.nopauth`
(`build/assemble-boot.sh`).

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
