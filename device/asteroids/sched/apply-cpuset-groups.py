#!/usr/bin/env python3
"""Applies cpuset-groups.tsv to init.sched.cfg (in place): apply-cpuset-groups.py <cpuset-groups.tsv> <init.sched.cfg>

Each group's "write /dev/cpuset/<group>/cpuset.cpus <cpus>" must carry the table's donor value; it becomes the
table's value here. A group in one and not the other, or a donor value that differs, stops the build."""
import re
import sys

table, cfg = sys.argv[1:3]
rows = {}
for line in open(table):
    if line.startswith("#") or not line.strip():
        continue
    f = line.rstrip("\n").split("\t")
    rows[f[0]] = (f[1], f[2])
text = open(cfg).read()
pat = re.compile(r'"write /dev/cpuset/(?:([\w-]+)/)?cpuset\.cpus ([\d,-]+)"')
seen, changed = set(), []


def sub(m):
    group = m.group(1) or "(root)"
    if group not in rows:
        sys.exit(f"{cfg}: cpuset group {group} not in {table}")
    donor, here = rows[group]
    if m.group(2) != donor:
        sys.exit(f"{cfg}: {group} is {m.group(2)}, the table expects the donor's {donor}")
    seen.add(group)
    if here != donor:
        changed.append(f"{group} {donor} -> {here}")
    return m.group(0).replace(f"cpuset.cpus {donor}", f"cpuset.cpus {here}")


text = pat.sub(sub, text)
missing = set(rows) - seen
if missing:
    sys.exit(f"{cfg}: no cpuset.cpus write for {', '.join(sorted(missing))}")
open(cfg, "w").write(text)
print(f"cpuset groups: {len(seen)}; changed: {', '.join(changed) or 'none'}")
