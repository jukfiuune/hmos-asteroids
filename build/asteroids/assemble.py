#!/usr/bin/env python3
"""Lays out the asteroids partition's tree from the components' manifests (build/build-asteroids.sh).

    assemble.py <components dir> <tree> <labels out> <component>...

Each manifest line is "d <mode> <path>", "f <mode> <path> <sha256>" or "l 777 <path> <target>", optionally followed
by "label=<SELinux label>". A directory may come from several components (with the same mode); a file or link from
one only. Files are copied from <components dir>/<component>/root and checked against their sha256. The labels go to
<labels out> as "<label> <path>" for tree-tar.py.
"""
import hashlib
import os
import shutil
import sys

cdir, tree, labels_out, comps = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
entries = {}
for c in comps:
    for line in open(os.path.join(cdir, c, "manifest")):
        f = line.split()
        label = f.pop()[6:] if f[-1].startswith("label=") else None
        kind, mode, path, rest = f[0], int(f[1], 8), f[2], f[3:]
        e = (kind, mode, rest[0] if rest else None, label, c)
        old = entries.get(path)
        if old:
            if kind == "d" and old[0] == "d" and old[1] == mode and old[3] == label:
                continue
            sys.exit("%s: from %s (%s %o) and %s (%s %o)" % (path, old[4], old[0], old[1], c, kind, mode))
        entries[path] = e

if os.path.lexists(tree):
    shutil.rmtree(tree)
os.makedirs(tree)
labels = []
for path in sorted(entries):
    kind, mode, arg, label, c = entries[path]
    dst = os.path.join(tree, path)
    parent = os.path.dirname(path)
    if parent and parent not in entries:
        sys.exit("%s: its directory is in no manifest" % path)
    if kind == "d":
        os.mkdir(dst)  # its mode is set at the end, once everything below it is in place
    elif kind == "l":
        os.symlink(arg, dst)
    else:
        src = os.path.join(cdir, c, "root", path)
        data = open(src, "rb").read()
        if hashlib.sha256(data).hexdigest() != arg:
            sys.exit("%s changed since %s was built" % (src, c))
        with open(dst, "wb") as out:
            out.write(data)
        os.chmod(dst, mode)
    if label:
        labels.append("%s %s\n" % (label, path))
for path in sorted(entries, reverse=True):
    if entries[path][0] == "d":
        os.chmod(os.path.join(tree, path), entries[path][1])
with open(labels_out, "w") as out:
    out.writelines(labels)
print("%s: %d paths from %d components, %d labelled" % (tree, len(entries), len(comps), len(labels)))
