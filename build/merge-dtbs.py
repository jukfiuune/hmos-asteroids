#!/usr/bin/env python3
"""Runs LineageOS's merge_dtbs.py (unchanged) with its two input folders read in a recorded order.

    merge-dtbs.py <merge_dtbs.py> <order.txt> --base <dir> --techpack <dir> --out <dir> [...]

merge_dtbs.py walks its folders with os.walk, whose order is the file system's directory order, and that order
decides how overlays are applied (fragment numbers, phandles). Here each folder's files are given to it in the order
listed in order.txt ([base] and [techpack] sections, file names): the same blobs give the same result anywhere.
"""
import importlib.util
import os
import sys

script, order_file, args = sys.argv[1], sys.argv[2], sys.argv[3:]
order, section = {}, None
for line in open(order_file):
    line = line.strip()
    if not line or line.startswith("#"):
        continue
    if line.startswith("["):
        section = line.strip("[]")
        order[section] = []
    else:
        order[section].append(line)
folders = {os.path.realpath(args[args.index(flag) + 1]): name for flag, name in (("--base", "base"), ("--techpack", "techpack"))}
real_walk = os.walk


def walk(top, *a, **kw):
    name = folders.get(os.path.realpath(top))
    if name is None:
        yield from real_walk(top, *a, **kw)
        return
    found = {}
    for root, dirs, files in real_walk(top):
        for f in files:
            if os.path.splitext(f)[1] in (".dtb", ".dtbo"):
                if f in found:
                    sys.exit("merge-dtbs: %s twice in %s" % (f, top))
                found[f] = root
    missing, extra = set(order[name]) - set(found), set(found) - set(order[name])
    if missing or extra:
        sys.exit("merge-dtbs: %s differs from %s [%s]: missing %s, not listed %s"
                 % (top, order_file, name, sorted(missing), sorted(extra)))
    for f in order[name]:
        yield found[f], [], [f]


os.walk = walk
spec = importlib.util.spec_from_file_location("merge_dtbs", script)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
sys.argv = [script] + args
mod.main()
