# Stage 2 run sheet: asteroids.img with file transfer

Installed since 2026-12-22, 20:38: the candidate b1754840 (last section but one). What follows up to there is 57f29e4f's round.

State of that round: all steps ran on the phone. The USB service of 57f29e4f refused every copy (it took the lock service's
success code for an error), so 8 to 14 passed with the fixed service (from image 9c143627, sha256 066b1855) laid over it
for one boot: copies both ways with equal checksums on both sides, also after the HDI was killed; file transfer came back by itself
12 s after the kill; locked: nothing readable; locked in the middle of 1 GB: that file arrived whole, the next was refused. Step 7 had one finding
(GPU page faults, gaps L26).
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

## The next image: the candidate

Not to be written before all three are true: the graphics test of its Turnip (gaps L26) passed, the user said yes to this write, and the
coordinator said go. If the graphics test fails, the fallback carries the USB fix alone.

| `IMG=` | sha256 | bytes | differs from the installed 57f29e4f in |
|---|---|---|---|
| `candidate` | `b1754840942e0aac92984066cfbc73485634bab3a61b51a342113eb08ca5a459` | 230,187,008 | `system/bin/native_usb_hdi_publisher` (066b1855), `vendor/lib64/passthrough/vulkan.hvgr_v200.so` (009b7be9) |
| `fallback` | `9c143627239d865a903017753cb47361933cb11d8aa40666c657e3727e196e8f` | 230,182,912 | `system/bin/native_usb_hdi_publisher` (066b1855) |

Every S2 call below carries the same `IMG=`. The rollback is 57f29e4f in both cases.

| # | Who | Does | Must be seen |
|---|---|---|---|
| 1 | ME | `S2 pc` (one at a time: the calls share `out/super`) | hashes, sizes, same layout, test files made |
| 2 | ME | `S2 before` | `asteroids_b` = 57f29e4f |
| 3 | ME | `S2 stash` | 57f29e4f on the phone in place of 169cd247; the old copy goes only after the new one's hash is right |
| 4 | ME | `S2 write yes` **the write; the phone reboots** | readback matches, `desktop up` |
| 5 | USER | unlocks once | |
| 6 | ME | `S2 after`; `S2 browser` unless the graphics test already ran on these very files | hashes, both shells, no new health lines; no browser page faults |
| 7 | ME | starts `S2 short`; it says each USER line when it is due | |
| | USER | picks **Transfer files** in the USB notification, once | small copies both ways, same checksums, folder deleted |
| | USER | locks the phone | nothing readable |
| | USER | unlocks it and touches nothing else | file transfer still on, small copies both ways again |
| 8 | USER | picks **Charge only**, or leaves it | |

For the user, before step 4: "The phone restarts once. Afterwards: unlock it, choose Transfer files once, lock it when I say so, unlock it
again. Please don't click the phone in the PC's file manager meanwhile."

If only the copy after the unlock fails: the PC's MTP library resets the USB device when a session is refused, so the refused attempt
while locked can be the reason as well as the lock. Choose file transfer again, lock and unlock without an attempt in between, and `S2 files`.
Way back: `S2 rollback yes`, or `S2 rollback-phone yes` from the copy of step 3.

## Installed: the candidate, 2026-12-22

Written with nobody at the phone (the lock screen has no password; it was opened with a swipe). File transfer was not switched on.

- Write: both shells up before it, rollback copy 57f29e4f hashed on the phone, readback equal, desktop up at 35 s.
- `after`: partition, five files, the running USB service (066b1855) and render_service's mapped Turnip (009b7be9) are the new ones; debug gadget only.
  Health: 124 ok, the same three cellular lines as before the write (no SIM answer in any boot of that day).
- `swapchains.sh` with `fullscreen-heavy.html`: 301 swapchains in one browser process, 0 browser page faults, 741 images freed late, no crash report.
- Play Store, YouTube, Instagram with Reels, Email, Petrelgram, Gallery: open, draw, scroll, same process after Home and back; no crash report. 40 page
  faults of render_service, all at an address ending in 0x1080, at the first container app and at Home after a playing video: gaps L18, there before.
  render_service's imports 49 MB at the end (gaps L6).
- **The serial shell was gone after the boot**, the network shell worked: gaps I13. Started again by hand; no fault of this image.
- "failed to update frequency from PM QoS (-71)", twice at 13.7 s: also in the last boot of 57f29e4f (13.74 s, from pstore). Not the driver's.

Open: `S2 short` (steps 7 and 8 above), with the user.

## How it was tested without the phone

`mtpfiles` and the steps `files`, `kill`, `midlock`, `locked` and `clean` ran in a VM (the PC's kernel, `dummy_hcd` as the cable, uMTP-Responder as the
phone). Our own HDI runs in the QEMU suite of [usb.md](usb.md). The donor's MTP server, the phone's notification, `auto` and both rollbacks have not run.
The stand-in hangs when it is locked in the middle of a copy; with that patched, `midlock` reproduces the phone's false alarm with the old tool,
passes with the corrected one and still fails when nobody locks. `short` passes there from start to end.
