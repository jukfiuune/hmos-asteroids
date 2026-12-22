#!/usr/bin/env python3
"""Packs a directory tree into a tar for mkfs.erofs --tar=f, so the image doesn't depend on the build machine:

    tree-tar.py [--mtime=<s>] <tree> <out.tar> [<labels.txt> <prefix>]

Entries are sorted by path (mkfs.erofs lays out a directory tree in readdir order, which differs between file
systems), owners are root and times 0, or --mtime. labels.txt ("<label> <path>" lines, paths relative to <prefix> in the tree) is
stored as each file's security.selinux xattr (PAX SCHILY.xattr), which needs no root, unlike setfattr.
"""
import os
import sys
import tarfile

mtime = 0
if sys.argv[1].startswith("--mtime="):
    mtime = int(sys.argv.pop(1)[8:])
root, out = sys.argv[1], sys.argv[2]
labels = {}
if len(sys.argv) > 3:
    for line in open(sys.argv[3]):
        label, path = line.split()
        labels[os.path.normpath(os.path.join(sys.argv[4], path))] = label
paths = sorted(os.path.relpath(os.path.join(dp, n), root) for dp, dns, fns in os.walk(root) for n in dns + fns)
missing = set(labels) - set(paths)
if missing:
    sys.exit("labelled but not in the tree: " + ", ".join(sorted(missing)))
with tarfile.open(out, "w", format=tarfile.PAX_FORMAT) as tar:
    for p in paths:
        info = tar.gettarinfo(os.path.join(root, p), p)
        info.uid = info.gid = 0
        info.uname = info.gname = ""
        info.mtime = mtime
        if p in labels:
            info.pax_headers = {"SCHILY.xattr.security.selinux": labels[p]}
        if info.isreg():
            with open(os.path.join(root, p), "rb") as f:
                tar.addfile(info, f)
        else:
            tar.addfile(info)
print("%s: %d entries, %d labelled" % (out, len(paths), len(labels)))
