"""Check the processor cores against SingleStepTests (https://github.com/SingleStepTests).

    python tools/cputest.py [65816|recompiled|spc700]

"recompiled" is the 65816 again, with the C code that tools/recomp.py makes of each instruction.

Loads the first part of the test file of every opcode into build/cputest and runs
it through tests/cputest.c, which contains the very code that the game runs on.
"""
import collections
import concurrent.futures
import json
import os
import re
import subprocess
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIR = os.path.join(ROOT, "build", "cputest")
BYTES = 160000          # of each file: a few hundred tests
SETS = {
    "65816": ("https://raw.githubusercontent.com/SingleStepTests/65816/main/v1/%02x.n.json", "pc s p a x y dbr d pbr e".split()),
    "recompiled": None,
    "spc700": ("https://raw.githubusercontent.com/SingleStepTests/spc700/main/v1/%02x.json", "pc a x y sp psw".split()),
}
SETS["recompiled"] = SETS["65816"]
# they stop the processor, or only show the first 100 cycles of a long move
LEAVE_OUT = {"65816": {0xCB, 0xDB, 0x44, 0x54}, "spc700": {0xEF, 0xFF}}
LEAVE_OUT["recompiled"] = LEAVE_OUT["65816"]


def load(which, op):
    path = os.path.join(DIR, "%s_%02x.json" % (which.replace("recompiled", "65816"), op))
    if not os.path.exists(path):
        req = urllib.request.Request(SETS[which][0] % op, headers={"Range": "bytes=0-%d" % BYTES})
        with urllib.request.urlopen(req, timeout=60) as r:
            data = r.read()
        with open(path, "wb") as f:
            f.write(data)
    with open(path, encoding="utf-8") as f:
        text = f.read().lstrip()[1:]
    tests, decoder, at = [], json.JSONDecoder(), 0
    while True:             # the last one is cut off
        at = re.compile(r"[\s,]*").match(text, at).end()
        try:
            t, at = decoder.raw_decode(text, at)
        except ValueError:
            return tests
        tests.append(t)


def as_line(op, i, t, regs):
    def half(s):
        return [s[r] for r in regs] + [len(s["ram"])] + [v for cell in s["ram"] for v in cell]
    return " ".join(["%02X-%d" % (op, i)] + [str(v) for v in half(t["initial"]) + half(t["final"]) + [len(t["cycles"])]])


def check(which, ops):
    """-> number of tests, kind of result: number, (kind, opcode): number, (kind, opcode): first line"""
    lines = [as_line(op, i, t, SETS[which][1]) for op in ops for i, t in enumerate(load(which, op))]
    exe = os.environ.get("CPUTEST") or os.path.join(ROOT, "build", "cmake", "cputest.exe")
    out = subprocess.run([exe, which], input="\n".join(lines), capture_output=True, text=True, check=True).stdout.splitlines()
    if len(out) != len(lines):
        raise SystemExit("%s stopped after %d of %d tests" % (exe, len(out), len(lines)))
    count, first = collections.Counter(), {}
    for line in out:
        kind, name = line.split()[0], line.split()[1][:2]
        count[kind] += 1
        if kind != "ok":
            count[kind, name] += 1
            first.setdefault((kind, name), line)
    return len(lines), count, first


def main():
    chosen = [a for a in sys.argv[1:] if a in SETS] or list(SETS)
    os.makedirs(DIR, exist_ok=True)
    failed = 0
    with concurrent.futures.ProcessPoolExecutor(min(8, os.cpu_count() or 1)) as pool:
        jobs = {w: [pool.submit(check, w, [op for op in range(i, 256, 16) if op not in LEAVE_OUT[w]]) for i in range(16)] for w in chosen}
        for w in chosen:
            total, count, first = 0, collections.Counter(), {}
            for job in jobs[w]:
                n, c, f = job.result()
                total += n
                count += c
                first.update(f)
            print("%s: %d tests, %d wrong, %d with another number of cycles" % (w, total, count["BAD"], count["CYCLES"]))
            for key in sorted(k for k in first if k[0] != "LEFT"):
                print("  %4d  %s" % (count[key], first[key]))
            left = [k[1] for k in sorted(k for k in count if isinstance(k, tuple)) if k[0] == "LEFT"]
            if left:
                print("  left to the interpreter: " + " ".join(left))
            failed += count["BAD"]
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
