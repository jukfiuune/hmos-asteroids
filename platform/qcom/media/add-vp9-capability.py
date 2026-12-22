#!/usr/bin/env python3
"""Adds Qualcomm's VP9 decoder to the donor's codec capability list (compiled HCS, chip_prod/etc/hdfconfig/hdf_default.hcb).

    add-vp9-capability.py <donor hdf_default.hcb> <out>
    add-vp9-capability.py --list <hcb>          the video codecs a list names

The codec HDI reads the list from node codec_config; libhcodec turns each video entry whose role it knows into a
capability. The new node is a copy of the donor's HEVC decoder entry with VP9's name and this chip's limits. Its role is
3, VVC in the HDI, which has no VP9 role: patch-insns.py makes libhcodec call role 3 "video/vp9" (gaps.md L33). Every
other byte of the file stays, apart from the sizes of the nodes around it and the header's.
"""
import struct
import sys

HEADER = 20                       # magic, version major, minor, checksum, size of what follows
MAGIC = 0xA00AA00A
NODE, TERM, REF, ARRAY, BYTE, WORD, DWORD, QWORD, STRING = 0x01, 0x02, 0x03, 0x04, 0x10, 0x11, 0x12, 0x13, 0x14
INTS = {BYTE: "<B", WORD: "<H", DWORD: "<I", QWORD: "<Q"}

NAME = "HDF_video_hw_dec_vp9_qcom"
CHANGES = {
    "role": 3,
    "name": "OMX.hisi.video.decoder.vp9",
    # Profile 0 only (8-bit; the wrapper's output is NV12), up to level 5.1. Written as HEVC Main, Main tier level 5.2:
    # libhcodec's HEVC tables make profile 0 and levels 0..9 of it, which are VP9_PROFILE_0 and VP9_LEVEL_1..51.
    "supportProfiles": [0x1, 0x40000],
    # Qualcomm's own limits for this decoder, the lower of the two sets its Android vendor has for this chip
    # (media_codecs_volcano_v1.xml: up to 4096x2176 blocks at 30 frames/s).
    "maxInst": 6,
    "maxBitRate": 50000000,
    "minWidth": 96, "minHeight": 96, "maxWidth": 4096, "maxHeight": 4096,
    "minBlockCount": 36, "maxBlockCount": 34560,
    "minBlocksPerSecond": 36, "maxBlocksPerSecond": 1036800,
    "maxFrameRate": 60,
    "supportPixelFmts": [0x18, 0x19],          # NV12, NV21
    "measuredFrameRate": [],                   # nothing measured on this phone
}


class Hcb:
    def __init__(self, data):
        self.data = data
        magic, _, _, _, size = struct.unpack_from("<IIIIi", data, 0)
        if magic != MAGIC or size != len(data) - HEADER:
            sys.exit("not a compiled HCS of a known form (magic %#x, size %d of %d)" % (magic, size, len(data) - HEADER))
        self.root, end = self.item(HEADER)
        if end != len(data):
            sys.exit("%d bytes after the root node" % (len(data) - end))

    def text(self, at):
        end = self.data.index(b"\0", at)
        return self.data[at:end].decode(), end + 1

    def item(self, at):
        """(kind, name, value, start, end) of the thing at <at>; a node's value is its children."""
        start, kind = at, self.data[at]
        at += 1
        if kind == NODE:
            name, at = self.text(at)
            size, = struct.unpack_from("<I", self.data, at)
            at += 4
            stop, children = at + size, []
            while at < stop:
                child, at = self.item(at)
                children.append(child)
            if at != stop:
                sys.exit("node %s runs over its size" % name)
            return (kind, name, children, start, at), at
        if kind == TERM:
            name, at = self.text(at)
            value, at = self.item(at)
            return (kind, name, value[2], start, at), at
        if kind == REF:
            sys.exit("a node reference at %#x: its absolute offset would have to move too" % start)
        if kind == ARRAY:
            count, = struct.unpack_from("<H", self.data, at)
            at += 2
            values = []
            for _ in range(count):
                value, at = self.item(at)
                values.append(value[2])
            return (kind, None, values, start, at), at
        if kind == STRING:
            value, at = self.text(at)
            return (kind, None, value, start, at), at
        if kind in INTS:
            value, = struct.unpack_from(INTS[kind], self.data, at)
            at += struct.calcsize(INTS[kind])
            return (kind, None, value, start, at), at
        sys.exit("unknown opcode %#x at %#x" % (kind, start))


def child(node, name):
    for c in node[2]:
        if c[1] == name:
            return c
    sys.exit("no %s in %s" % (name, node[1]))


def encode(value):
    if isinstance(value, str):
        return bytes([STRING]) + value.encode() + b"\0"
    if isinstance(value, list):
        return bytes([ARRAY]) + struct.pack("<H", len(value)) + b"".join(encode(v) for v in value)
    for kind, form in INTS.items():
        if value < 1 << 8 * struct.calcsize(form):
            return bytes([kind]) + struct.pack(form, value)
    sys.exit("%d is too big" % value)


def codecs(hcb):
    config = child(hcb.root, "codec_config")
    for group in ("VideoHwEncoders", "VideoHwDecoders"):
        for node in child(config, group)[2]:
            if node[0] == NODE:
                yield group, {t[1]: t[2] for t in node[2]}


def main():
    if sys.argv[1] == "--list":
        for group, c in codecs(Hcb(open(sys.argv[2], "rb").read())):
            print("%s %s role %d %dx%d..%dx%d profiles %s" % (group, c["name"], c["role"], c["minWidth"], c["minHeight"],
                                                             c["maxWidth"], c["maxHeight"], c["supportProfiles"]))
        return
    data = open(sys.argv[1], "rb").read()
    hcb = Hcb(data)
    if any(c["role"] == CHANGES["role"] for _, c in codecs(hcb)):
        sys.exit("the list has a codec with role %d already" % CHANGES["role"])
    config = child(hcb.root, "codec_config")
    decoders = child(config, "VideoHwDecoders")
    model = child(decoders, "HDF_video_hw_dec_hevc_hisi")
    left = dict(CHANGES)
    body = b""
    for term in model[2]:
        value = left.pop(term[1]) if term[1] in left else term[2]
        body += bytes([TERM]) + term[1].encode() + b"\0" + encode(value)
    if left:
        sys.exit("the donor's HEVC entry has no %s" % ", ".join(left))
    new = bytes([NODE]) + NAME.encode() + b"\0" + struct.pack("<I", len(body)) + body
    out = bytearray(data[:decoders[4]] + new + data[decoders[4]:])
    for node in (hcb.root, config, decoders):
        at = node[3] + 1 + len(node[1]) + 1
        size, = struct.unpack_from("<I", out, at)
        struct.pack_into("<I", out, at, size + len(new))
    struct.pack_into("<i", out, 16, len(out) - HEADER)
    Hcb(bytes(out))
    open(sys.argv[2], "wb").write(out)


main()
