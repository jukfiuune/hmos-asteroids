# Stage 2 run sheet: asteroids.img with file transfer

State 2026-12-22: all steps ran on the phone. The image installed is 57f29e4f; its USB service refused every copy (it took the lock service's
success code for an error), so 8 to 14 passed with the fixed service (from image 9c143627, sha256 066b1855) laid over it
for one boot: copies both ways with equal checksums on both sides, also after the HDI was killed; file transfer came back by itself
12 s after the kill; locked: nothing readable; locked in the middle of 1 GB: that file arrived whole, the next was refused. Step 7 had one finding
(GPU page faults, gaps L26). A reboot brings the refusing service back until 9c143627 or later is written.
Not checked: copying again after an unlock without choosing file transfer anew.
The write needed the user's yes. Commands are
`scripts/usb-stage2.sh <step>` (S2 below), run from the USB branch's worktree on the PC the phone is plugged into. Each ends
with `STEP PASSED` or `STEP FAILED`; on a failure stop there and report, unless this sheet says otherwise.
**USER** = the person at the phone; **ME** = the agent running the steps.

## The images

| | sha256 | bytes |
|---|---|---|
| new | `57f29e4ff4c3caf9332b2e27ce0fafc0b791ad77940303d119148282c6d8adb2` | 230,182,912 |
| rollback (installed now) | `169cd2478992be0b17723820232131c9e2c1e1a985dca79197786d0b9b88500b` | 229,605,376 |

The partition is 268,435,456 bytes. Only `asteroids_b` changes, and the metadata is rewritten with the same content. Boot, kernel,
Android and firmware partitions are not touched.

## What could go wrong, and the way back

- **HarmonyOS doesn't start, debug shell answers** (it comes up before HarmonyOS): `S2 rollback yes`. In a boot loop first
  `scripts/rescue-hold.sh`, then `S2 rollback-phone yes`; it works over the serial shell too, from the copy `S2 stash` left on the phone.
- **Only USB misbehaves**: `scripts/usb-stage.sh sh "touch /data/asteroids/no-usbguard"` and a reboot: M1's debug gadget as before, no file transfer.
- **The debug link is gone after file transfer was chosen**: wait 11 minutes. The timer from `S2 arm` restores the debug gadget
  after 10 and reboots a minute later; a reboot always starts with the debug gadget only. After that: USER holds the power key.
- **No shell in any boot**: only then the bootloader, which is not part of this sheet: stop and ask.

## Keeping the PC out of the user's files

- Nothing is offered until the USER picks file transfer, and nothing while the phone is locked.
- KDE does not open an MTP device by itself. It does when somebody clicks it (Dolphin's side bar, "Open" in the plug-in notice), and
  then reads the whole top level. So **USER: don't click the phone in the file manager, and close the notice** until step 9.
  The steps refuse to start while KDE's MTP service runs. gvfs isn't installed. udev's `mtp-probe` reads the USB descriptors only.
- The test program (`common/usb/test/mtpfiles.c`) makes its own folder `asteroids-usb-test-<number>`, uses the number the phone
  gives it and lists only that folder. On the phone only folders of that name are looked for. No other name reaches a log.
- After the test: choose "charging only", or unplug.

## Steps

| # | Who | Does | Must be seen |
|---|---|---|---|
| 0 | ME | `S2 pc` (no phone) | both hashes, sizes, same layout; done once on 2026-12-22, repeated just before |
| 1 | USER | phone on the cable, unlocked once since its last boot; says yes to the write | |
| 2 | ME | `S2 before` (reads only) | `asteroids_b` = 169cd247, layout as expected, over 5 GB free; health kept to compare with |
| 3 | ME | `S2 stash` (230 MB on /data) | the old image on the phone, hash checked |
| 4 | ME | `S2 write yes` **the write; the phone reboots** | `asteroids_b: matches asteroids.img` (readback), then `desktop up` |
| 5 | USER | unlocks the phone once it is up; says whether the lock screen, home screen and Wi-Fi look normal | |
| 6 | ME | `S2 after` | partition 57f29e4f, usbguard cd2708dc, the three GPU files, both shells, no file transfer offered, no new health lines |
| 7 | USER, then ME | USER: unlocked, screen kept on, hands off. ME: `S2 browser` | the browser runs on the new libraries, passes 230 swapchains (it died at 186 and 188), no new crash report |
| | USER | closes the test page's tab ("L25 test") | |
| 8 | ME | `S2 arm` | `ok` |
| | USER | pulls down the notifications, opens the USB entry, picks **file transfer**; says what the entry looked like | the PC announces the phone; its notice is closed, not clicked |
| | ME | `S2 confirm` (within 10 minutes of `arm`) | a shell answers, `mode=mtp` |
| 9 | ME | `S2 files`; phone unlocked | 0 bytes, 18 bytes, 1,000,003 bytes, 300 MB and `тест ß 日本 é.txt` to the phone and back; checksums on the PC and on the phone; folder deleted again. An emoji name is tried apart: noted, not a stop |
| | USER | optional: opens Files during it and sees the folder come and go | |
| 10 | ME | `S2 kill` (1 GB copy, HDI killed at 20 %) | the PC's copy ends with an error, a debug shell answers, HarmonyOS starts the HDI again |
| | USER, then ME | USER picks file transfer again if it went off. ME: `S2 files` | copying works again |
| 11 | USER, then ME | USER locks the phone. ME: `S2 locked` | no storage, no names, no folder can be made; "denied" in the phone's log |
| | USER | unlocks | |
| 12 | ME, USER | ME: `S2 midlock`; **USER locks the phone when ME says so** (the 1 GB copy is running) | the running file finishes, the next is refused |
| 13 | USER | unlocks, picks "charging only" | |
| 14 | ME | `S2 clean`, `scripts/usb-stage.sh link`, `scripts/health.sh` | no test folder left, both shells, health as in step 6 |
| 15 | USER | decides: keep the image, or `S2 rollback yes` | kept: ME removes `/data/asteroids-rollback` and reports the hash for acceptance |

Steps 4, 8, 10 and 13 make the phone leave the USB bus for a few seconds. `scripts/usb-stage.sh link` repairs the PC's side of
the network shell; if `harmony_net.sh` keeps the interface, the serial shell carries the rest. Steps 6, 7 and parts of 2, 3, 4 need the network shell.
Not in this stage: PTP, sticks, keyboards, headsets (stage 3), sound, and Windows or macOS as the PC.

## How it was tested without the phone

`mtpfiles` and the steps `files`, `kill`, `midlock`, `locked` and `clean` ran in a VM (the PC's kernel, `dummy_hcd` as the cable, uMTP-Responder as the
phone). Our own HDI runs in the QEMU suite of [usb.md](usb.md). The donor's MTP server, the phone's notification, `auto` and both rollbacks have not run.
The stand-in itself hangs when it is locked in the middle of a copy, so `midlock` was only seen up to there; without the lock it completes.
