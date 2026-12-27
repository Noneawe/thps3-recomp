#!/usr/bin/env python3
"""Functions the disassembler missed: reached only through a pointer (vtables, callback tables, thread starts).

find_seeds.py default.xbe functions.json > seed_functions.json
A candidate is a 32-bit value in the image that points into code, is no known function start, follows
padding or a return, and disassembles cleanly to a return or a jump."""
import bisect
import json
import struct
import sys

from capstone import CS_ARCH_X86, CS_MODE_32, Cs

d = open(sys.argv[1], "rb").read()
funcs = json.load(open(sys.argv[2]))
funcs = funcs if isinstance(funcs, list) else funcs.get("functions", list(funcs.values()))
num = lambda v: int(v, 16) if isinstance(v, str) else v
spans = sorted((num(f["start"]), num(f["end"])) for f in funcs)
starts = [s for s, _ in spans]
base, = struct.unpack_from("<I", d, 0x104)
n, h = struct.unpack_from("<II", d, 0x11C)
secs = []
for i in range(n):
    fl, va, vs, ra, rs, nm = struct.unpack_from("<6I", d, h - base + i * 56)
    k = nm - base
    secs.append((d[k:d.index(b"\0", k)].decode(), va, ra, rs))
NOCODE = {".rdata", ".data", "XON_RD", ".data1", "DOLBY", "$$XTIMAGE", "$$XSIMAGE", ".XTLID"}
code = [s for s in secs if s[0] not in NOCODE]
md = Cs(CS_ARCH_X86, CS_MODE_32)


def clean(raw, end, va):
    """Runs to a ret/jmp without a bad byte or padding."""
    for k, ins in enumerate(md.disasm(d[raw:min(end, raw + 6000)], va)):
        if ins.mnemonic in ("int3", "in", "out", "hlt", "cli", "sti", "insb", "insd", "outsb", "outsd", "arpl", "lds", "les", "bound"):
            return False
        if ins.bytes[:2] == b"\0\0":
            return False
        if ins.mnemonic.startswith("ret") or ins.mnemonic == "jmp":
            return k > 0 or ins.mnemonic == "jmp" or len(ins.bytes) in (1, 3)
    return False


found = {}
for name, va, ra, rs in secs:
    if name.startswith("$$") or name in ("DOLBY", ".XTLID"):
        continue
    step = 4 if name in NOCODE else 1
    for off in range((-va) % 4 if step == 4 else 0, rs - 3, step):
        p = int.from_bytes(d[ra + off:ra + off + 4], "little")
        if not 0x11000 <= p < 0xFFFFFFFF or p in found:
            continue
        s = next((s for s in code if s[1] <= p < s[1] + s[3]), None)
        if not s:
            continue
        i = bisect.bisect_right(starts, p) - 1
        if i >= 0 and starts[i] == p:
            continue
        inside = i >= 0 and p < spans[i][1]
        raw = s[2] + p - s[1]
        prev = d[raw - 1]
        if step == 1 and d[ra + off - 1] not in (0x68, 0xC7, 0xB8, 0xB9, 0xBA, 0xBB, 0xBD, 0xBE, 0xBF) and d[ra + off - 3:ra + off - 1] != b"\xc7\x05" \
                and not any(d[ra + off - k] == 0xC7 for k in (2, 3, 4, 6, 7)):
            continue
        if not (prev in (0xCC, 0x90, 0xC3) or d[raw - 3] == 0xC2):
            continue
        if inside and prev != 0xCC:        # a jump table's target or a label
            continue
        if clean(raw, s[2] + s[3], p):
            found[p] = "pointer from %s 0x%08X%s" % (name, va + off, ", inside 0x%08X" % starts[i] if inside else "")
json.dump([{"start": "0x%08X" % p, "note": found[p]} for p in sorted(found)], sys.stdout, indent=1)
print("%d seeds" % len(found), file=sys.stderr)
