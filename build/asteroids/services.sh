# init/: the HarmonyOS service set, from the donor's configs (build/make-services.py, "critical" removed), with our
# changes, and asteroids-desktop.cfg. init/ stays root-only (0700), as in the images built so far.
SRC="build/make-services.py donor/pura70proplus-7.0.0.107/base-services.txt donor/pura70proplus-7.0.0.107/desktop-services.txt
     donor/pura70proplus-7.0.0.107/ondemand-services.txt common/init/asteroids-desktop.cfg common/init/asteroids-dev.cfg
     device/asteroids/sched/cpuset-groups.tsv device/asteroids/sched/apply-cpuset-groups.py"
build() {
    mkdir -p $R/init
    chmod 700 $R/init
    # The base set (base-services.txt): render_service (graphic.cfg, pointed at our launcher below), samgr,
    # hdf_devmgr, hilogd, param_watcher and the boot animation.
    python3 $REPO/build/make-services.py $DONOR/etc/init $R/init $(cat $DONORDIR/base-services.txt) >/dev/null
    # Desktop services: the donor's configs for the framework (foundation and what it needs), "critical" removed.
    # init.sched.cfg has no services: it makes the cpuset/cpuctl groups resource_schedule_service moves processes
    # into (top-app, foreground, background on cores 0-3...); without it every task stayed in the root group, on all
    # cores. Its Kirin-only writes (DDR and GPU devfreq nodes, cgroup_id, cpu.top_task) just fail here.
    python3 $REPO/build/make-services.py $DONOR/etc/init $R/init $(cat $DONORDIR/desktop-services.txt) >/dev/null
    # Its cpuset lists, mapped to this SoC (device/asteroids/sched/cpuset-groups.tsv: render_service's frame threads
    # on gold + prime; the rest as the donor has them). cgroups.sh replays this file at boot.
    python3 $DEVICE/sched/apply-cpuset-groups.py $DEVICE/sched/cpuset-groups.tsv $R/init/init.sched.cfg
    # Every donor config whose services are all on-demand (ondemand-services.txt): they start only when something
    # asks for them, and without a config the caller waits out a load timeout ("process:... not exist").
    # el5_filekey_manager is left out on purpose (framework: the EL5 fallback).
    python3 $REPO/build/make-services.py $DONOR/etc/init $R/init $(cat $DONORDIR/ondemand-services.txt) >/dev/null
    # HDF hosts: the display pair, the donor's user_auth_host, which loads sheng's software user-auth driver
    # (useriam), pin_auth_host (the donor's PIN driver over our software PIN backend, pinauth), and the Wi-Fi hosts
    # (wifi_host for the WLAN HDI, wpa_host and hostapd_host on demand), the RIL host (riladapter_host: the telephony
    # HDI over the modem's AT channel) and location_host (on demand, when locationhub asks for GNSS; its
    # gnss_interface_service loads our vendorGnssAdapter.so, gnss).
    python3 $REPO/build/make-services.py $DONOR/etc/init $R/init \
        ../../../../chip_prod/etc/init/hdf_devhost.cfg:composer_host,allocator_host,user_auth_host,pin_auth_host,wifi_host,wpa_host,hostapd_host,riladapter_host,location_host \
        >/dev/null
    # Ours: the jobs and services the desktop needs (the HDI publishers, audio and Bluetooth once their bridges are up,
    # the display wake through power-shell run as a service, which gets the native token a shell lacks). Boot
    # completed is HarmonyOS init's own: it sets bootevent.boot.completed once every service's "bootevents" have
    # reported; asteroids-desktop.cfg only starts svc/bootevents.sh, which logs them (etc/bootevents.txt, below).
    install -m 644 $COMMON/init/asteroids-desktop.cfg $R/init/asteroids-desktop.cfg
    # Development aid, must not ship in a user image: asteroids_hsh runs /data/local/tmp/asteroids-hsh.sh as shell with
    # a native access token (APL system_core, ohos.permission.DUMP), which M1's root shell lacks: power-shell and
    # hidumper refuse a caller without one. ./port hsh drives it (docs/tooling.md). Leave it out: delete this line.
    install -m 644 $COMMON/init/asteroids-dev.cfg $R/init/asteroids-dev.cfg
    python3 - $R/init <<'PY'
import json, sys
# The sensors service waits for the sensor HDI (asteroids-desktop.cfg starts it when the HDI reports ready).
sensors = sys.argv[1] + "/sensors_musl.cfg"
cfg = json.load(open(sensors))
for svc in cfg["services"]:
    if svc["name"] == "sensors":
        svc.update({"disabled": 1, "start-mode": "condition"})
json.dump(cfg, open(sensors, "w"), indent=4)
graphic = sys.argv[1] + "/graphic.cfg"
cfg = json.load(open(graphic))
for svc in cfg["services"]:
    if svc["name"] == "render_service":
        svc["path"] = ["/system/bin/render_service_launcher"]
json.dump(cfg, open(graphic, "w"), indent=4)
# The app freezer (in resource_schedule_service, uid ressched) moves other apps' processes into /dev/frz's cgroups.
# Huawei's kernel allows that; Linux's v1 cgroups want root, the same uid or CAP_SYS_NICE.
rss = sys.argv[1] + "/resource_schedule_service.cfg"
cfg = json.load(open(rss))
for svc in cfg["services"]:
    if svc["name"] == "resource_schedule_service":
        svc["caps"] = sorted(set(svc.get("caps", [])) | {"SYS_NICE"})
json.dump(cfg, open(rss, "w"), indent=4)
# Preloads: the account-file HMAC and the EL5 fallback (framework), the Wi-Fi category (wifi).
for cfg_name, service, preload in (("accountmgr.cfg", None, "libsheng_account_hmac.so"),
                                   ("installs.cfg", None, "libsheng_el5_unavailable.so"),
                                   ("hdf_devhost.cfg", "wifi_host", "libsheng_wifi_category.so")):
    path = sys.argv[1] + "/" + cfg_name
    cfg = json.load(open(path))
    for svc in cfg["services"]:
        if service in (None, svc["name"]):
            svc["env"] = [{"name": "LD_PRELOAD", "value": "/system/lib64/" + preload}]
    json.dump(cfg, open(path, "w"), indent=4)
PY
    # The boot events HarmonyOS init waits for before it sets bootevent.boot.completed: every "bootevents" entry of
    # the installed services, one "<event> <service> <cfg>" per line, for svc/bootevents.sh and scripts/health.sh.
    # Nothing here sets or removes one; an event whose service can't report is dealt with in that service's config.
    mkdir -p $R/etc
    python3 - $R/init > $R/etc/bootevents.txt <<'PY'
import glob, json, os, sys
for path in sorted(glob.glob(sys.argv[1] + "/*.cfg")):
    for svc in json.load(open(path)).get("services", []):
        events = svc.get("bootevents", [])
        for event in [events] if isinstance(events, str) else events:
            print(event, svc["name"], os.path.basename(path))
PY
    [ -s $R/etc/bootevents.txt ] || { echo "services: no bootevents found in init/" >&2; exit 1; }
}
