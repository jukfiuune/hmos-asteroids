# Moving the radio layer to QMI: findings and plan (2026-12-16)

Investigation only: nothing on the phone or in the images was changed. Evidence comes from the running phone (port build
c55a570, a SIM on LTE), with read-only QMI requests and per-client indication registrations made by
`platform/qcom/modem/asteroids_qprobe.c` (a diagnostic, not installed: `./port put` it to `/data/local/tmp`).
Message and TLV numbers are libqmi's (`~/harmony-build-ref/tmp-libqmi/data/qmi-service-*.json`). Times are the
phone's monotonic seconds. Identifiers (SMSC, numbers, cells, IMSI) are left out.

Today's design and why it polls: [modem.md](modem.md). The modem sends no unsolicited result codes on any AT channel
(at_mdm0, smd7, smd11 were silent through incoming calls), so the proxy's watch asks 10 AT commands every 5 s.
c55a570 moved calls to QMI VOICE's ALL_CALL_STATUS_IND; this plan covers the rest.

## 1. SMS in through WMS (service 5)

Measured: the modem delivers a new-message indication to a client with the current setting.
- `GET_ROUTES` (0x33), as the proxy's `AT+CNMI=..,1,..` left them: classes 1, 2, 3 and "none" -> storage NV (= ME),
  STORE_AND_NOTIFY; class 0 -> NV, TRANSFER_AND_ACK; CDMA -> TRANSFER_ONLY. Transfer status report on.
- `SET_EVENT_REPORT` (0x01, TLV 0x10 = 1, per client) -> OK. A test SMS: `EVENT_REPORT_IND` at 1990.655 with
  MT Message (0x10) = storage 1 (NV), index 0, Message Mode (0x12) = GW. The proxy's poll found the same message at
  1996.187 (+5.5 s), handed it to the library and deleted it after `+CNMA` as usual. The probe read nothing and
  deleted nothing.
- An unsolicited WMS indication 0x46 (transport/SMSC info) also arrives on registration; it carries the SMSC: do not
  log its value.

Not measured: the other setting (the library's own `+CNMI` mt 2, transfer routes). Changing it is a global modem
setting and in November it lost an incoming message (routed to nobody, never acknowledged). With transfer routes WMS
sends the PDU itself in the event report (TLV 0x11, with an ack indicator and transaction id) and the receiving client
must `SEND_ACK` (0x37) in time. Not needed: store-and-notify works and the modem acknowledges to the network itself.

What the proxy needs to take SMS in from WMS and drop the `+CPMS?`/`+CMGL` poll:
1. A WMS client on the QRTR socket it already has (lookup service 5, `SET_EVENT_REPORT` 0x10 = 1 after every
   NEW_SERVER, as for voice).
2. On `EVENT_REPORT_IND` with 0x10: `RAW_READ` (0x22: storage, index; mode GW) -> PDU -> `+CMT: ,<len>` to the
   library (the code that builds +CMT from `+CMGL` today stays).
3. On the library's `+CNMA=1`: `DELETE` (0x24: storage, index). `+CNMA=2` or no ack in 60 s: keep it, hand it over
   again later (as today).
4. At start and after a modem restart: one `LIST_MESSAGES` (0x31, storage NV, tag MT not read) for messages stored
   while nobody listened. The routes stay as they are (+CNMI mt 1); no `SET_ROUTES` (global).
Size: ~200 lines in asteroids_atd. Saves 0-5 s per message and the `+CPMS?` in every watch round.

## 2. Signal, registration and RAT through NAS (service 3)

`REGISTER_INDICATIONS` (0x03, per client) with serving system (0x13), network time (0x17), system info (0x18),
signal info (0x19) and current PLMN name (0x1E) on: OK. Idle on LTE, 295 s: 25 indications (6 `SERVING_SYSTEM`
0x24, 18 `SYS_INFO` 0x4E, 1 `SIG_INFO` 0x51 with the default thresholds), i.e. one AP wake-up every ~12 s, against
the watch's 60 rounds x 10 commands in the same time. Signal needs per-client thresholds (`CONFIG_SIG_INFO` 0x50,
e.g. RSRP steps of 3 dB) to follow the bars; with the defaults it reports only large changes (believed per client,
as Qualcomm documents; check that a second client's thresholds don't change the first's).

Read-only values now (`GET_SYS_INFO` 0x4D, `GET_SIG_INFO` 0x4F): LTE full service; LTE RSRP -98 dBm, RSRQ -17,
RSSI -69, SNR 0.8 dB; an NR signal is reported too (EN-DC capable cell: TLV 0x4E = 1, NR not active).

The watch's 10 commands and their QMI events:

| AT (watch) | Gives the library | QMI event | Notes |
|---|---|---|---|
| `+CPIN?` | ^SIMST | UIM `STATUS_CHANGE_IND` (asteroids_uim already gets it) | asteroids_uim would tell atd (a pipe or a file), or atd registers itself |
| `+CREG?` | +CREG | NAS `SYS_INFO_IND` (per-RAT service status, LAC/TAC, cell) / `SERVING_SYSTEM_IND` | |
| `+CGREG?` | +CGREG | same (PS domain status) | |
| `+CEREG?` | LTE PS registration | same (LTE system info) | |
| `+COPS?` | operator | `SYS_INFO_IND` (PLMN) + `CURRENT_PLMN_NAME_IND` (0x61) / `GET_PLMN_NAME` (0x44) | name on change only |
| `$QCRSRP?` | ^HCSQ | `SIG_INFO_IND` (0x51) with `CONFIG_SIG_INFO` thresholds | |
| `$QCRSRQ?` | ^HCSQ | same | |
| `+CSQ` | ^HCSQ (GSM/UMTS) | same (GSM RSSI, WCDMA RSSI/ECIO/RSCP) | |
| `+CLCC` | ^CCALLSTATE | VOICE `ALL_CALL_STATUS_IND` | done (c55a570); the +CLCC read itself stays |
| `+CPMS?` | +CMT | WMS `EVENT_REPORT_IND` | part 1 |

All ten have an indication. The AT queries can stay as the way to read the state once an event says it changed (the
library's own answers are built from them today); only the timer goes.

## 3. What is left of the idle watch

After 1 and 2: nothing needs a timer. Left are a check after the proxy starts or the modem restarts (QRTR's
DEL_SERVER/NEW_SERVER already signal both) and `/data/asteroids/modem-state` for the Android container's RIL, written
after each round today: write it on each change instead. A slow safety round (60 s) while the screen is on costs
little and covers a missed event; with the screen off it can stop entirely: every change that matters arrives as an
indication, and the modem's QRTR/glink traffic wakes the AP anyway. Today's cost of the timer: 720 rounds/h, each 10
AT commands over glink, screen on or off.

## 4. A QMI vendor library for HRIL, or the proxy piece by piece

The interface: HarmonyOS's riladapter_host loads `libril_vendor.z.so` and calls its `RilInitOps` tables
(`hril_vendor_{call,sim,sms,network,data,modem}_defs.h` in telephony_ril_adapter): 134 operations (call 43, SIM 27,
network 20, data 19, SMS 17, modem 8) plus unsolicited reports back. OpenHarmony's reference library speaks AT
(9.6k lines of C, `services/vendor/src`); there is no QMI implementation to start from, and Huawei's own (libhril*)
talks to a Balong modem.

A full QMI library would need DMS (identity, power, baseband version), NAS (registration, operator, signal, network
selection, cell info, preferred mode), WDS (data calls: asteroids_data already does this), WMS (SMS in/out, SMSC,
cell broadcast), VOICE (dial, answer, hang-up, hold, DTMF, call waiting/forwarding/barring, USSD, CLIR), UIM (card,
PIN, file access: asteroids_uim does the card part) and PBM (emergency numbers, phonebook). Rough size: 8-12k lines
plus QMI message definitions, written and tested against telephony's expectations op by op: weeks of work, and the
AT path that works today would be replaced all at once.

Recommendation: keep the proxy and the AT library, move the events to QMI piece by piece, each piece a small,
testable change with the AT path as fallback:

| Piece | Where | Rough size | Gain |
|---|---|---|---|
| Calls: VOICE call status (done) | atd | 90 lines (c55a570) | incoming call 5 ms instead of 0-5 s |
| SMS in: WMS event, raw read, delete | atd | ~200 lines | 0-5 s per SMS; drops +CPMS? |
| Registration/RAT/operator: NAS SYS_INFO / SERVING_SYSTEM / PLMN name | atd | ~250 lines | instant RAT changes (LTE return after calls) |
| Signal: NAS SIG_INFO with thresholds | atd | ~120 lines | bars on change |
| SIM state: UIM events from asteroids_uim | uim + atd | ~80 lines | drops +CPIN? |
| Watch timer off with the screen off, 60 s safety round when on | atd | ~40 lines | 720 rounds/h -> ~0 |
| Later, only if needed: single requests that AT does badly (cell info for ^MONSC/^MONNC, NR state) | atd | per request | |

A QMI library becomes worth it only if AT itself blocks something (it doesn't today: calls, SMS and data all go
through it) or for VoLTE call control, and even there see part 5: the missing piece is not in the RIL.

## 5. VoLTE (read-only findings)

What the modem and network report now:
- Carrier config (PDC, service 0x24, `GET_SELECTED_CONFIG` + `GET_CONFIG_INFO`): software config: the SIM
  operator's own MBN, active; hardware config "DSDS_CDMALess-LA-Milos".
- IMS settings (IMSS, service 0x12, after `BIND` to subscription 0; `GET_IMS_SERVICES_ENABLED` 0x90): VoLTE enabled
  (0x11 = 1), IMS registration enabled (0x19 = 1), UT enabled, VT off, VoWiFi off, SMS over IMS off. Policy manager
  (0x48): IMS APN "ims".
- Network (NAS `GET_SYS_INFO`): IMS voice over PS supported on this cell (0x29 = 1), LTE voice support 1, but the
  LTE voice domain is 3GPP CS fallback (0x2A = 3).
- IMS registration (IMSA, service 0x21, after `BIND`): not registered (0x12 = 0); no SMS/voice service over IMS
  (only UE-to-TAS TLVs present).
- Data profiles (WDS, `asteroids_data --profiles`): 1 = LTE attach (empty APN), 2 = "ims" (IPv4v6), 3 = "sos",
  4 = "hos", 5 = the internet APN. No IMS PDN is up as far as the modem's IMS reports.
- Services the modem offers (asteroids_qprobe 0): IMSS (18), IMSA (33), DSD (42) and others; IMSDCM (0x302 = 770),
  the IMS data connection manager, is not offered.

What Android's stack does that we lack (from the Nothing vendor image, `~/harmony-build/android-b/xv`):
`imsdaemon` (lib-imscommon: built against the IMSDCM, IMSA, IMSS, IMS-private, VOICE, WDS and DMS QMI objects, links
`libqmi_csi` = it hosts QMI services, and `libdsi_netctrl` with `createImsPdn` / `dsi_start_data_call`),
`ims-dataservice-daemon` (lib-imsdcservice) and `ims_rtp_daemon` (hosts the IMS RTP QMI service for video and media
offload). Reading: the modem's IMS stack asks the AP for its PDN through an AP-hosted service (IMSDCM, absent here)
and the AP brings it up with the "ims" APN; without that host the modem's IMS never gets a PDN and never registers,
which matches IMSA "not registered" with everything enabled. That reading fits all of the above but is not proven.
Voice media for VoLTE on Qualcomm runs in the modem/ADSP, and the PAL voice path we use opens the multimode VSID
(0x11C05000); whether it carries VoLTE audio unchanged is not proven either.

Verdict: VoLTE looks possible on this operator and SIM: the network offers IMS voice, the operator's MBN is active with
VoLTE enabled and the "ims" profile exists. It is blocked by the missing AP-side IMS services (the PDN request handler
first), not by the modem's configuration and not by the RIL.

Smallest experiments, in order, none of which writes to the modem:
1. Passive: publish a QRTR service 770 (IMSDCM) from a small tool that only logs what the modem sends and answers
   nothing, with IMSA registration indications on. Shows whether the modem's IMS looks for an AP-side PDN handler and
   what it asks for. Changes what the modem's IMS does while it runs (it may start trying), so it needs the user's
   go-ahead even though nothing is written.
2. Run Qualcomm's own `imsdaemon` + `ims-dataservice-daemon` (+ `ims_rtp_daemon`) from the vendor image inside the
   Android container (anco), which already runs vendor daemons, and watch IMSA. Dependencies to check first: binder
   services they register (vendor.qti.ims.factory), libdsi_netctrl's own needs (netmgr/cne), and the rmnet interface
   for the IMS PDN next to asteroids_data's.
3. If IMS registers: a call with `ATD` as today (the modem picks the domain) and watch VOICE's call mode (LTE vs
   UMTS) and the audio.

Steps that would write to the modem or carrier config, not to be tried without the user's decision: PDC
`SET_SELECTED_CONFIG`/`ACTIVATE_CONFIG`/`LOAD_CONFIG`/`DELETE_CONFIG` (switching or loading an MBN); IMSS
`SET_IMS_SERVICES_ENABLED` (0x8F) and `SET_IMS_POLICY_MANAGER_SETTINGS` (0x47); WDS profile create/modify (the "ims"
APN); NAS system selection preference (mode, voice domain, persistent); WMS `SET_ROUTES` and the AT `+CNMI` mt
change (global routes); any NV/EFS item under the IMS tree; DMS operating mode. None is needed for experiments 1-2.
