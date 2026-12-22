# HarmonyOS NEXT on the Nothing Phone (3a)

A port of HarmonyOS 7 (Huawei's HarmonyOS NEXT line; donor build: Pura 70 Pro+, 7.0.0.107) to the Nothing Phone (3a)
"asteroids" (A059, Snapdragon 7s Gen 3), on a LineageOS 6.6 kernel. It boots by itself to the HarmonyOS desktop with
Wi-Fi, audio, calls, SMS, mobile data, sensors, vibration, the camera and the lock-screen PIN, and runs Huawei's
Android container.

This is an unofficial hobby port. It is not affiliated with, endorsed by or supported by Huawei, Nothing, Qualcomm or
Google; their names and trademarks are theirs. It comes without any warranty.

This repository holds scripts and patches only. Huawei's firmware, Nothing's firmware and Google's apps are not in
it: you download them yourself, and the scripts check each file against the SHA-256 below and extract what they
need. There are no ready-made images. Two other repositories go with this one:

- [hmos-asteroids-apps](https://github.com/jukfiuune/hmos-asteroids-apps): the on-screen keyboard and the Petrelgram/Harlgram (Telegram) builds.
- [hmos-asteroids-petrelgram](https://github.com/jukfiuune/hmos-asteroids-petrelgram): Petrelgram with this port's changes, which the apps repository builds.

The kernel changes are here (`common/kernel/`, `build/build-kernel.sh`);
[hmos-asteroids-kernel](https://github.com/jukfiuune/hmos-asteroids-kernel) is an old, archived copy of them.

## What works

| | |
|---|---|
| Works | the desktop at 120 Hz, touch, GPU (Vulkan, GLES), Wi-Fi, speakers and microphone, calls (over 2G/3G), SMS, mobile data, auto-rotate, vibration, photos and 1080p video, hardware H.264/HEVC both ways and VP9 decoding, battery, suspend, thermal limits, the PIN, Android apps in Huawei's container |
| Partly | USB file transfer (every copy, kill and lock test passed with this build's USB service laid over the image before; not yet switched on in the installed image; copying again after a lock and unlock, without choosing file transfer again, not tested), Bluetooth (switches on; pairing and audio not tested), location (the engine runs; no fix seen yet), Camera's Pro/Night/Portrait modes |
| **Untested** | **USB sticks, USB keyboards and mice, USB-C headsets** (written, tested on a PC only), a second SIM, MMS, SIM PIN, **emergency calls**; calls, SMS and mobile data on the current images (they worked on earlier ones; there was no SIM in the last tests); real suspend on the current kernel |
| Doesn't work | fingerprint, NFC, VoLTE, FM radio, analog USB-C headsets, and what needs Huawei's own device credentials: AppGallery's encrypted apps, Weather, Petal Maps, Celia's language packs |

Don't make this your only phone: calls need a 2G/3G network, and emergency calls have never been tested.
More detail: [docs/README.md](docs/README.md).

Known open faults: GPU page faults in the compositor when Android apps draw (gaps L18), a Wi-Fi service crash seen once (N10), and
the Android container keeps running in the background because it can't be paused (Q7); all in [docs/gaps.md](docs/gaps.md).

The images tested last on the maintainer's phone are from 2026-12-22 (asteroids.img `b1754840...`). The source is one fix ahead of
them: usbguard also restarts a serial debug shell that was lost before usbguard started. That ran in QEMU only.

## Security

The port is less secure than the Android or HarmonyOS it is made from, and not fit for data you must protect:

- SELinux is permissive, app code signatures are not enforced, and `/data` is not encrypted.
- The default (`dev`) build has a root shell on USB without a password. `ASTEROIDS_FLAVOR=user` leaves it out
  ([docs/tooling.md](docs/tooling.md)), but that build has not run on a phone yet.
- Keys and the PIN are kept in software, not in the secure hardware.
- The phone trusts apps signed under the root certificate the image is built with: yours (step 3).
- What each patch to a security check, a signed app or the Android container's identity does and costs:
  [docs/patches.md](docs/patches.md).

> **Warning.** This replaces Android on your phone and needs an unlocked bootloader. It writes slot b's boot partitions
> (boot, vendor_boot, init_boot, dtbo), super (shared by both slots: Android on slot a stops booting too) and erases
> userdata. It never writes the firmware partitions (xbl, abl, tz, modem) or the ones holding this phone's own data
> (persist, modemst1/2, fsg, fsc, ...). `./port flash android` puts stock Android back. Back up your data and this
> phone's unique partitions first ([docs/flashing.md](docs/flashing.md)).
> You use this at your own risk.

## What you need

- A Nothing Phone (3a) (A059) with the bootloader unlocked, on Nothing OS `Asteroids_C5.0-261023-2146`.
- A **build machine**: x86-64 Linux, about 250 GB free, 16 GB RAM or more. It needs git, curl, unzip, python3,
  clang/lld/llvm, make, bc, flex, bison, cpio, lz4, meson, ninja, pkg-config, Java 17 (for hap-sign-tool),
  and e2fsprogs (debugfs). No root is needed (only `build/unpack-donor.sh --mount`, a convenience, uses sudo).
- A **laptop** on USB to the phone, with python3, `fastboot` and ssh access to the build machine. One machine can be
  both: set `BUILD_HOST=local`.

## 1. Set up

On the laptop:

```bash
git clone https://github.com/jukfiuune/hmos-asteroids harmony && cd harmony
cp port.conf.example port.conf      # BUILD_HOST=user@buildhost (or local), BUILD_ROOT=harmony-build
./port sync                          # copies the repo to BUILD_ROOT/repo on the build machine
```

All builds read the repo from `BUILD_ROOT/repo` (`$HARMONY_BUILD` in the build scripts, default `~/harmony-build`).
Run `./port sync` after every change. The commands in steps 2 to 4 run on the build machine, in
`$HARMONY_BUILD/repo`.

## 2. Get the firmware

| What | File | SHA-256 | Where it goes |
|---|---|---|---|
| HarmonyOS donor: Huawei Pura 70 Pro+ (HBN-AL10) 7.0.0.107, full base OTA (7 050 120 690 bytes) | `update_full_base.zip` from `http://update.dbankcdn.com/download/data/pub_13/HWHOTA_hota_900_9/6e/v3/v8JuxUb2TBejup8P2vgrrQ/full/update_full_base.zip` | `36fbb2d601ddf94a4b6542f5a58ecf5337344c0ad3cdd2090e4e894e771a154b` | argument to `build/unpack-donor.sh` |
| The same release's preload app package | `update_full_preload_HBN-AL10_all_cn_R3.zip` | `cc7156075c89a4cbef411a78be0ee002ca545bda5e2d9e80e585357c518affe0` | argument to `build/unpack-donor.sh` |
| Nothing OS `Asteroids_C5.0-261023-2146`, the logical partitions (from [Nothing Archive](https://github.com/spike0en/nothing_archive)) | `system.img`, `system_ext.img`, `vendor.img`, `odm.img` | in `device/asteroids/android/inputs.sha256` | `$HARMONY_BUILD/android-b/` as `system_b.img`, `system_ext_b.img`, `vendor_b.img`, `odm_b.img` |
| Android container image: Huawei BRE-AL80 full base OTA (for Android apps; step 4 reads it too, unless you leave them out) | `update_full_base.zip` (URL in `common/apps/build-anco-preset.sh`) | `d1703a5985eccaac8ec1e3a067debb50f0fd23a02ee9d94250c3c2f29ec8e795` | `build-anco-preset.sh` downloads it |
| Google apps for the container (optional) | `MindTheGapps-16.0.0-arm64-20261023_034858.zip` | `6929593937cd85541228e4e5db9cbb5455338bf33c75eabf610de632ac155810` | `$HARMONY_BUILD/fw/gapps/dl/` |

Then:

```bash
build/fetch-sources.sh                        # kernel, OpenHarmony SDK and sources, Mesa, tools, at pinned commits
build/unpack-donor.sh ~/update_full_base.zip ~/update_full_preload_HBN-AL10_all_cn_R3.zip
(cd $HARMONY_BUILD/android-b && sha256sum -c $HARMONY_BUILD/repo/device/asteroids/android/inputs.sha256)
device/asteroids/vibrator/extract-firmware.sh # the haptics firmware, from Android's vendor image
```

The builds read the donor's files from the extracted trees (`donor/.../x/`); nothing is mounted and nothing needs
sudo. Every download is checked against its sha256; `FETCH_CACHE=<dir>` makes `fetch-sources.sh` look there first
(by file name), for files their servers no longer have. The OpenHarmony SDK is unpacked in the temporary directory first (3 GB): where
`/tmp` is small, set `TMPDIR=<dir on disk>`.

**One file can't be downloaded any more**: `busybox-static-1.37.0-r31.apk`, as Alpine v3.24 built it (sha256
`965777e0...17bc75`, [build/fetch-cache.txt](build/fetch-cache.txt)). `fetch-sources.sh tools` stops there unless you have
a copy. Alpine's own servers and archives don't have that build any more. The Internet Archive has a capture of Alpine's
URL with these bytes (2026-11-29; it isn't Alpine's, so nothing here downloads from it): save it under that name in
`FETCH_CACHE`, where the sha256 is checked. Any other static arm64 BusyBox 1.37 with Alpine's applets should do: put it at
`$HARMONY_BUILD/tools/busybox/x/bin/busybox.static` before running it, and the check is skipped. That is untested, and
your images' hashes will differ from [build/expected-hashes.txt](build/expected-hashes.txt).

## 3. Make your signing keys

Apps outside Huawei's store are signed with your own root certificate, which the build adds to the phone's trust
store:

```bash
mkdir -p $HARMONY_BUILD/tools/asteroids-signing && cd $HARMONY_BUILD/tools/asteroids-signing
bash $HARMONY_BUILD/repo/common/signing/gen-pki.sh
```

The build puts the `rootCA.cer` this makes into the image and stops if there is none; no certificate comes with the
repository. To use another one, set `ASTEROIDS_ROOT_CA` in `port.conf`. Running `gen-pki.sh` again there replaces the keys:
apps signed with the old ones then need signing again, and the image building again.

The keys stay in that directory, in a keystore with a fixed, public password (`gen-pki.sh`), so the file itself is the
secret. Never publish it. Once the phone runs (step 5), put its UDID in `udid` there:
`./port sh 'chroot /hmos-root /system/bin/bm get --udid'`.

## 4. Build

```bash
build/build-kernel.sh && build/build-ext-modules.sh   # kernel and vendor modules
```

Then, from the laptop:

```bash
./port build boot asteroids android    # boot images (assemble-boot.sh), the asteroids partition, Android's helpers
```

The asteroids partition carries graphics files for the Android container, so its build reads the BRE-AL80 OTA: run
`common/apps/build-anco-preset.sh` on the build machine first. To leave them out, build it there with
`ASTEROIDS_ANCO=0 build/build-asteroids.sh`; Android apps then don't work.

Each piece's details are in [docs/](docs/README.md): [kernel.md](docs/kernel.md), [boot.md](docs/boot.md),
[gpu.md](docs/gpu.md), [framework.md](docs/framework.md), [apps.md](docs/apps.md).

## 5. Install

1. Follow [docs/flashing.md](docs/flashing.md): `./port flash make-super`, `./port flash port --dry-run`, then with the
   phone in the bootloader `./port flash port --confirm-flash-the-phone`. It writes boot_b, vendor_boot_b,
   init_boot_b, dtbo_b and super, erases userdata, sets slot b active and reboots.
2. Later updates go on from the running port: `./port deploy <part>...` writes only the parts that changed.
3. The phone reboots into HarmonyOS's setup wizard. `fastboot erase userdata` resets it to a factory state.
4. Optional, for Android apps: `common/apps/build-anco-preset.sh`, `common/apps/build-anco-gapps.sh` and
   `common/apps/sign-droitong.sh <decrypted DroiTong HAP>` on the build machine, then `./port anco-stage` from the
   laptop (the three `common/apps/stage-*.sh` and one reboot; again after every userdata wipe), and DroiTong's
   agreement accepted once on the phone ([docs/anco.md](docs/anco.md)).

To go back to Android, follow [docs/flashing.md](docs/flashing.md), "Go back to Android" (`./port flash android`).

## Known gaps

The port is rebuilt from these steps, but not every step has run on a clean machine:

- `build/build-asteroids.sh` makes everything it reads from the repo, the fetched sources and the donor and Android
  images; two clean builds give the same `asteroids.img`. Run
  `platform/qcom/android/build-android-helpers.sh` after it.
- `build/expected-hashes.txt` is behind the sources (last updated 2026-12-20), so `./port check` reports differing images. boot.img also
  depends on your own kernel signing key, and asteroids.img on your root certificate: they never match the listed ones.
- Step 5.2 (writing all of super from M1 on a phone that still has Android in super) is the documented path but
  hasn't run from scratch.
- DroiTong (Huawei's Android app front end) isn't in this repository: you supply your own copy, as a decrypted HAP
  (`common/apps/sign-droitong.sh`), and nothing here makes one. Every image builds without it, and HarmonyOS runs without
  it. Android apps don't: `./port anco-stage` stops when it is missing, `scripts/health.sh` reports it, and the container never starts.
- `./port sync` copies the working tree, uncommitted files included (it lists them).

## Layout

| Directory | Contents |
|---|---|
| `common/` | HarmonyOS on non-Huawei hardware: M1 init and super tools, boot scripts and services, framework fixes, signing |
| `platform/qcom/` | Snapdragon: GPU (Turnip, Zink), display, the Android bridge (audio, Bluetooth, sensors), modem, GNSS, Wi-Fi, media |
| `device/asteroids/` | this phone: device facts, display, power, vibration, camera, Wi-Fi, checksums of the Android inputs |
| `donor/pura70proplus-7.0.0.107/` | the donor build: byte patches, service lists, image checksums |
| `build/` | image builds, source fetching, donor unpacking |
| `scripts/` | laptop tools: `./port`, the USB shell, flashing, diagnostics |
| `docs/` | one file per subsystem |
| `history/` | early milestones' scripts and experiments |

## Licence

Apache-2.0 ([LICENSE](LICENSE)). The kernel changes are GPL-2.0. Third-party parts and their licences:
[THIRD-PARTY.md](THIRD-PARTY.md).
