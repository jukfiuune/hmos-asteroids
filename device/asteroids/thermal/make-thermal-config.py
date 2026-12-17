#!/usr/bin/env python3
"""Writes HarmonyOS's thermal configuration for this phone from two tables (device/asteroids/thermal/):

    make-thermal-config.py sensors.tsv policy.tsv <out dir>

  thermal_hdi_config.xml      for the thermal HDI: the kernel zones of sensors.tsv, polled every 5 s, each reported
                              under its policy name ("replace"); no simulated sensors (sim_tz 0).
  thermal_service_config.xml  for the thermal service (SA 3303, in powermgr): the levels of policy.tsv, each with the
                              thermal level as its only action.

Refuses (exit 1, nothing written) when: a policy sensor isn't in sensors.tsv; a zone is a shell_* virtual NTC; a
policy row asks for an action other than the thermal level; the written service config contains any other action.
These are the observe-only guards: the donor's own policy is encrypted and the fallback in /system is OpenHarmony's
sample, which shuts the phone down at 34 C on its simulated sensors, so this file has to be the one that is read
(prep.d/30-configs.sh binds it over every path the service and the HDI look in).
"""
import sys
import xml.etree.ElementTree as ET

sensors_tsv, policy_tsv, out = sys.argv[1], sys.argv[2], sys.argv[3]


def rows(path, n):
    for line in open(path):
        if line.strip() and not line.startswith("#"):
            f = line.rstrip("\n").split("\t")
            if len(f) < n:
                sys.exit("%s: short line: %r" % (path, line))
            yield f


sensors = {}
for name, zone, _why in rows(sensors_tsv, 3):
    if zone.startswith("shell_"):
        sys.exit("thermal: %s maps to %s, a virtual NTC nobody writes here" % (name, zone))
    if name in sensors:
        sys.exit("thermal: %s twice in %s" % (name, sensors_tsv))
    sensors[name] = zone

clusters = {}
for cluster, sensor, order, level, threshold, clear, tlevel in rows(policy_tsv, 7):
    if sensor not in sensors:
        sys.exit("thermal: %s uses sensor %s, not in %s" % (cluster, sensor, sensors_tsv))
    if order not in ("asc", "desc"):
        sys.exit("thermal: %s: order %s" % (cluster, order))
    c = clusters.setdefault(cluster, {"sensor": sensor, "order": order, "levels": []})
    if c["sensor"] != sensor or c["order"] != order:
        sys.exit("thermal: %s mixes sensors or orders" % cluster)
    c["levels"].append((int(level), int(threshold), int(clear), int(tlevel)))

# The HDI's configuration.
hdi = ET.Element("thermal", version="asteroids-1", product="asteroids")
ET.SubElement(ET.SubElement(hdi, "base"), "item", tag="sim_tz", value="0")
group = ET.SubElement(ET.SubElement(hdi, "polling", name="thermal"), "group", name="actual", interval="5000")
for name, zone in sensors.items():
    ET.SubElement(group, "thermal_zone", type=zone, replace=name)
tracing = ET.SubElement(hdi, "tracing", outpath="/data/log/thermal/thermal-log")
node = ET.SubElement(tracing, "node")
ET.SubElement(node, "title", name="battery_psy")
ET.SubElement(node, "value", path="sys/class/power_supply/battery/temp")

# The service's configuration.
srv = ET.Element("thermal", version="asteroids-1", product="asteroids")
base = ET.SubElement(srv, "base")
ET.SubElement(base, "item", tag="history_temp_count", value="10")
ET.SubElement(base, "item", tag="temperature_query_enum", value=",".join(sensors))
ET.SubElement(base, "item", tag="sim_tz", value="0")
lv = ET.SubElement(srv, "level")
for name, c in clusters.items():
    attrs = {"name": name, "sensor": c["sensor"]}
    if c["order"] == "desc":
        attrs["desc"] = "1"
    sc = ET.SubElement(lv, "sensor_cluster", attrs)
    for level, threshold, clear, _t in sorted(c["levels"]):
        ET.SubElement(sc, "item", level=str(level), threshold=str(threshold), threshold_clr=str(clear))
st = ET.SubElement(srv, "state")
ET.SubElement(st, "item", name="screen")
ET.SubElement(st, "item", name="charge")
ET.SubElement(ET.SubElement(srv, "action"), "item", name="thermallevel", event="1")
pol = ET.SubElement(srv, "policy")
for name, c in clusters.items():
    for level, _th, _cl, tlevel in sorted(c["levels"]):
        cfg = ET.SubElement(pol, "config", name=name, level=str(level))
        ET.SubElement(cfg, "thermallevel").text = str(tlevel)

# Guards on what was built, not only on the input.
actions = {i.get("name") for i in srv.find("action")}
used = {e.tag for cfg in srv.find("policy") for e in cfg}
if actions != {"thermallevel"} or used != {"thermallevel"}:
    sys.exit("thermal: service config would carry actions %s / %s: observe-only allows thermallevel alone"
             % (sorted(actions), sorted(used)))
for sc in srv.find("level"):
    for s in sc.get("sensor").split(","):
        if s not in sensors:
            sys.exit("thermal: cluster %s reads %s, not mapped" % (sc.get("name"), s))
for z in hdi.iter("thermal_zone"):
    if z.get("type").startswith("shell_") or z.get("type") not in sensors.values():
        sys.exit("thermal: HDI would read zone %s" % z.get("type"))
if hdi.find("base/item").get("value") != "0" or srv.find("base/item[@tag='sim_tz']").get("value") != "0":
    sys.exit("thermal: simulated sensors")

for tree, name in ((hdi, "thermal_hdi_config.xml"), (srv, "thermal_service_config.xml")):
    ET.indent(tree)
    ET.ElementTree(tree).write("%s/%s" % (out, name), encoding="UTF-8", xml_declaration=True)
print("thermal: %d sensors, %d clusters, observe-only" % (len(sensors), len(clusters)))
