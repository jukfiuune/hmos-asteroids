# Battery, charging, suspend, thermal

## Battery (2026-11-12)

The kernel's power_supply nodes were right (battery, usb, wireless), but nothing registered `battery_interface_service`.
`common/battery/` is sheng's compat/battery: `native_battery_hdi_publisher` loads the donor's
`libbattery_interface_service_2.0` (Huawei's sysfs reader) and registers it (asteroids_battery_hdi, power_host, log
`/data/local/tmp/sheng-battery-hdi.txt`). sheng's charge-type adapter reads Xiaomi fast-charge nodes; it now reports
plain wired charging without them. The donor passes the kernel's µA where HarmonyOS expects mA (DevInfo showed -773 A);
the adapter divides by 1000 (2026-11-14). SceneBoard shows level and the charging bolt.

## Charging

- On the laptop's USB port (SDP) the ADSP's charger firmware limits input to 500 mA; with the screen on and the phone
  busy it can drain while "charging". `qti_battery_charger` doesn't take input-current writes (NT_EDIT). The
  `/proc/charger/is_aging_test` knob didn't lift it (tried 2026-11-14, reverted).
- Not checked: a real charger (PD/QC up to 50 W), charge limits, behaviour when full or hot, wireless (none on 3a).

## Power HDI and suspend (2026-11-13)

powermgr's StartSuspend goes through the power HDI. `common/power/native_power_hdi_publisher.cpp` registers the donor's
`libpower_interface_service_1.3` (plain OpenHarmony code on /sys/power) with its own stub (asteroids_power_hdi,
power_host, CAP_BLOCK_SUSPEND; `build-power.sh`). asteroids-desktop.cfg gives /sys/power/state, wakeup_count,
wake_lock and wake_unlock to power_host. It mirrors running locks into the kernel and waits in pm_get_wakeup_count.

- On the laptop's USB the phone never suspends on either OS (a600000.ssusb and chg_wakelock hold wakeup sources).
- Unplugged: Wi-Fi's teardown aborted every suspend until `platform/qcom/wifi/wowlan.c` set wake-on-WLAN triggers; then it slept
  (~4 minutes in one s2idle, woken by the power key). `scripts/suspend-report.sh` reads the counters after replugging.
- Not checked: whether calls, SMS and Wi-Fi traffic wake it; drain over hours (the user's next test).

## Background-app freezer (2026-11-13)

resource_schedule_service's suspend manager talks to Huawei's kernel over netlink unit 30 ("kstate"); on our kernel
unit 30 was qcacld's unused cesium socket. `common/power/kstate.c` is that kernel side as a module: per-socket event masks,
reports of signals and synchronous binder calls to frozen tasks (GKI vendor hooks, through a ring and a work item).
prep.sh loads it before the WLAN driver. resource_schedule_service gets SYS_NICE (v1 cgroups need it to move tasks).
Checked: with the screen off it froze 4-7 background apps; a signal thawed one within 3 s; counters in
`/sys/module/kstate/parameters`.

2026-12-17: kstate reported only synchronous binder calls, but AMS starts an ability with one-way calls, so a background
app frozen ~3 s after leaving the screen (Files, commonUI, DroiTong, ...) was never thawed when launched again: AMS's
10 s lifecycle timeout fired and killed it (`LIFECYCLE_TIMEOUT` with `IS_FROZEN = 1` in /data/log/eventlog). The same
on 99612dab and, by this mechanism, since 2026-11-13. kstate now reports one-way calls too, with their flags, and the
donor's suspend manager thaws by its own policy ("this binder call thaw pid ..., caller name:foundation ... 0X11"):
Files and Calculator resume within 250 ms after 30 s in the background, in the same process. lowpower_manager (in
resource_schedule_service, mask 80, binder calls into the frozen container) binds its socket to multicast group 1;
kstate now allows that (NL_CFG_F_NONROOT_RECV), so its channel comes up ("dispatch anco status to kernel" instead of
"netlink channel is not init"). The module ships in asteroids.img (`/asteroids/modules/kstate.ko`); prep.d/15-kstate.sh
loads it in place of vendor_boot's older build when MODULE_VERSION differs. `scripts/freezer-check.sh` (run by
health.sh) checks the module, both clients, the channel and launch kills. Still open: lowpower_manager tries to pause
the container every ~6 s with the screen on and no Android app in front, and each try fails (docs/gaps.md Q7).

## Thermal

The kernel acts on its own: 59 thermal zones and 73 cooling devices with the device tree's trips (passive 95-125 C,
hot 115 C, no critical trip), the CPU's hardware frequency limits (cpufreq-hw/LMh) and tsens' hardware reset; the
charger firmware applies its own temperature limits (assumed, not measured). Nothing acts at 40-48 C (skin, charger,
USB connector): no brightness or charge-current limit, no warning.

HarmonyOS's thermal service (SA 3303) runs inside powermgr; until 2026-12-17 it had no HDI (Huawei's power_host isn't
started), so no temperatures. Now (built, first deploy pending):

- `device/asteroids/thermal/sensors.tsv`: policy name -> kernel zone (shell = board_ntc, soc = cpuss-0, cpu, gpu,
  battery, charger = pmiv0104_tz, pa = uhbpa_ntc, usb = usb2_port_ntc; checked on the phone). Never `shell_*`: Nothing's virtual NTCs, which only change when
  Android's thermal daemon writes them.
- `policy.tsv`, **observe-only**: every level sets only the published thermal level. `make-thermal-config.py` stops
  the build if the service config would carry any other action, if a policy sensor isn't mapped, if a zone is a
  shell_* one or if simulated sensors are on.
- The configs go into the vendor overlay and are bound over `sys_prod` (Huawei's product policy, encrypted) and
  `/system` (OpenHarmony's sample: simulated sensors, shutdown at 34 C) by prep.d/30-configs.sh, so neither can be
  the file read.
- `native_thermal_hdi_publisher` hosts the donor's thermal HDI (as the power and battery ones), log
  `/data/local/tmp/asteroids-thermal-hdi.txt`.
- `svc/thermal.sh` (asteroids_thermal): checks each zone at boot (REFUSED on a missing zone, a reading outside 0-120 C
  or a shell_* zone), logs each cluster's level changes as the policy computes them, a summary every hour;
  `scripts/health.sh` shows refusals and the HDI state.

Going active (brightness caps, charge current; never shutdown or CPU caps, which the kernel and hardware own) is the
user's decision.

## Open

- Thermal actions (observe-only now, above).
- Charging current and battery health/cycle data in Settings; drain measurements.
- Freezer: apps that stay frozen while a foreground app needs them (watch for stalls).
