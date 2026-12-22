#!/usr/bin/env python3
"""What lay at a faulting GPU address, from scripts/kgsl-fault.sh's folder (gaps L18): kgsl-fault-owner.py <folder>

For each render_service fault: the buffers that covered the address while traced, when they came and went relative to the
fault. "freed N ms before" is a use after free by our side of the API; no owner at all means an address outside every
render_service buffer seen (a wrong address or size, a buffer freed before arming, or, as measured for L18, another
process's address: the trace holds render_service's buffers only). Kernel log and
trace both use the kernel's local clock. The free event is the request: KGSL unmaps once the GPU work holding it is done."""
import re
import sys
from pathlib import Path

EVENT = re.compile(r"\s(\d+\.\d+): kgsl_mem_(alloc|map|free): gpuaddr=0x([0-9a-f]+) size=(\d+)(?: type=(\S+))?(?:.*?usage=(.*?) id=(\d+))?")
FAULT = re.compile(r"\[\s*(\d+\.\d+)\].*GPU PAGE FAULT: addr = ([0-9a-fA-F]+) pid=\s*(\d+)")


def spans(mem, trace):
    """[start, end, born or None, freed or None, what] of every buffer seen."""
    live, done = {}, []
    for line in mem.splitlines():
        f = line.split()
        if len(f) > 6 and re.fullmatch(r"[0-9a-f]{8,16}", f[0]) and f[2].isdigit():
            a, n = int(f[0], 16), int(f[2])
            live[a] = [a, a + n, None, None, f"{f[5]} {n} bytes"]
    for line in trace.splitlines():
        m = EVENT.search(line)
        if not m:
            continue
        t, what, a, n = float(m[1]), m[2], int(m[3], 16), int(m[4])
        if what == "free":
            s = live.pop(a, None) or [a, a + n, None, None, f"{m[5]} {n} bytes"]
            s[3] = t
            done.append(s)
        else:
            if a in live:
                done.append(live.pop(a))
            live[a] = [a, a + n, t, None, f"{m[5] or 'gpumem'} {n} bytes"]
    return done + list(live.values())


def report(mem, trace, faults, pid):
    all_spans, out = spans(mem, trace), []
    for m in FAULT.finditer(faults):
        t, addr = float(m[1]), int(m[2], 16)
        if int(m[3]) != pid:
            out.append(f"{t:.3f} s 0x{addr:x}: pid {m[3]}, not the traced render_service")
            continue
        out.append(f"{t:.3f} s 0x{addr:x}:")
        owners = sorted((s for s in all_spans if s[0] <= addr < s[1] and (s[2] is None or s[2] <= t)),
                        key=lambda s: s[3] if s[3] is not None else float("inf"))
        for a, _, born, freed, what in owners:
            state = ("still mapped" if freed is None else f"freed {(t - freed) * 1000:.1f} ms before the fault"
                     if freed <= t else f"freed {(freed - t) * 1000:.1f} ms after the fault")
            since = "before arming" if born is None else f"{born:.3f} s"
            out.append(f"    {what} at 0x{a:x}, offset 0x{addr - a:x}, since {since}: {state}")
        if not owners:
            below = max((s for s in all_spans if s[1] <= addr), key=lambda s: s[1], default=None)
            out.append("    no buffer seen here" + (f"; nearest below: {below[4]} ends 0x{addr - below[1]:x} before it" if below else ""))
    return out or ["no faults"]


def self_test():
    mem = "gpuaddr useraddr size id flags type usage\n0000004000100000 0000000000000000 4096 1 ---- ion any(0) 1 0 0 0 7\n"
    trace = ("x-1 [0] ..... 10.000000: kgsl_mem_map: gpuaddr=0x4000190000 size=65536 type=ion fd=5 tgid=9 usage=any(0) id=2\n"
             "x-1 [0] ..... 12.000000: kgsl_mem_free: gpuaddr=0x4000190000 size=65536 type=ion tgid=9 usage=VK/others(  5) id=2\n"
             "x-1 [0] ..... 14.000000: kgsl_mem_alloc: gpuaddr=0x4000190000 size=65536 tgid=9 usage=any(0) id=3 flags=0x0\n")
    fault = "[   {}][ T1] kgsl kgsl-3d0: GPU PAGE FAULT: addr = {} pid= {} name=render_service\n"

    def r(t, a, p=9):
        return "\n".join(report(mem, trace, fault.format(t, a, p), 9))
    assert "freed 500.0 ms before" in r("12.500000", "4000195080") and "offset 0x5080" in r("12.500000", "4000195080")
    assert "still mapped" in r("15.000000", "4000195080") and "after the fault" in r("11.000000", "4000195080")
    assert "no buffer seen" in r("9.000000", "4000195080") and "before arming: still mapped" in r("9.0", "4000100010")
    assert "not the traced" in r("9.0", "4000100010", 8) and report(mem, trace, "", 9) == ["no faults"]
    print("ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        self_test()
    elif len(sys.argv) == 2:
        d = Path(sys.argv[1])
        lost = [x for x in (d / "lost.txt").read_text().splitlines() if not x.endswith(": 0")]
        if lost:
            print("WARNING: the trace lost events:", "; ".join(lost))
        print("render_service's buffers only; other processes' are not traced (L18: the addresses were the Android app's)")
        print("\n".join(report((d / "mem-on.txt").read_text(), (d / "trace.txt").read_text(),
                               (d / "faults.txt").read_text(), int((d / "pid").read_text()))))
    else:
        sys.exit(__doc__)
