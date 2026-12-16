# Cellular before the SIM, 2026-12-16

The starting point for the first SIM test on the repro build (slot b, flashed 2026-12-16). Read-only: nothing on
the phone was changed. Measured on the boot after the baseline's (uptime 5-9 min, Wi-Fi connected, no SIM). IMEI,
ICCID, IMSI, MACs and serials are left out on purpose. Design background: [../modem.md](../modem.md).

Commands: `./port sh` (M1 root), `./port hsh` (HarmonyOS with a token). Logs on the phone are in
`/data/local/tmp/`: `rmtfs.log`, `tqftpserv.log`, `asteroids-uim.log`, `asteroids-atd.log` (time in ms since the
proxy started), `anco-vril.txt`, `asteroids-boot.log`.

## Summary

| Link | State now | Shown by |
|---|---|---|
| Modem remoteproc (`4080000.remoteproc-mss`, modem.mdt) | running, started 10.53 s | `/sys/class/remoteproc/*/state`, boot log `10.53 modem: started` |
| EFS server rmtfs | running (pid under init), UIO mapped, reading and writing | `rmtfs.log`, `/proc/<rmtfs>/io` |
| Firmware server tqftpserv | running, only the two known misses | `tqftpserv.log` |
| QRTR / QMI | up: UIM service found at 0:75 at 11.37 s | `asteroids-uim.log`, kernel threads qrtr_rx, glink_modem |
| asteroids_uim (QMI UIM) | running; both slots absent, then "card error" (no card) | `asteroids-uim.log` |
| asteroids_atd (AT proxy) | running, at_mdm0 + smd8 open, library connected at 16.15 s | `asteroids-atd.log` |
| riladapter_host + libril_vendor.z.so | running, ours loaded | `/proc/<pid>/maps` |
| telephony (core_service 4010, cellular_call 4006, cellular_data 4007, sms_mms 4008, state_registry 4009, ims 4014, ext 4011) | all registered with samgr | `hidumper -ls` |
| call_manager (4005, in foundation) | running, no call | `hidumper -s 4005` |
| Android side (anco) | anco_vrild running: a virtual RIL fed from atd's `/data/asteroids/modem-state`; no Qualcomm RIL (qcrild) or IMS daemons anywhere | `ps`, `anco-vril.txt` |
| Slots | 2 (`const.telephony.slotCount = 2`), both without a card | `param get`, atd log |

Not in the chain at all: Qualcomm's own RIL. The chain is modem -> QRTR -> (asteroids_uim for the card, AT over
at_mdm0/smd8 for everything else) -> asteroids_atd -> pty `/dev/asteroids-at` -> riladapter_host's libril_vendor ->
telephony. asteroids_data (data calls, QMI WDS) is in `/system/bin` and only runs when the library asks for a data
call (atd starts it on `AT^NDISDUP`); not running now, as expected.

## 1. The chain at boot

- Modem: `asteroids-boot.log` has one line, `10.53 modem: started`. The kernel ring buffer has wrapped (starts at
  46 s, SELinux audit flood), and `dmesg-handoff.txt` stops before the modem starts, so the modem's own boot lines
  for this boot are gone. `dmesg` from 46 s on has no remoteproc, mss, rmtfs, qrtr, ipa or rmnet line at all (no
  crash, no restart). The previous boot's pstore console shows only "subsystem event accepted" for mss.
- rmtfs: `failed to open /dev/qcom_rmtfs_mem1` -> `falling back to uio access` -> `using /dev/uio0 (rmtfs, 0x280000
  bytes at 0xfe100000)`. Nothing after that (it prints only errors). `/proc/<rmtfs>/io`: rchar 2.6 MB, wchar 5.2 MB,
  so the modem read and wrote its EFS.
- tqftpserv: 10 reads, 3 writes; misses `mcfg_ddr/rf/rf_static_903_00_00.mbn` (known, Android misses it too) and
  `/readwrite/ota_firewall/ruleset` (twice). `mcfg_hw/mbn_hw.dig` and `mcfg.tmp` served.
- asteroids_uim: `UIM service at 0:75` (11.37 s), slot 1 and 2 `card absent`, then at 14.38 s `card error` on both
  (the modem's state for an empty slot after its first poll), `subscriptions: primary ffff, secondary ffff`.
- asteroids_atd: at 13.45 s `slot 1: /dev/at_mdm0 open, AT$QCSIMAPP=0 ok`, `SIM reports on`, `slot 2: /dev/smd8 open,
  AT$QCSIMAPP=1 ok` (SUB2 accepted at once this boot), `watch: SIM not ready`. From 16.15 s the library's set-up:
  `AT+CREG=2`, `+CGREG=2`, `+CRC=1`, `+CSMS=1`, `+CNMI=...`, `+CIREG=2`, `+CCWA=1`, `+CMUT=0`, `+CSSN`, `+CMGF=0` all
  answered ERROR by the modem (no subscription yet; atd re-applies them when the SIM becomes ready, `g_reapply`).
  `AT+CFUN=1,0` at 16.2 s and again at 34.3 s; `+CFUN: 1`. `+CPIN?` -> `+CME ERROR: 10` (not inserted) on both
  slots, `^CARDMODE: 255`. Since then only the `^MONSC/^MONNC: NONE` polls.
- riladapter_host maps `/vendor/lib64/libril_vendor.z.so` (ours) plus the donor's libhril*. Parameters:
  `const.sys.radio.vendorlib.path = libril_vendor.z.so`, `const.telephony.ril.attty.path = /dev/asteroids-at`.
- anco_vrild: `ril.lril.path -> /system/lib64/libanco_vril.z.so`, `slotCount -> 2`, then `host report OnModem/OnSim`
  for both slots and `state: sim 0 cs 0 ps 0 act -1`.
- Telephony's own boot lines: not available. hilog's ring holds about 2 minutes at this uptime (8.9k lines) and most
  telephony lines are `<private>`; `/data/log/hilog` keeps only the dictionary. Turning privacy off (`hilog -p off`)
  is a setting change and was not done. What the current ring shows:
  - `CellularData: apnType ims is not exist!`, `Slot0: apnHolder is null` (no SIM, no APNs: expected).
  - `MultiSimController: sim not initialize`, `SmsMms: Get SmsInterfaceManager is nullptr error.` (no SIM: expected).
  - netmanager asks for SA 4017 (ModemEngineService, Huawei's, `run-on-create: false` in telephony.json); telephony
    loads it and it fails: `Failed to get hmi_service instance ptr`, `failed to init ModemEngineService`,
    `Load SA failed, systemAbilityId = [4017]`. Repeats whenever netmanager asks. Not part of our data path
    (asteroids_data does the call); noted in case data misbehaves.

## 2. SA 65850

- What: Huawei's CHR log service ("ChrLogService", HiviewDFX CHR, syscap `SystemCapability.HiviewDFX.HiView.ChrLogService`).
  Clients use `libchr_service_api.z.so` (strings: `Failed to get chr log service`, `RequestChrDataAsync: GetProxy is
  null`, `GetModemLogStatus`...). The server is `libcommunicationchr_sa.z.so` ("StartService: add chr service
  ability"), loaded by `libcommunicationchr.z.so`, which is a hiview plugin
  (`/system/etc/hiview/bundle/plugin_bundle_ext.json` lists `communicationchr`; `communicationchr_plugin_config`).
  So it is published at run time by hiview, not by a profile: the donor has no profile with 65850 (searched every
  `profile/` dir and every json/xml/cfg under `~/harmony-build/donor/pura70proplus-7.0.0.107/x`).
- Why it's missing: hiview itself (`hiview.cfg`, SA 1201, the other big miss in missing-services.sh) is not in
  `donor/pura70proplus-7.0.0.107/{base,desktop,ondemand}-services.txt`, the lists `build/make-services.py` copies.
  No commit or doc says it was left out on purpose; it is simply not on the allowlist.
- Who asks (this boot, the ring's last 2 min): wifi_manager_service (50 lookups) and locationhub (6). The
  baseline attributed its 78 to telephony; `libtelephony_ext_service.z.so` (SA 4011, in the telephony process) also
  carries the CHR client, so telephony asks too, probably at boot and on radio events (those lines had rolled out).
  Shown by `hilog -x | grep "NF SA:65850"` and `/proc/<pid>/cmdline`.
- What the caller does: degrades. samgr's miss, the caller's `Failed to get chr log service` and `GetProxy is null`
  are in the same millisecond (no wait, no retry loop); the CHR report is dropped. The count grows with events
  (Wi-Fi signal polls, radio events), not with time. Not a blocker for the SIM test. Fix if wanted: ship hiview,
  or ignore.

## 3. What telephony reports without a SIM

| Item | Value | Shown by |
|---|---|---|
| Radio power | on (`+CFUN: 1`, library sent `AT+CFUN=1,0` at 16 s and 34 s, no power-off since) | atd log |
| Slot count | 2 | `param get const.telephony.slotCount` |
| SIM state | slot 1 and 2 not inserted (`+CME ERROR: 10`); `modem-state`: sim=0; `telephony.sim.opkey0/1 = -1`; DefaultSmsSlotId -1 | atd log, `hidumper -s 4008`, `param get` |
| IMEI | readable (modem answers `AT+CGSN` with 15 digits; atd masks them in its log). Note `/data/asteroids/modem-state` holds it in clear (mode 600, root). MEID: modem answers ERROR (no CDMA). Through telephony's API: not checked (core_service's dump prints only bind times) | atd log |
| Baseband version | `MPSS.DE.3.1.4.c4-00099-MILOS_GEN_PACK-1.170951.4.183200.9  1  [Nov  6 2026 10:50:03]` | atd log (`AT+CGMR`) |
| Registration | not registered: `+CREG: 2,0`, `+CGREG: 2,0`, `^HCSQ: "NOSERVICE"`, `^SYSINFOEX: 0,0,0,255`, `+COPS: 0` without operator; `telephony.operator.numeric` empty | atd log, `param get` |
| Emergency-only | not reported. The modem answers ETSI queries with a bare ERROR without a subscription, and atd turns that into "not registered", so telephony never sees limited service; `AT^XLEMA?` (emergency list) gets ERROR. Emergency calls are untested (docs/modem.md: not done) | atd log |
| Cellular data | `CellularDataEnabled : FALSE` (the mobile data switch is off), state machine default 0 | `hidumper -s 4007` |
| Calls | `CallState:0`, `HasCall:0` | `hidumper -s 4005` |
| IMS | `persist.telephony.imsswitch0/1 = 0`; TelephonyIms SA registered | `param get`, `hidumper -ls` |
| Listeners | state_registry has 46 registrations (SceneBoard for SIM, signal, network, data on slots 0-2; Messages; wifi; aidataservice) | `hidumper -s 4009` |

## 4. Modem side

- EFS: rmtfs mapped its UIO and moved 2.6 MB in / 5.2 MB out with no error printed; no rmtfs, remoteproc or mss
  error in the kernel log from 46 s on. Boot-time kernel lines for the modem are lost (ring wrapped), so "no error at
  modem start" is not proven for this boot.
- Firmware version: the same Qualcomm build as the stock 261023 set the port was built against.
  - Phone (`/vendor/firmware_mnt/verinfo/ver_info.txt`, EvolutionX's slot b): modem
    `MPSS.DE.3.1.4.c4-00099-MILOS_GEN_PACK-1.170951.4.183200.9`, meta build `Milos.LA.2.0.1.r1-00063-STD.PROD-5`,
    time stamp 2026-11-06 11:09:37.
  - Stock (`~/harmony-build/restore-android/dl/Asteroids_C5.0-261023-2146-image-firmware.7z`, modem.img,
    `verinfo/ver_info.txt` via mtools): the same modem, adsp and wlan IDs and the same meta build ID, time stamp
    2026-10-23 22:57:00.
  - The bytes differ: all 29 `modem.mdt/b*` segments and all 256 `mcfg_sw` carrier MBNs have other hashes than
    stock, with the same file names. So EvolutionX ships a later Nothing OTA's firmware: same Qualcomm sources,
    rebuilt/re-signed on 2026-11-06 (the `+CGMR` date matches). The modem's AT and QMI interface version is the same.
- Mismatch in the logs: none seen. The modem answers the same AT set as in November (CME 10 for no card,
  `AT$QCSIMAPP`, `+CGMR` without OK, which atd completes), UIM over QMI works, tqftpserv's misses are the known ones.

## 5. Data path readiness

- Present: `/dev/ipa`, `/dev/wwan_ioctl`, `/dev/smdcntl8`, `rmnet_ipa0` (DOWN, no flags: normal until asteroids_data's
  first ioctls), modules `ipam`, `rmnet_core` (+ ctl, mem, shs, perf, offload, aps, wlan), `qrtr_smd`, `qmi_helpers`.
  `/system/bin/asteroids_data` installed. No `rmnet_data*` yet (made per call by rtnetlink).
- What brings a call up: SIM ready -> IMSI read -> telephony picks the carrier's APNs from MCC/MNC -> with the mobile
  data switch on, cellular_data sends the library's data call -> atd gets `AT+CGDCONT` + `AT^NDISDUP` and runs
  asteroids_data (IPA ioctls once per modem lifetime, rmnet_data0, QMI DPM Open Port, WDS Bind Mux, Start Network) ->
  `^DHCP` answer -> netmanager configures rmnet_data0. In November telephony started this by itself ~42 s into boot.
- Missing or in the way: the data switch is off (`CellularDataEnabled FALSE`; on a fresh userdata it may need turning
  on once). SA 4017 (ModemEngineService) fails to load (`hmi_service` absent); netmanager logs it but our path doesn't
  use it. Nothing else obviously missing.

## 6. Test plan with the SIM in

Before: note the time; keep Wi-Fi on until step 4. Insert the SIM with the phone running (hot insertion worked in
November) or power off/insert/boot; say which.

1. Card seen. Run: `./port sh 'tail -8 /data/local/tmp/asteroids-uim.log; grep -E "watch: SIM|CPIN" /data/local/tmp/asteroids-atd.log | tail -4'`.
   Expect `slot 1: card present`, a primary subscription set (not ffff), `watch: SIM ready`, `+CPIN: READY`.
   Likely failure: a PIN-locked SIM (the PIN prompt is not done: the card stays `SIM PIN`; remove the PIN in another
   phone first), or the modem's card reset 25-38 s after activation looking like a failure (wait 60 s).
2. Registration and bars (user: look at the status bar; operator name, bars, LTE/4G label). Run:
   `./port sh 'grep -E "<< (\+CREG|\+CGREG|\^HCSQ|\+COPS)" /data/local/tmp/asteroids-atd.log | tail -6'`.
   Expect `+CREG: 2,1` (home) or `2,5` (roaming), `^HCSQ: "LTE",...`. Likely failure: carrier config. The modem picks
   an mcfg_sw MBN by the SIM; those are EvolutionX's (re-signed, same names). If it stays `2,0`/`2,2` with
   `NOSERVICE`, check `tqftpserv.log` for which `mcfg_sw/...` it read and whether the read failed. Second most likely:
   SceneBoard shows bars but no operator (operator name length patch) - compare with `+COPS`.
3. SIM details in telephony. Run: `./port hsh 'hidumper -s 4008'` (DefaultSmsSlotId should become 0) and
   `./port hsh 'hidumper -s 4007'`. Expect slot 0, APN holders present. Likely failure: no MCC/MNC -> no APNs
   (`apnHolder is null` stays in `hilog -x | grep CellularData`).
4. Mobile data. User: Wi-Fi off, mobile data on (Settings > Mobile network), open a web page. Run:
   `./port sh 'pidof asteroids_data; ip -o addr show | grep rmnet_data; grep -E "NDISDUP|DHCP|CGDCONT" /data/local/tmp/asteroids-atd.log | tail -5'`.
   Expect an address on rmnet_data0 and a page. Likely failure: the switch off on fresh userdata (it is FALSE now)
   or the carrier's APN missing from the donor's APN data (a non-Huawei-market carrier) -> no `^NDISDUP` at all.
   If asteroids_data runs but no address: check `/data/local/tmp/` for its output and `dmesg | grep -i ipa`.
5. Outgoing call, audio both ways (user: call another phone, talk both directions, earpiece then speaker). Run
   during the call: `./port sh 'grep -E "CCALLSTATE|CLCC|ATD" /data/local/tmp/asteroids-atd.log | tail -6; tail -5 /data/local/tmp/pal-server.txt'`.
   Expect `^CCALLSTATE` changes and a PAL voice stream on SUB1. Likely failure: no VoLTE, so the call drops to 2G/3G
   (CS fallback); if the carrier has no 2G/3G (4G-only networks) the call fails. Audio: one-way or silent if the PAL
   voice path regressed on the repro build (verified in November on an older build, not since).
6. Incoming call (user: call the phone from another one; answer; audio both ways; hang up from the far end). Likely
   failure: the far-end hang-up arrives ~20 s late (known, network side); the ring may not show if call_manager's
   UI is slow (watch `CallState` in `./port hsh 'hidumper -s 4005'`).
7. SMS in (user: send one to the phone). Run: `./port sh 'grep -E "CMGL|CMT|CNMA|CPMS" /data/local/tmp/asteroids-atd.log | tail -6'`.
   Expect `+CMGL` read, `+CMT` to the library, delete after ack. Likely failure: `+CSMS/+CNMI` set-up was refused
   before the SIM; atd re-sends them once the SIM is ready (`watch: library settings again` in its log). If that line
   is missing, nothing arrives. Incoming SMS doesn't depend on +CMT anyway (atd polls stored messages).
8. SMS out (user: send one; costs per the plan). Likely failure: sending SMS was never tested on this port
   (`AT+CMGS` path); a failure here is new ground, not a regression. Record the atd lines around `+CMGS`.

After: `./port sh 'grep -c . /data/local/tmp/asteroids-atd.log'` and keep the four logs (with identifiers masked)
for the report.
