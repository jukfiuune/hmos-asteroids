# init/: the HarmonyOS service set, from the donor's configs (build/make-services.py, "critical" removed), with our
# changes, and asteroids-desktop.cfg. init/ stays root-only (0700), as in the images built so far.
SRC="build/make-services.py donor/pura70proplus-7.0.0.107/base-services.txt donor/pura70proplus-7.0.0.107/desktop-services.txt
     donor/pura70proplus-7.0.0.107/ondemand-services.txt common/init/asteroids-desktop.cfg common/init/asteroids-dev.cfg
     device/asteroids/sched/cpuset-groups.tsv device/asteroids/sched/apply-cpuset-groups.py"
# Services that keep the donor's "critical" setting ([1, count, seconds]: init reboots the phone when one crashes
# that often), as the donor has them: all [1, 4, 240] except samgr [1, 1, 60] and hdf_devmgr [1, 4, 60]. A boot loop
# they cause is recovered over the cable without hands (shown 2026-12-17): M1's shell answers about 10 s into every
# boot, before the handoff, and stays up after it; scripts/rescue-hold.sh touches /data/asteroids/hold, the next boot
# stops in M1, write-super.sh puts the previous image back (docs/boot.md, "Boot loop"). Left non-critical:
# render_service (GPU bugs), accountmgr (our HMAC preload), storage_daemon and storage_manager (while the storage work
# goes on). Every service whose setting is removed or kept is listed in etc/critical-stripped.txt;
# svc/service-watch.sh logs every unexpected exit either way. Empty this list to strip them all again.
export ASTEROIDS_CRITICAL="samgr,foundation,appspawn,accesstoken_service,param_watcher,hdf_devmgr,privacy_service,concurrent_task_service"
# make-services.py, keeping its "critical" lines in etc/critical-stripped.txt (a failure still stops the build).
ms() {
    python3 $REPO/build/make-services.py "$@" > $R/etc/.make-services.out || { cat $R/etc/.make-services.out >&2; exit 1; }
    grep -E " (no longer|stays) critical" $R/etc/.make-services.out >> $R/etc/critical-stripped.txt || true
    rm -f $R/etc/.make-services.out
}
build() {
    mkdir -p $R/init $R/etc
    : > $R/etc/critical-stripped.txt
    chmod 700 $R/init
    # The base set (base-services.txt): render_service (graphic.cfg, pointed at our launcher below), samgr,
    # hdf_devmgr, hilogd, param_watcher and the boot animation.
    ms $DONOR/etc/init $R/init $(cat $DONORDIR/base-services.txt)
    # Desktop services: the donor's configs for the framework (foundation and what it needs), "critical" removed.
    # init.sched.cfg has no services: it makes the cpuset/cpuctl groups resource_schedule_service moves processes
    # into (top-app, foreground, background on cores 0-3...); without it every task stayed in the root group, on all
    # cores. Its Kirin-only writes (DDR and GPU devfreq nodes, cgroup_id, cpu.top_task) just fail here.
    # The last line, file_monitor_service.cfg (gaps.md A10), is the file indexer Files' category views query: its boot
    # job makes its own and index_insert_service's folders (/data/service/el{1,2}/public/file_monitor_service) and
    # starts it; it scans Docs once and then follows changes with fanotify (CONFIG_FANOTIFY, common/kernel/harmony.config).
    # The line after it (gaps.md H2, pass 2; ranked in docs/framework.md): accessibility (SA 801, starts at boot, makes
    # its barrierfree folders), and six jobs-only configs that make the folders their services expect: screenlock's
    # (the SA runs in foundation), the ark AOT cache and profile (appspawn checked for them on every app start), eth,
    # vpn, the musl namespace config, companiondeviceauth. aps_manager (65958) stays out: it changes per-app resolution
    # and frame rate (a display path tuned for Kirin), unlike these it is not passive. scripts/health.sh checks each.
    # anco_audio.cfg (gaps.md L23), in the container line: the container's sound. Its job, on
    # hmos_fusion_mgr.ctl.state=true (the container started), makes rgm_hmos/uds/anco_audio and starts /system/bin/anco_audio,
    # which serves the guest audio HAL's sockets (audio_media.sock, ...) with one host AudioRenderer/AudioCapturer per stream.
    # Without the folder the guest's libuds_channel fails realpath (-522) and every Android app is silent.
    ms $DONOR/etc/init $R/init $(cat $DONORDIR/desktop-services.txt)
    # Its cpuset lists, mapped to this SoC (device/asteroids/sched/cpuset-groups.tsv: render_service's frame threads
    # on gold + prime; the rest as the donor has them). cgroups.sh replays this file at boot.
    python3 $DEVICE/sched/apply-cpuset-groups.py $DEVICE/sched/cpuset-groups.tsv $R/init/init.sched.cfg
    # Every donor config whose services are all on-demand (ondemand-services.txt): they start only when something
    # asks for them, and without a config the caller waits out a load timeout ("process:... not exist").
    # el5_filekey_manager is left out on purpose (framework: the EL5 fallback). hiview_upload and
    # hiviewcare_manager_service are left out on purpose: they upload hiview's logs and events to Huawei
    # (etc/hiview/upload_config.json), and nothing of this phone's goes there.
    # trusted_ring_service (SA 65936) is left out on purpose (gaps.md H8): it blocks 65 s in Huawei's TEE client
    # (cadaemon/teecd, absent: Qualcomm TEE) on every start, so samgr's start timer fires and hiview dumps sysrq w/l;
    # the Huawei-account trust ring it serves can't work here, and its callers get samgr's not-found at once. To put it
    # back, add its line to ondemand-services.txt. dcm_service (SA 65866) blocks the same way but stays in: without it
    # huks_service's attestation path retries a 3 s load of it and stalls the keystore (measured 2026-12-21).
    ms $DONOR/etc/init $R/init $(cat $DONORDIR/ondemand-services.txt)
    # HDF hosts: the display pair, the donor's user_auth_host, which loads sheng's software user-auth driver
    # (useriam), pin_auth_host (the donor's PIN driver over our software PIN backend, pinauth), and the Wi-Fi hosts
    # (wifi_host for the WLAN HDI, wpa_host and hostapd_host on demand), the RIL host (riladapter_host: the telephony
    # HDI over the modem's AT channel) and location_host (on demand, when locationhub asks for GNSS; its
    # gnss_interface_service loads our vendorGnssAdapter.so, gnss).
    ms $DONOR/etc/init $R/init \
        ../../../../chip_prod/etc/init/hdf_devhost.cfg:composer_host,allocator_host,user_auth_host,pin_auth_host,wifi_host,wpa_host,hostapd_host,riladapter_host,location_host
    # Ours: the jobs and services the desktop needs (the HDI publishers, audio and Bluetooth once their bridges are up,
    # the display wake through power-shell run as a service, which gets the native token a shell lacks). Boot
    # completed is HarmonyOS init's own: it sets bootevent.boot.completed once every service's "bootevents" have
    # reported; asteroids-desktop.cfg only starts svc/bootevents.sh, which logs them (etc/bootevents.txt, below).
    # Its post-init job makes the memory manager's groups (perf_critical, perf_sensitive, stratovirt, Camera) with the
    # donor's own values: memmgrservice.cfg makes them before it mounts /dev/memcg, so the mount hid them (gaps.md D5).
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
# msdp looks for the motion HDI once, when it starts, and refuses every motion for the boot without it (gaps L20):
# it starts when native_motion_hdi_publisher reports, registered or failed (asteroids-desktop.cfg), not in its own boot
# job; if the publisher never reports (hung, crashed before it could), SceneBoard's finish (~25 s) starts it anyway,
# without motions (health.sh says so). msdp has no boot events: starting it late cannot hold up boot completion.
msdp = sys.argv[1] + "/msdp_musl.cfg"
cfg = json.load(open(msdp))
for job in cfg["jobs"]:
    job["cmds"] = [c for c in job["cmds"] if c != "start msdp"]
for svc in cfg["services"]:
    if svc["name"] == "msdp":
        svc.update({"disabled": 1, "start-mode": "condition"})
json.dump(cfg, open(msdp, "w"), indent=4)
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
# Preloads: the account-file HMAC and the EL5 fallback (framework), the Wi-Fi category and the
# firmware's roams (wifi).
for cfg_name, service, preload in (("accountmgr.cfg", None, "libsheng_account_hmac.so"),
                                   ("installs.cfg", None, "libsheng_el5_unavailable.so"),
                                   ("hdf_devhost.cfg", "wifi_host", "libsheng_wifi_category.so"),
                                   ("hdf_devhost.cfg", "wpa_host", "libasteroids_wpa_roam_auth.so")):
    path = sys.argv[1] + "/" + cfg_name
    cfg = json.load(open(path))
    for svc in cfg["services"]:
        if service in (None, svc["name"]):
            svc["env"] = [{"name": "LD_PRELOAD", "value": "/system/lib64/" + preload}]
    json.dump(cfg, open(path, "w"), indent=4)
PY
    # hiview (desktop-services.txt: hiview, hiview_engine, hiview_broker): the event and fault store (hisysevent
    # sockets, faultlogger reports from faultloggerd's crash files, freeze detection), local only. Huawei's
    # telemetry plugins are emptied (CHR, radar, BLE receiver, xperf, xpower: they collect for upload), and the
    # event store's total is capped at 256 MiB (the donor's 2 GiB; daily limits unchanged).
    mkdir -p $R/system/etc/hiview
    for f in communicationchr communicationradar blerecv xperf xpowerservice; do
        [ -f $DONOR/etc/hiview/${f}_plugin_config ] || { echo "services: no hiview ${f}_plugin_config" >&2; exit 1; }
        printf 'plugins:0\npipelines:0\n' > $R/system/etc/hiview/${f}_plugin_config
    done
    python3 - $DONOR/etc/hiview/storage_threshold.json $R/system/etc/hiview/storage_threshold.json <<'PY'
import json, sys
cfg = json.load(open(sys.argv[1]))
n = 0
for mode in cfg.values():
    if isinstance(mode, dict) and "maxTotalSize" in mode:
        mode["maxTotalSize"] = min(mode["maxTotalSize"], 256 << 20); n += 1
if not n:
    sys.exit("services: no maxTotalSize in storage_threshold.json")
json.dump(cfg, open(sys.argv[2], "w"), indent=4)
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
