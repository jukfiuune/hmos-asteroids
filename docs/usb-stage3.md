# Stage 3 run sheet: stick, keyboard or mouse, USB-C headset

State 2026-12-22: prepared, not run on the phone. Commands are `scripts/usb-stage3.sh <step>` (S3 below).
**USER** = the person at the phone; **ME** = the agent.

The phone has one port. While an accessory is in it there is no debug link, so a recorder on the phone
(`common/usb/test/accessories.sh`) takes notes, and the user does all accessories in one go. Nothing is installed or written to a partition.

## What each accessory really needs

| | Needed | From the user | Not needed |
|---|---|---|---|
| all | an image with usbguard (57f29e4f or later); phone charged over 30 %, unlocked, screen kept on; a USB-C plug, or a USB-C to USB-A adapter for a USB-A one | plugs and unplugs | a hub |
| stick | FAT32 or exFAT, 50 MB free, **nothing important on it** | opens it in Files, says if it shows up. Separately: a yes or no to the write test (one 20 MB file in a folder of its own, deleted again) | an empty or freshly formatted stick; NTFS is optional and another path (the donor's FUSE program) |
| keyboard **or** mouse | any wired one, or a wireless one with its USB receiver | types a few words in a search field, or moves the pointer and clicks; says if it worked. **No passwords** | both; one proves the path |
| headset | one with **its own USB chip**, or a USB-C to jack adapter with a chip | a yes to sound: plays something at **low volume for 10 seconds**, with the headset off the ears at first; says where the sound came out | a call: calls don't go to USB headsets (gaps I15). Microphone: optional, a short voice recording the user makes and deletes |

A headset or adapter without a chip stays silent (gaps I16). The record says "analog" if the port recognises one, so that is no failure of this stage.
An accessory the user doesn't have is left out and reported as not tested.

## Steps

| # | Who | Does | Must be seen |
|---|---|---|---|
| 1 | USER | says which accessories there are, yes or no to the write test, yes or no to sound | |
| 2 | ME | `S3 before` (reads only) | usbguard in debug mode, both shells; notes which USB service runs |
| 3 | ME | `S3 auto write`, or `S3 auto` without the write test | `recording`, then "unplug the PC's cable and begin" |
| 4 | USER | the block below, at their own pace; no more than 10 minutes with nothing plugged in | |
| 5 | USER | PC's cable back in | |
| 6 | ME | nothing: `S3 auto` finds the link, ends the timer, fetches and judges the record | one line per accessory, `STEP PASSED` |
| 7 | ME | `S3 clean` | nothing left on the phone |

What the user gets to read:

> Unlock the phone and pull out the PC's cable. For each thing: plug it in, do the step, wait for the **buzz**, take it out.
> 1. **Stick**: open Files, look whether it appears. Buzz: the test is done. Eject it in Files if it offers that, then pull it.
> 2. **Keyboard or mouse**: type a few words into a search field, or move the pointer and click. No passwords.
> 3. **Headset**: volume low, headset not on your ears yet, play any sound for 10 seconds.
>
> **One buzz** = noted, take it out. **Three buzzes** = something went wrong, take it out and go on. **No buzz after a minute** = take it out and go on.
> Then put the PC's cable back in. If the phone is without any cable for 10 minutes it restarts by itself: that is the safety net, not a fault.
> Tell me: did the stick show up, did typing or the pointer work, where did the sound come out?

## What is recorded meanwhile

In `/data/asteroids/usb3` on the phone; it survives a reboot.

- **Port**: every change of data role, power role, controller mode, empty or attached, analog accessory.
- **Every USB device**: vendor and product number, class, speed, power, which driver took each interface.
- **Stick**: file system, size, free space, mount options, whether it is on the USB port; with the user's yes, 20 MB written, read back past the
  cache, compared, deleted, with times.
- **Keyboard, mouse**: how many input events came, per device.
- **Headset**: the card's formats and rates, seconds of playback and recording, the rate and format in use.
- **Kernel** lines about USB, disks, HID and sound, at most 2 MB. On the PC afterwards: usbguard's and the USB service's logs, health.

Never recorded: which keys, names of files on the stick, sound, serial numbers.

What it can't see, so the user's words count: whether the stick shows in Files, whether the pointer is visible, whether sound is audible.

## The way back

- The dead-man timer (`usbguard arm`) runs from step 3. While the phone is the host the recorder renews it every minute to 10 minutes. It
  runs out 10 to 11 minutes after the last accessory left, or after the recorder died: debug gadget restored, reboot a minute later.
- PC back in: the recorder sees a configured debug link and ends the timer; `S3 auto` also confirms once a shell answers.
- PC back in and no link: leave the cable in and wait 12 minutes. After that: USER holds the power key.
- `S3 auto` waits an hour. Later, `S3 report` fetches the same record.
- A stick pulled out during the 20 MB write can keep half a test file, in a folder `asteroids-usb-test-<number>`.

## How it was tested without the phone

The recorder ran under the phone's own busybox in a VM: a FAT stick and a keyboard over `dummy_hcd`, a USB sound card emulated by QEMU, with a
simulated Type-C port, usbguard and buzzer. Seen: good stick (one buzz), read-only stick and one pulled out while writing (three buzzes), a
stick mounted a second time, key events counted, real playback on the sound card, the PC coming back, no serial number or file name in any record.
Not tested before the phone: `S3 before` and `auto` (they need the phone's shells), exFAT, HarmonyOS mounting the stick, the buzz itself, the real Type-C port.
