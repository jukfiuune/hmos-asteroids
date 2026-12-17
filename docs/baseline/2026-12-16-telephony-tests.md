# Telephony test round, 2026-12-16

The repeatable check for cellular ("calls and SMS work, but not very stably"). Each step has its pass condition,
written before the test. Each step runs three times, one step at a time: the user does one action, the logs for
that window are read, the result is recorded below, then the next. A step that fails twice becomes the next task.
Background and the call chain: [2026-12-16-telephony.md](2026-12-16-telephony.md), [../modem.md](../modem.md).

Setup: a SIM in slot 1, Wi-Fi off for the data steps, a second phone for calls and SMS. Port build with
commit c55a570 (asteroids.img `991d75b5...`). Identifiers (numbers, IMSI, IMEI, cells, addresses, message text) are
never recorded; log lines below are masked.

## Clocks and logs

All times are the phone's CLOCK_MONOTONIC in seconds (= `/proc/uptime`, = the atd log's ms / 1000).

- Modem: `/data/local/tmp/asteroids_voicelog` (from `m2/out-modem`, a diagnostic, run by hand per session:
  `setsid nohup ./asteroids_voicelog > tN-voicelog.txt &`): QMI voice call states (setup, incoming, conversation,
  disconnecting, end + end reason).
- Proxy: `/data/local/tmp/asteroids-atd.log`: `^CCALLSTATE` to the library, the library's commands (`>1>`), SMS lines.
- Telephony/UI: hilog, streamed to a file during a test (`./port hsh 'setsid nohup sh -c "hilog -v time > F" &'`;
  the ring alone holds ~10 s). Wall clock -> monotonic: `./port hsh 'date +%T.%N; cat /proc/uptime'` once per boot.
  Call screen = the first `CallUI ... callDetailsChange ... callState: 4` (incoming) line.
- The user, for what only the far end shows (ringing at the caller, audio).

## Steps and pass conditions

| # | Step (user action) | Pass condition | Measured from |
|---|---|---|---|
| B | Boot (any reboot) | SIM ready <= 30 s after boot, registered (`+CREG: 2,1`/`2,5`) <= 60 s, mobile data up <= 90 s | atd log: `watch: SIM ready`, first `<< +CREG: 2,1`, `data: up` |
| C1 | Incoming call, not answered, caller hangs up after ~15 s | library told <= 0.5 s after the modem's incoming/setup event; call screen <= 4 s after it; phone stops ringing <= 2 s after the caller hangs up | voicelog, atd, hilog |
| C2 | Incoming call, declined on the phone | the reject reaches the modem <= 1 s after the library's command and the caller hears the ringing stop at once | atd (`call: ... rejects`), voicelog end, user |
| C3 | Incoming call, answered, talk both ways, hung up on the phone | audio both ways (user); far end drops <= 2 s (user); modem end <= 1 s after the library's command | user, atd, voicelog |
| C4 | Outgoing call, answered at the far end, far end hangs up | audio both ways; phone ends the call <= 3 s after the far end hangs up (known: ~20 s in November) | user, voicelog end vs user's report |
| L | After each call (C1-C4) | back on LTE (`^HCSQ: ... "LTE"` / `+CREG` act 7) <= 15 s after the call ends | atd |
| D | After a call, with Wi-Fi off | mobile data passes traffic <= 15 s after the call ends (`ping -I rmnet_data0` to a public address) | `./port sh` |
| S1 | SMS to the phone | in the proxy (`sms: ... handed`) <= 15 s, shown in Messages <= 30 s after the user sends it | atd, user |
| S2 | SMS from the phone | `+CMGS` answered OK <= 10 s after the library's `AT+CMGS`; arrives at the other phone (user) | atd, user |

## Results

### B: boot

| Run | SIM ready | Registered (LTE) | Data up | Result |
|---|---|---|---|---|
| 1 (deploy of c55a570) | 16.6 s | 35.8 s | 49.4 s | pass |

### C1-C4 (calls), L (back on LTE after the call)

Times in s on the phone's clock. "Modem" = voicelog's setup event (CS fallback: every call was on UMTS);
"library" = atd's `^CCALLSTATE` to the library; "screen" = CallUI's first incoming `callState: 4`.

| Step, run | Modem setup | Library told | Call screen | End / action | LTE back after the call | Result |
|---|---|---|---|---|---|---|
| C2 1 (first run after the fix) | 86.229 | 86.234 (+5 ms) | 89.03 (+2.80) | `AT+CHLD=12` -> atd `AT+CHUP` at 90.827, modem disconnecting 90.833 (reason 146); user: caller's ringing stopped at once | 5.0 s | pass |
| C1 1 | 293.272 | 293.279 (+7 ms) | 296.20 (+2.93) | caller hung up: modem 316.782, library 316.790, screen 316.82 | 9.4 s | pass |
| C1 2 | 395.377 | 395.385 (+8 ms) | 398.22 (+2.84) | modem 426.707, library 426.718, screen 426.75 | 5.0 s | pass |
| C1 3 | 466.010 | 466.018 (+8 ms) | 468.81 (+2.80) | modem 509.241, library 509.250, screen 509.30 | 5.0 s | pass |
| C2 2 | 621.579 | 621.587 (+8 ms) | 624.43 (+2.85) | reject 625.695, modem disconnecting 625.707; user: stopped at once | 5.0 s | pass |
| C2 3 | 645.874 | 645.881 (+7 ms) | 648.58 (+2.71) | reject 649.892, modem disconnecting 649.899; user: stopped at once | 5.0 s | pass |
| C3 1 | 675.270 | 675.277 | 677.71 (+2.44) | ATA 679.334 -> conversation 679.761; `AT+CHLD=12` 691.257 -> modem end 691.801; user: audio both ways, far end dropped at once | 6.0 s | pass |
| C3 2 | 732.318 | 732.326 | 735.11 (+2.79) | ATA 736.916 -> 737.367; hang-up 746.733 -> end 746.969; user: OK | 6.0 s | pass |
| C3 3 | 782.263 | 782.270 | 784.99 (+2.73) | ATA 786.490 -> 786.884; hang-up 790.960 -> end 791.206; user: OK | 1.0 s | pass |
| C4 1 | origination 883.777 (LTE), alerting 888.609 (UMTS) | `ATD` 883.772 | - | far end hung up: modem disconnecting 899.289, library 899.297; user: ended at once | 5.0 s | pass |

C4 ran once (the user's call: enough). Not covered: a waiting call (`+CHLD=0` mapping, needs a second caller).

### D: data after a call (Wi-Fi off, ping on rmnet_data0 every 2 s)

The data call (context 1, rmnet_data0, up at 50 s) stayed up through all calls; data also worked during the calls
(UMTS). Every call setup lost 1-2 pings (the move from LTE to UMTS).

| Run | Call end | First ping after | Lost during setup | Result |
|---|---|---|---|---|
| 1 | 972.374 | 974.39 ok (+2.0) | 956.5, 959.6 | pass |
| 2 | 1017.091 | 1019.17 ok (+2.1) | 1001.9 | pass |
| 3 | 1053.814 | 1055.84 ok (+2.0) | 1038.5, 1041.5 | pass |

### S1: SMS to the phone

The modem stores the message; the proxy's idle watch (`+CPMS?` every 5 s) finds it, so the proxy adds 0-5 s. The
user's time is from sending to Messages showing it; the network's part (before the modem stored it) is not visible.

| Run | Proxy hands it over | Telephony kept it (`+CNMA=1`) | Messages | User: shown after | Result |
|---|---|---|---|---|---|
| 1 | 1113.881 | 1113.938 | `SMS_RECEIVE_COMPLETED` +0.3 s | over 10 s | pass (<= 30 s not timed exactly) |
| 2 | 1208.978 | 1209.035 | - | 10-30 s | pass |
| 3 | 1239.014 | 1239.067 | - | 10-30 s | pass |

### S2: SMS from the phone

| Run | `AT+CMGS` | Answer | Arrived (user) | Result |
|---|---|---|---|---|
| 1 | 1264.608 | `+CMGS: 1`, OK at 1265.485 (0.88 s) | yes | pass |

S2 ran once (the user's call: each costs an SMS).

### Summary

No step failed, so no step becomes a task by the rule. What is still slow, by size:
1. Call screen ~2.8 s after the library hears of an incoming call: inside call_manager, Huawei's spamshield
   cold-starts `com.huawei.hmos.numberidentity` (it starts, dies after ~40 ms and is started again) before the call
   reaches CallUI (hilog of C2 1: library 41.211 -> first `callDetailsChange` 43.662, wall clock).
2. SMS in: the proxy's 5 s poll (0-5 s). QMI WMS indications would remove it, as QMI voice did for calls.
3. Idle cost: the watch round is 10 AT commands every 5 s (720 rounds/h); calls no longer need it, signal,
   registration and SMS still do.

Before the fix (same day, for reference): library told 2.2 s and 2.6 s after the modem's incoming event (5 s
idle poll), call screen +2.35 s later; decline refused by the modem (`+CME ERROR: 257`), caller kept hearing it ring.

## 2026-12-17: QMI events, pieces 1 and 2 (deployed, not yet tested)

Plan: [../modem-qmi-plan.md](../modem-qmi-plan.md). On the phone since 2026-12-17 (asteroids.img `9c97ccaa...`):
c8114b8 (SMS in from WMS event reports; the `+CPMS?`/`+CMGL` poll stays as a fallback and the log names the path of
each message) and 9cdb552 (NAS indications start the watch round within 100 ms; signal thresholds on core_service's
bar edges). The user deferred the tests: S1 x3 on the WMS path, the network steps (L, B) and a waiting call's reject
are still to run. The poll fallback stays until S1 passes 3/3 on the WMS path.

Seen on the deploy boot: atd registered with VOICE, WMS and NAS at 11.8 s, NAS indications and thresholds accepted;
SIM ready 11.8 s, registered 15.7 s, data up 31 s. Known bug: the WMS LIST at start (messages stored while atd was
down) fails: the modem wants the tag TLV and refuses the mode TLV with it. Fix pending for the next deploy.

Idle baseline before the change (image `991d75b5`, screen on, 120.05 s; `/data/local/tmp/idle.sh`): atd 548 write
and 245 read syscalls, 755 voluntary context switches (wake-ups), 6906 modem glink IRQs, 0 suspends (the phone does
not suspend with the screen on). The same measurement follows after piece 3.

## 2026-12-17: no calls or SMS while mobile data was off (Wi-Fi on), open

Image 99612dab, one boot; times are uptime in s (atd log), anco_vrild's clock runs ~2 min ahead of the wall clock.
- 7298.6: Wi-Fi becomes the default network; telephony ends mobile data (`AT^NDISDUP=1,0`), asteroids_data stops the
  internet PDN (WDS Stop Network, `IPv4: stop network: 0`). anco_vrild: "phone on Wi-Fi: data call no longer shared".
- 7302.8: atd reports a registration change (cell/area content differs from before the stop); still `+CREG: 1` and
  `+CGREG: 1` on LTE, as for the whole window.
- 7298.6-7878: the user called the phone (it never rang) and reports SMS did not arrive. The modem sent no VOICE call
  status and no WMS event in the whole window; atd ran normally (filter 31, watch rounds 109 and 98 per 15 min, every
  QMI registration on, +CLCC empty). Nothing reached the AP.
- 7875.5: the only SMS of the boot arrives (WMS event, handed over, kept by telephony): the operator's "you missed a
  call" notification for the call that never rang (user). 7878.3: telephony restarts mobile data (Wi-Fi off). An SMS
  sent during the window, if any, never arrived.
- 8044: an incoming call rings and connects normally (data up).

Reading: the network treated the phone as unreachable for CS while the internet PDN was down, and queued the
missed-call notice until it was reachable again; that is a network-side view of the phone, not a loss in atd,
telephony or the container. Suspect: on this operator's LTE the internet PDN is also the attach default bearer (profile 1
has an empty APN), and stopping it makes the modem re-attach without CS (PS only), so no CS fallback paging and no SMS
over SGs, while +CREG still says registered. Not checked yet: the LTE service domain during the window (with data up
it is CS+PS, NAS GET_SYS_INFO). Not caused by QMI pieces 1-3 (the modem had nothing to deliver) nor by the container
(it only reacted to Wi-Fi). Data had never been off in a test before.

Reproduction, pending the user: Wi-Fi off, mobile data switch off, one call and one SMS to the phone, data back on;
with asteroids_voicelog and NAS service-domain sampling before and after the stop. If calls and SMS fail, Wi-Fi is
not involved and the fix is in asteroids_data's teardown (do not stop the attach/default PDN; release only its own
client and rmnet). `scripts/cellular-check.sh` now flags an LTE service domain other than CS+PS.
