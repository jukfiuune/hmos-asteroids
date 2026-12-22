#!/usr/bin/env python3
"""Android container: lets Play services update itself (docs/gaps.md Q15).

    patch-guest-services.py <the guest image's services.jar> <out.jar>

InstallPackageHelper.preparePackage refuses a package whose name is that of an existing shared library. The guest's build
asks getSharedLibraryInfos, which knows every library; Play services declares a dynamic one of its own name, so each of
its updates failed. AOSP android-16.0.0_r4 asks getStaticLibraryInfos (static libraries by declaring package), which this
build has too, with the same signature. The one byte below makes the call that one. Everything around it is unchanged,
and a package named like a static library is still refused.

The other bytes keep the dex's checksums. ART ties precompiled code to a dex by the jar's CRC-32 and by the SHA-1 field
of the dex header; here that is the code of services.jar and of every jar after it on the system server's class path. With
another CRC-32 the guest would drop all of it, and with another SHA-1 field ART aborts, so the guest doesn't boot
(OatFileBase::Setup; tried). So the refusal's own message, used nowhere else, now names the static library, with 8
characters chosen so that the CRC-32 stays 06ceffcf; the Adler-32 is the new content's; and the SHA-1 field stays as it was,
which makes it the original dex's, not this one's. The precompiled code stays right for the changed dex: preparePackage isn't
in it (oatdump: code size 0), it is interpreted from the dex.
"""
import hashlib
import sys
import zipfile
import zlib

IN = "8bbfc411b72f66a539f2bbb8086a77c08bca7d19c78ad3025e35176b96d1dc6a"  # BRE-AL80 104.5.5.111 (SP3)
DEX = "classes3.dex"
PATCH = [  # offset in classes3.dex, old, new
    (0x168C9A, "6e209e3e6400", "6e209f3e6400"),  # preparePackage+0x915: getSharedLibraryInfos -> getStaticLibraryInfos
    (0x8, "bb386702", "193700cc"),               # Adler-32
    (0x679DA4, b"The package name is same as an existing shared libs\0".hex(),
     b"The package name is same as a static lib (FAABkS6I)\0".hex()),  # its message; keeps the CRC-32
]


def main():
    src, out = sys.argv[1:]
    d = bytearray(open(src, "rb").read())
    if hashlib.sha256(d).hexdigest() != IN:
        sys.exit(f"{src}: not the services.jar this patch was made for")
    with zipfile.ZipFile(src) as z:
        i = z.getinfo(DEX)
    if i.compress_type != zipfile.ZIP_STORED:
        sys.exit(f"{DEX} is compressed")
    h = i.header_offset
    base = h + 30 + int.from_bytes(d[h + 26:h + 28], "little") + int.from_bytes(d[h + 28:h + 30], "little")
    for off, old, new in PATCH:
        old, new = bytes.fromhex(old), bytes.fromhex(new)
        at = base + off
        if d[at:at + len(old)] != old:
            sys.exit(f"{DEX}+{off:#x}: {d[at:at + len(old)].hex()}, expected {old.hex()}")
        d[at:at + len(new)] = new
    dex = d[base:base + i.file_size]
    if zlib.crc32(dex) != i.CRC or zlib.adler32(dex[12:]) != int.from_bytes(dex[8:12], "little"):
        sys.exit("checksums don't match after the patch")
    open(out, "wb").write(d)
    print(f"{out}: {hashlib.sha256(d).hexdigest()}")


main()
