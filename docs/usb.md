# USB: file transfer, sticks, keyboards, headsets, and the debug link

State (2026-12-22): stages 0 and 1 below passed on the phone: usbguard alone, from RAM, with file transfer added and removed, its
worker killed, and the dead-man reboot; the network shell was away 2.0 to 2.8 s per change, 25.5 s for the reboot. Stage 2 passed too: HarmonyOS's own
file transfer, the lock-screen gate and the HDI killed mid-copy ([usb-stage2.md](usb-stage2.md)). Host mode and audio have only been tested on the PC. `common/usb/`; gaps I7, I10-I17.

## Who owns the port

M1 (`common/m1/init`) binds one configfs gadget, `m1`, before HarmonyOS starts: a serial shell (ACM) and a network
shell (NCM, `m1link`). `./port` and every recovery without a button press depend on it. The controller is one dwc3
(`a600000.ssusb`), either device or host; the ADSP's Type-C firmware decides, through `ucsi_qti_glink`. So:

- **To a PC** the phone is always the debug gadget, with file transfer as an *addition* to it.
- **With a stick, keyboard or headset in the port there is no debug link over the cable** (one controller, one role). It
  comes back with the next PC. While in host mode the phone is reachable over Wi-Fi only if something was set up there.

## usbguard: how the debug link survives

`common/usb/usbguard.c` (`/asteroids/bin/usbguard`, started from a copy in `/run` by `prep.d/55-usb.sh`) is the only program that
changes the gadget. It lives in M1's world, outside HarmonyOS. Rules:

1. The debug functions are never unlinked to make room for file transfer. (The one exception is rule 6.)
2. File transfer exists only while the HDI keeps its connection to usbguard. If the HDI dies, it goes.
3. After every change the PC must configure the gadget within 10 s and the debug network must return; else usbguard goes back to debug only, and
   resets the controller up to three times if that isn't enough.
4. Cable out for 15 s: debug only.
5. usbguard dying: its parent starts a new worker, which first restores debug only; the boot script restarts the parent.
6. A gadget that won't bind at all: the network function is dropped until the next reboot, the serial shell stays (I12).
7. A reboot always comes up debug only, whatever was set. `usbguard arm <s>` is the dead-man timer for tests: without
   `usbguard confirm` it restores the gadget after s seconds and reboots 60 s later.

Off switch: `/data/asteroids/no-usbguard` (then M1's gadget is left alone and HarmonyOS offers charging only).
`usbguard status` prints one line; log lines go to `asteroids-boot.log`.

Changing the gadget re-enumerates the phone on the PC: a running `./port` command breaks off and can be repeated.

## The HDIs

`usb_hdi_publisher.cpp` (`asteroids_usb_hdi`, uid `usb_host`) registers, with the donor's own Binder stubs:

| Service | Interface | Does |
|---|---|---|
| `usb_device_interface_service` | IUsbDeviceInterface 2.1 | MTP, PTP or none; the rest refused loudly |
| `usb_port_interface_service` | IUsbPortInterface 2.0 | the port's roles, read from `/sys/class/typec`; changing them refused |
| `usbfn_mtp_interface_service` | IUsbfnMtpInterface 1.0 | the MTP transport (`mtp_pipe.cpp`) |

Not the donor's own implementations: they drive Huawei's kernel (gadget `g1`, `f_generic.mtp`, `dual_role_usb`). The MTP
server is the donor's (media library). The host side is the donor's too: `usb_service` (SA 4201) carries it in its own process; the
publisher only loads it when a PC or a device shows up.

**Lock screen.** (`IsLocked` returns 77856768 on success, not 0; image 57f29e4f took that for an error, so it refused everything, even unlocked; fixed in b1754840, installed 2026-12-22.) While the phone is locked, or its lock state can't be read, only opening and closing a session and the
device description are answered: no storage, no names, no files. A transfer that is running when the screen locks is allowed to
finish that one file; the next is refused. Nothing is offered until the user picks file transfer.

## Host mode

- **Sticks**: kernel drivers are built in. `storage_daemon` and `disk_manager` take a disk only below the controllers
  named in their `disk_config` (Kirin's), so `build-etc.sh` adds `device.conf`'s `USB_CONTROLLER`.
- **Keyboards, mice**: kernel HID, then HarmonyOS's `multimodalinput` through `/dev/input`. Nothing added.
- **USB-C headsets with their own USB chip**: `audio_usb_vdi.c`, the `usb` adapter of our audio VDI, on the card's ALSA
  device. Not for cellular calls (I15). Headsets without a chip use the FSA4480 analog switch, not done (I16).

## Kernel

No kernel, vendor_boot or init_boot change is needed. `CONFIG_NTFS3_FS` is a module we don't ship; the donor mounts NTFS with
its own FUSE program. Two bugs found on the way, both worked around in usbguard: `f_ncm.c` frees its OS descriptor table twice when OS
descriptors are switched off between binds (I11), and a UDC re-registered at the same address can't take the network
function back (I12; dwc3 allocates a new gadget each time, so not expected here).

## Tests on the PC

    common/usb/test/build-kernel.sh <dir> [kasan]
    common/usb/test/run.sh <dir>/arch/arm64/boot/Image.gz <dir with the test programs> [group...]

The phone's kernel source with `dummy_hcd` as the cable: both shells are used after every change, through MTP on/off,
HDI, worker and guard killed mid-transfer, a PC that refuses the gadget, cable out, host mode and back, the dead-man reboot, the
lock gate, a 20 MB copy each way, and a USB sound card. Run the `kasan` kernel after any change to how usbguard binds.
It does not cover dwc3, Type-C, HarmonyOS's services or a real PC's MTP client.

## Test plan on the phone

Each stage only after the one before. Way back for all of 1-3: a reboot (power key held if nothing answers).

| Stage | Changes on the phone | Needs | What must be seen |
|---|---|---|---|
| 0. Look | nothing | PC cable | typec nodes, `mode`, `os_desc`, UDC name; `usb_service`'s state |
| 1. usbguard alone | a copy in `/run`, gone at reboot; no image | PC cable | `status`; `arm 120`, `hold mtp 20`, `confirm`: `./port sh` answers during and after; then the same with the worker killed; then `arm` left unconfirmed: the phone reboots by itself |
| 2. asteroids.img | asteroids partition, reboot | PC cable; someone at the screen | health; file transfer chosen in the UI; copy both ways; locked: nothing listed; HDI killed: debug link stays |
| 3. Host | nothing more | a FAT/exFAT stick, a keyboard or mouse, a USB-C headset with a chip (or a C-to-A adapter) | stick in Files; keys and pointer; after each: PC cable back in, both shells answer |

Stages 0 and 1 are `scripts/usb-stage.sh look|start|hold|kill|reboot`; its phone-side commands are the `stage` group of the
QEMU tests. A silent network shell after a re-enumeration can be the PC's doing: the interface is called `usb0` for a moment, which
a running `harmony_net.sh usb0` takes from NetworkManager. `usb-stage.sh link` gives it back with `nmcli` (no root), and
the serial shell doesn't depend on it.

Stage 2 is `scripts/usb-stage2.sh`, step by step in [usb-stage2.md](usb-stage2.md). Its way back: `touch /data/asteroids/no-usbguard` and reboot, or the previous asteroids.img. 
Stage 3 is `scripts/usb-stage3.sh`, run sheet [usb-stage3.md](usb-stage3.md): a recorder on the phone takes the PC's place while the port is
taken, with the dead-man timer running. Sound only with the user's agreement.
