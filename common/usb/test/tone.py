"""Is the 440 Hz tone audiotest played in the WAV file QEMU's USB sound card wrote? tone.py <file.wav>"""
import math
import struct
import sys

d = open(sys.argv[1], "rb").read()[44:]     # QEMU killed or not, the header's sizes may be 0
s = struct.unpack("<%dh" % (len(d) // 2), d[:len(d) // 2 * 2])[::2]
RATE, N = 44100, 4410                       # QEMU's WAV writer: 44.1 kHz stereo, looked at in tenths of a second


def power(x, f):
    c = 2 * math.cos(2 * math.pi * f / RATE)
    a = b = 0.0
    for v in x:
        a, b = v + c * a - b, a
    return math.sqrt(max(a * a + b * b - c * a * b, 0)) * 2 / len(x)


good = 0
for i in range(0, len(s) - N, N):
    x = s[i:i + N]
    rms = math.sqrt(sum(v * v for v in x) / N)
    good += rms > 4000 and power(x, 440) / math.sqrt(2) > 0.97 * rms
ok = good >= 20
print("%s: audio: the USB sound card got the tone (%.1f s of it, clean)" % ("PASS" if ok else "FAIL", good / 10))
sys.exit(not ok)
