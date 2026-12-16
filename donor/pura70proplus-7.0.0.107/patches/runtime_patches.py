#!/usr/bin/env python3
"""The donor patches applied on the phone at run time, checked at build time against the donor.

    runtime_patches.py <donor x/ directory> [repo]

Two patches are applied on the phone rather than in the build: the container engine plugin's veth name and iptables
chain patch (common/boot/prep.d/65-anco.sh, a copy patched in /hmos-ram and bound over the library) and the Wi-Fi
HAL's country code function (platform/qcom/wifi/sheng/country_code_v134.c, patched in wifi_host's memory). This table
holds what they expect and write; the phone-side code carries the same bytes. Run at build time (the boot and wifi
components) and by ./port check, it fails when the donor file is not the one the table was made for (sha256, and the
old bytes at each site, whose surroundings must occur once) or when the phone-side code no longer carries the table's
bytes. It changes nothing; when and how the phone applies them is unchanged.
"""
import hashlib
import os
import re
import struct
import sys


def elf_offset(data, va):
    phoff, = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIQQQQ", data, phoff + i * phentsize)
        if p_type == 1 and p_vaddr <= va < p_vaddr + p_filesz:
            return va - p_vaddr + p_offset
    return -1

# name: donor path (under x/), its sha256, where the phone-side code is, and the patches as (file offset, old, new);
# offsets are file offsets (65-anco.sh writes the file with dd), or ("va") for the in-memory patch the offset from
# the library's first mapping, which is the virtual address (its first LOAD maps file offset 0 at 0): file offset
# 0x6fe0 here. A site is accepted when the old bytes are there and the 32 bytes around it (8 before) occur once.
RUNTIME = {
    "librgm_engine_plugin_server.z.so": {
        "donor": "system/system/lib64/librgm_engine_plugin_server.z.so",
        "sha256": "00d5239584ff4010135d3b7069daab5c887e2f44b18c3da3e4508210c69315a9",
        "code": "common/boot/prep.d/65-anco.sh",
        "patches": [
            # CheckRgmNetParaLegality / DeleteRgmNetwork: the veth name loops' "cset wN, lo" -> "mov wN, #1".
            (0x5ba98, "f5279f1a", "35008052"),
            (0x84edc, "f6279f1a", "36008052"),
            (0x84fe4, "f5279f1a", "35008052"),
            # iptables chain prefixes: rgm_nat_POSTRT -> rgm_nat_POST, rgm_ula_nat_POSTRT -> rgm_ula_POST,
            # ttl_mod_FORWARD -> ttl_mod_FWD (and its copied length 30 = 15 << 1 -> 22 = 11 << 1).
            (0x219da, "5254", "0000"),
            (0x219e5, "6e61745f504f5354525400", "504f535400000000000000"),
            (0x21af5, "464f525741524400", "4657440000000000"),
            (0x85808, "c9038052", "c9028052"),
        ],
    },
    "libwifi_hal_hw.z.so": {
        "donor": "vendor/lib64/libwifi_hal_hw.z.so",
        "sha256": "5350feef443084251019d114facb5db706658c7cc4ddba164a90d571e3212276",
        "code": "platform/qcom/wifi/sheng/country_code_v134.c",
        "va": True,
        "patches": [
            # SetCountryCodeCommand: adrp x15, ...; ldr x15, [x15, #3760] -> mov w0, #0; ret
            (0x7fe0, "8f0000d0ef5947f9", "00008052c0035fd6"),
        ],
    },
}


def from_65_anco(text):
    m = re.search(r'^EPATCH="([^"]*)"', text, re.M)
    if not m:
        return None
    out = []
    for p in m.group(1).split():
        o, old, new = p.split(":")
        out.append((int(o, 16), old, new))
    return out


def from_country_code(text):
    off = re.search(r"#define SET_COUNTRY_CODE (0x[0-9a-f]+)", text)
    exp = re.search(r"expected\[2\] = \{(0x[0-9a-f]+), (0x[0-9a-f]+)\}", text)
    pat = re.search(r"patch\[2\] = \{(0x[0-9a-f]+), (0x[0-9a-f]+)\}", text)
    if not (off and exp and pat):
        return None
    words = lambda m: struct.pack("<II", int(m.group(1), 16), int(m.group(2), 16)).hex()
    return [(int(off.group(1), 16), words(exp), words(pat))]


CARRIERS = {"common/boot/prep.d/65-anco.sh": from_65_anco, "platform/qcom/wifi/sheng/country_code_v134.c": from_country_code}


def check(x, repo):
    """{name: [problems]}; empty lists when all is well."""
    res = {}
    for name, e in RUNTIME.items():
        problems = []
        path = os.path.join(x, e["donor"])
        data = open(path, "rb").read() if os.path.isfile(path) else b""
        if hashlib.sha256(data).hexdigest() != e["sha256"]:
            problems.append("donor %s is not the build the table was made for (sha256)" % e["donor"])
        for site, old, new in e["patches"]:
            off = elf_offset(data, site) if e.get("va") and data else site
            o, n = bytes.fromhex(old), bytes.fromhex(new)
            if len(o) != len(n):
                problems.append("%#x: old and new differ in length" % off)
            if data[off:off + len(o)] != o:
                problems.append("%#x: donor has %s, expected %s" % (off, data[off:off + len(o)].hex(), old))
            around = data[max(off - 8, 0):off + max(24, len(o))]
            if data.count(around) != 1:
                problems.append("%#x: the bytes around the site occur %d times in the donor" % (off, data.count(around)))
        carried = CARRIERS[e["code"]](open(os.path.join(repo, e["code"])).read())
        if carried != e["patches"]:
            problems.append("%s carries %s, the table has %s" % (e["code"], carried, e["patches"]))
        res[name] = problems
    return res


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    repo = sys.argv[2] if len(sys.argv) == 3 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(
        os.path.abspath(__file__)))))
    failed = False
    for name, problems in check(sys.argv[1], repo).items():
        for p in problems:
            print("%s: %s" % (name, p), file=sys.stderr)
            failed = True
    if failed:
        sys.exit("runtime patches: the donor or the phone-side code no longer matches the table")
    print("runtime patches: %s match the donor" % ", ".join(RUNTIME))
