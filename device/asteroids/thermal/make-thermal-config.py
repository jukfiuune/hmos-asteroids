#!/usr/bin/env python3
"""Writes HarmonyOS's thermal configuration for this phone from three tables (device/asteroids/thermal/):

    make-thermal-config.py sensors.tsv policy.tsv actuators.tsv <out dir>

  thermal_hdi_config.xml      for the thermal HDI: the kernel zones of sensors.tsv, polled every 5 s, each reported
                              under its policy name ("replace"); no simulated sensors (sim_tz 0).
  thermal_service_config.xml  for the thermal service (SA 3303, in powermgr): the levels of policy.tsv; per level the
                              thermal level, and the brightness cap, charge-current cap and shutdown request as
                              "node" actions on /dev/asteroids-thermal/* (svc/thermal.sh links brightness to the
                              backlight's cooling device and charge to /proc/charger/scenario_fcc, actuators.tsv;
                              shutdown is a request it confirms).
  levels.tsv                  the same levels with the values worked out (brightness: cooling-device state; charge:
                              mA; 0 = none), for svc/thermal.sh (which
                              computes the levels again, logs every action engaging and releasing, and checks the
                              devices hold what the policy asks for).

Refuses (exit 1, nothing written) when:
  - a policy sensor isn't in sensors.tsv, or a zone is a shell_* virtual NTC (only Android's daemon writes those);
  - the service config would carry any action other than thermallevel and the three node actions: no CPU/GPU caps,
    no lcd/current/process_ctrl/popup, and never the service's own shut_down (it powers off on one sample);
  - a shutdown is on a sensor other than battery, below 60 C, on more than one level, not its cluster's top level,
    or with less than 2 C of hysteresis: the donor's fallback sample in /system shuts down at 34 C, and this class of
    mistake must not build;
  - a brightness cap or charge cap below the floor in actuators.tsv (1500 of 4095, 300 mA), a brightness state
    outside the cooling device's range;
  - within a cluster, thresholds that don't rise with the level, a clear on the wrong side of its threshold, or a
    higher level that limits less than a lower one;
  - simulated sensors.
"""
import math
import os
import sys
import xml.etree.ElementTree as ET

sensors_tsv, policy_tsv, actuators_tsv, out = sys.argv[1:5]
NODE_DIR = "/dev/asteroids-thermal"
NODES = {"brightness": "brightness_cap", "charge": "charge_cap", "shutdown": "shutdown_request"}
SHUTDOWN_FLOOR = 60000      # millidegrees; Android's default is 68 C


def die(msg):
    sys.exit("thermal: " + msg)


def rows(path, n):
    for line in open(path):
        if line.strip() and not line.startswith("#"):
            f = line.rstrip("\n").split("\t")
            if len(f) != n:
                die("%s: want %d fields: %r" % (path, n, line))
            yield f


sensors = {}
for name, zone, _why in rows(sensors_tsv, 3):
    if zone.startswith("shell_"):
        die("%s maps to %s, a virtual NTC nobody writes here" % (name, zone))
    if name in sensors:
        die("%s twice in %s" % (name, sensors_tsv))
    sensors[name] = zone

act = {}
for action, kind, target, max_state, scale, release, floor, _unit in rows(actuators_tsv, 8):
    act[action] = {"kind": kind, "target": target, "max_state": max_state, "scale": scale,
                   "release": int(release), "floor": int(floor)}
if set(act) != {"brightness", "charge"}:
    die("%s must define brightness and charge, has %s" % (actuators_tsv, sorted(act)))
if act["brightness"]["kind"] != "cdev" or act["brightness"]["release"] != 0:
    die("brightness must be a cooling device released at state 0")
if act["charge"]["kind"] != "proc" or not act["charge"]["target"].startswith("/proc/charger/"):
    die("charge must be a /proc/charger node")
PANEL_MAX = 4095


def brightness_state(cap):
    a = act["brightness"]
    if not a["floor"] <= cap <= PANEL_MAX:
        die("brightness cap %d outside %d-%d" % (cap, a["floor"], PANEL_MAX))
    st = math.ceil((PANEL_MAX - cap) / int(a["scale"]))     # the panel then holds at most max - state*scale
    if st > int(a["max_state"]):
        die("brightness cap %d needs state %d, past the device's %s" % (cap, st, a["max_state"]))
    return st


def charge_ma(ma):
    a = act["charge"]
    if not a["floor"] <= ma < a["release"]:
        die("charge cap %d mA outside %d-%d" % (ma, a["floor"], a["release"] - 1))
    return ma


clusters = {}
for cluster, sensor, order, level, threshold, clear, tlevel, bright, charge, shutdown in rows(policy_tsv, 10):
    if sensor not in sensors:
        die("%s uses sensor %s, not in %s" % (cluster, sensor, sensors_tsv))
    if order not in ("asc", "desc"):
        die("%s: order %s" % (cluster, order))
    c = clusters.setdefault(cluster, {"sensor": sensor, "order": order, "levels": []})
    if c["sensor"] != sensor or c["order"] != order:
        die("%s mixes sensors or orders" % cluster)
    lv = {"level": int(level), "threshold": int(threshold), "clear": int(clear), "tlevel": int(tlevel),
          "brightness": brightness_state(int(bright)) if bright != "-" else 0,
          "charge": charge_ma(int(charge)) if charge != "-" else 0,
          "shutdown": {"-": 0, "1": 1}.get(shutdown)}
    if lv["shutdown"] is None:
        die("%s level %s: shutdown is - or 1, not %r" % (cluster, level, shutdown))
    if not 0 <= lv["tlevel"] <= 7:
        die("%s level %s: thermal level %d outside 0-7" % (cluster, level, lv["tlevel"]))
    c["levels"].append(lv)

shutdowns = []
for name, c in clusters.items():
    c["levels"].sort(key=lambda l: l["level"])
    asc = c["order"] == "asc"
    if [l["level"] for l in c["levels"]] != list(range(1, len(c["levels"]) + 1)):
        die("%s: levels must be 1..n" % name)
    prev = None
    for l in c["levels"]:
        if (l["clear"] >= l["threshold"]) if asc else (l["clear"] <= l["threshold"]):
            die("%s level %d: clear %d on the wrong side of threshold %d" % (name, l["level"], l["clear"], l["threshold"]))
        if prev:
            if (l["threshold"] <= prev["threshold"]) if asc else (l["threshold"] >= prev["threshold"]):
                die("%s level %d: threshold doesn't move past level %d's" % (name, l["level"], prev["level"]))
            for k in ("brightness", "tlevel"):          # higher state limits more
                if l[k] < prev[k]:
                    die("%s level %d limits %s less than level %d" % (name, l["level"], k, prev["level"]))
            if prev["charge"] and (not l["charge"] or l["charge"] > prev["charge"]):   # fewer mA limits more
                die("%s level %d limits charge less than level %d" % (name, l["level"], prev["level"]))
        if l["shutdown"]:
            shutdowns.append((name, c, l))
        prev = l
if len(shutdowns) > 1:
    die("shutdown on %d levels (%s); one only" % (len(shutdowns), ", ".join(s[0] for s in shutdowns)))
for name, c, l in shutdowns:
    if c["sensor"] != "battery" or c["order"] != "asc":
        die("%s: shutdown only on a rising battery temperature, not %s/%s" % (name, c["sensor"], c["order"]))
    if l["threshold"] < SHUTDOWN_FLOOR:
        die("%s: shutdown at %d m°C, below the %d floor" % (name, l["threshold"], SHUTDOWN_FLOOR))
    if l is not c["levels"][-1]:
        die("%s: shutdown must be the cluster's top level" % name)
    if l["threshold"] - l["clear"] < 2000:
        die("%s: shutdown needs at least 2 C of hysteresis" % name)

# The HDI's configuration.
hdi = ET.Element("thermal", version="asteroids-2", product="asteroids")
ET.SubElement(ET.SubElement(hdi, "base"), "item", tag="sim_tz", value="0")
group = ET.SubElement(ET.SubElement(hdi, "polling", name="thermal"), "group", name="actual", interval="5000")
for name, zone in sensors.items():
    ET.SubElement(group, "thermal_zone", type=zone, replace=name)
tracing = ET.SubElement(hdi, "tracing", outpath="/data/log/thermal/thermal-log")
node = ET.SubElement(tracing, "node")
ET.SubElement(node, "title", name="battery_psy")
ET.SubElement(node, "value", path="sys/class/power_supply/battery/temp")

# The service's configuration.
srv = ET.Element("thermal", version="asteroids-2", product="asteroids")
base = ET.SubElement(srv, "base")
ET.SubElement(base, "item", tag="history_temp_count", value="10")
ET.SubElement(base, "item", tag="temperature_query_enum", value=",".join(sensors))
ET.SubElement(base, "item", tag="sim_tz", value="0")
lvx = ET.SubElement(srv, "level")
for name, c in clusters.items():
    attrs = {"name": name, "sensor": c["sensor"]}
    if c["order"] == "desc":
        attrs["desc"] = "1"
    sc = ET.SubElement(lvx, "sensor_cluster", attrs)
    for l in c["levels"]:
        ET.SubElement(sc, "item", level=str(l["level"]), threshold=str(l["threshold"]), threshold_clr=str(l["clear"]))
st = ET.SubElement(srv, "state")
ET.SubElement(st, "item", name="screen")
ET.SubElement(st, "item", name="charge")
acts = ET.SubElement(srv, "action")
ET.SubElement(acts, "item", name="thermallevel", event="1")
# Node actions; the service writes only when the value changes. Brightness (a state) and shutdown: the max any cluster
# asks for, the most limiting; with none asking, 0 (no cap, no request). Charge (mA): strict, the min any cluster asks
# for; with none asking, the release value (no scenario cap).
FALLBACK = {"brightness": 0, "charge": act["charge"]["release"], "shutdown": 0}
for key, item in NODES.items():
    a = {"name": item, "protocol": "node", "param": "%s/%s|%d" % (NODE_DIR, key, FALLBACK[key]), "event": "1"}
    if key == "charge":
        a["strict"] = "1"
    ET.SubElement(acts, "item", a)
pol = ET.SubElement(srv, "policy")
for name, c in clusters.items():
    for l in c["levels"]:
        cfg = ET.SubElement(pol, "config", name=name, level=str(l["level"]))
        ET.SubElement(cfg, "thermallevel").text = str(l["tlevel"])
        for key, item in NODES.items():
            if l[key]:
                ET.SubElement(cfg, item).text = str(l[key])

# Guards on what was built, not only on the input.
allowed = {"thermallevel"} | set(NODES.values())
declared = {i.get("name"): i for i in srv.find("action")}
used = {e.tag for cfg in srv.find("policy") for e in cfg}
if set(declared) != allowed or not used <= allowed:
    die("service config would carry actions %s / %s; allowed: %s" % (sorted(declared), sorted(used), sorted(allowed)))
for key, item in NODES.items():
    i = declared[item]
    want = ("%s/%s|%d" % (NODE_DIR, key, FALLBACK[key]), "1" if key == "charge" else None)
    if i.get("protocol") != "node" or (i.get("param"), i.get("strict")) != want:
        die("action %s must be a node action on %s, strict %s" % (item, want[0], want[1]))
for cfg in srv.find("policy"):
    for e in cfg:
        if e.attrib:
            die("%s level %s: action %s carries conditions %s" % (cfg.get("name"), cfg.get("level"), e.tag, e.attrib))
        if e.tag == "shutdown_request":
            c = clusters[cfg.get("name")]
            l = c["levels"][int(cfg.get("level")) - 1]
            if c["sensor"] != "battery" or l["threshold"] < SHUTDOWN_FLOOR:
                die("shutdown request on %s level %s" % (cfg.get("name"), cfg.get("level")))
for sc in srv.find("level"):
    for s in sc.get("sensor").split(","):
        if s not in sensors:
            die("cluster %s reads %s, not mapped" % (sc.get("name"), s))
for z in hdi.iter("thermal_zone"):
    if z.get("type").startswith("shell_") or z.get("type") not in sensors.values():
        die("HDI would read zone %s" % z.get("type"))
if hdi.find("base/item").get("value") != "0" or srv.find("base/item[@tag='sim_tz']").get("value") != "0":
    die("simulated sensors")

os.makedirs(out, exist_ok=True)
for tree, name in ((hdi, "thermal_hdi_config.xml"), (srv, "thermal_service_config.xml")):
    ET.indent(tree)
    ET.ElementTree(tree).write("%s/%s" % (out, name), encoding="UTF-8", xml_declaration=True)
with open("%s/levels.tsv" % out, "w") as f:
    f.write("# Generated by make-thermal-config.py: per level, brightness cooling-device state and charge cap in mA (0 = none),\n# charge release %d. Read by svc/thermal.sh.\n" % act["charge"]["release"])
    f.write("# cluster\tsensor\torder\tlevel\tthreshold\tclear\tthermallevel\tbrightness\tcharge\tshutdown\n")
    for name, c in clusters.items():
        for l in c["levels"]:
            f.write("\t".join(map(str, (name, c["sensor"], c["order"], l["level"], l["threshold"], l["clear"],
                                        l["tlevel"], l["brightness"], l["charge"], l["shutdown"]))) + "\n")
n_act = sum(1 for c in clusters.values() for l in c["levels"] if l["brightness"] or l["charge"] or l["shutdown"])
print("thermal: %d sensors, %d clusters, active (%d levels with limits; shutdown at %s)" % (
    len(sensors), len(clusters), n_act,
    ", ".join("%s %d C" % (s[0], s[2]["threshold"] // 1000) for s in shutdowns) or "none"))
