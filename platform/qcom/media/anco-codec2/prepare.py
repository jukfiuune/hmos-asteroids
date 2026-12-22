#!/usr/bin/env python3
"""The Android container's hardware video decoders: the files that go with Qualcomm's Codec2 service.

    prepare.py <Nothing's vendor> <the anco_spec vendor tree being built> <the "off" layer>

Called by common/apps/build-anco-adreno.sh, which copies the service and its libraries. Written here: the service's
library list (the shim), its rc, VINTF entry, sandbox policy and settings, and the codec list entries. The "off" layer has
the few files that must differ to leave the service out entirely (prep.d/85-anco-adreno.sh, /data/asteroids/
no-anco-hwcodec): a declared service that doesn't run would keep the guest's media server waiting.
"""
import os
import re
import shutil
import sys
import xml.etree.ElementTree as ET

here = os.path.dirname(os.path.abspath(__file__))
nothing, tree, off = sys.argv[1:4]
SERVICE = "bin/hw/vendor.qti.media.c2@1.0-service"
RC = "etc/init/vendor.qti.media.c2@1.0-service.rc"
MANIFEST = "etc/vintf/manifest/c2_manifest_vendor.xml"
CODECS = "etc/media_codecs.xml"
# Decoders only, and none of the secure ones: there is no protected path here (no DRM level 1 is claimed).
WANTED = ("c2.qti.avc.decoder", "c2.qti.hevc.decoder", "c2.qti.vp9.decoder")


def write(root, rel, data):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())
    os.chmod(path, 0o644)


# The service's library list: libhidltransport.so (empty since Android 10) becomes the fence shim, a name as long.
path = os.path.join(tree, SERVICE)
data = open(path, "rb").read()
old, new = b"\0libhidltransport.so\0", b"\0libqc2fence_shim.so\0"
assert len(old) == len(new) and data.count(old) == 1, "the service's library list changed"
open(path, "wb").write(data.replace(old, new))
os.chmod(path, 0o755)

shutil.copyfile(os.path.join(here, "vendor.qti.media.c2@1.0-service.rc"), os.path.join(tree, RC))
write(tree, "etc/video_system_specs.json", open(os.path.join(here, "video_system_specs.json"), "rb").read())
write(tree, MANIFEST, open(os.path.join(nothing, MANIFEST), "rb").read())
# The sandbox: Qualcomm's, plus the two calls the container's Android 16 allows its own software codecs and Qualcomm's
# list lacks.
write(tree, "etc/seccomp_policy/codec2.vendor.base-arm64.policy",
      open(os.path.join(nothing, "etc/seccomp_policy/codec2.vendor.base-arm64.policy"), "rb").read())
policy = open(os.path.join(nothing, "etc/seccomp_policy/codec2.vendor.ext-arm64.policy")).read()
write(tree, "etc/seccomp_policy/codec2.vendor.ext-arm64.policy",
      policy.rstrip("\n") + "\n\n# asteroids: as in the container's mediaswcodec.policy\nsendmsg: 1\nsetsockopt: 1\n")

# The codec list: Nothing's entries, from the lower of this chip's two sets (v1; a v0 part does more).
source = open(os.path.join(nothing, "etc/media_codecs_volcano_v1.xml"), encoding="utf-8").read()
entries = []
for name in WANTED:
    found = re.findall(r'[ \t]*<MediaCodec name="%s"[^>]*>.*?</MediaCodec>[ \t]*\n' % re.escape(name), source, re.S)
    assert len(found) == 1, "%s: %d entries" % (name, len(found))
    entries.append(re.sub(r"[ \t]*<Alias [^>]*/>[ \t]*\n", "", found[0]))   # OMX.qcom.* names: nothing asks for them
software = open(os.path.join(tree, CODECS), encoding="utf-8").read()
assert software.count("    <Decoders>\n") == 1, "no single <Decoders> in " + CODECS
hardware = software.replace("    <Decoders>\n", "    <Decoders>\n        <!-- asteroids: Qualcomm's decoder "
                            "(platform/qcom/media/anco-codec2); the software codecs stay behind it -->\n" + "".join(entries))
names = [c.get("name") for c in ET.fromstring(hardware.encode()).iter("MediaCodec")]
assert [n for n in names if n.startswith("c2.qti.")] == list(WANTED) and not [n for n in names if "secure" in n], names
write(tree, CODECS, hardware)

write(off, CODECS, software)
write(off, RC, "# asteroids: Qualcomm's Codec2 service left out (/data/asteroids/no-anco-hwcodec)\n")
write(off, MANIFEST, '<manifest version="1.0" type="device">\n</manifest>\n')
print("container codecs: " + " ".join(WANTED))
