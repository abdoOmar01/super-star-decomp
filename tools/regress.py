"""Plays the cases of tests/cases.yaml.

    python tools/regress.py [CASE...]            recompiled against interpreted: memory, time and picture
                                                 of every frame must be the same. Tells what was interpreted
    python tools/regress.py --coverage [CASE...] the same, and adds what ran to tests/coverage.txt, for tools/disasm.py

All runs are parallel, up to one per core but two.
"""
import argparse
import concurrent.futures
import os
import subprocess
import sys
import time

import yaml

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import disasm  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get("SUPER_STAR") or os.path.join(ROOT, "build", "cmake", "super-star.exe")     # another one, to go on building
OUT = os.path.join(ROOT, "build", "regress")
COVERAGE = os.path.join(ROOT, "tests", "coverage.txt")
FIELDS = ("frame", "work RAM of the SA-1", "battery RAM", "RAM of the S-CPU", "time", "picture")
JOBS = max(1, (os.cpu_count() or 3) - 2)


def run(case, *options):
    """case: dict with frames and maybe replay, poke, load, steady: without the slowdown of the console, and wide: so many pixels"""
    args = [EXE, "--headless", "--frames", str(case["frames"])] + ([] if case.get("steady") else ["--original"])
    if case.get("replay"):
        args += ["--replay", os.path.join(ROOT, "tests", "replays", case["replay"])]
    if case.get("wide"):
        args += ["--wide", str(case["wide"]), "--check-wide", "0"]
    for k in ("poke", "load"):
        if case.get(k):
            args += ["--" + k, case[k]]
    p = subprocess.run(args + list(options), capture_output=True, text=True)
    if p.returncode:
        raise SystemExit("%s\nexit code %d: %s" % (" ".join(args + list(options)), p.returncode, p.stderr.strip()))


def differences(a, b):
    """first difference of two frame logs, as text, or None"""
    with open(a) as f, open(b) as g:
        x, y = f.read().splitlines(), g.read().splitlines()
    for p, q in zip(x, y):
        if p != q:
            p, q = p.split(), q.split()
            return "frame %s: %s" % (p[0], ", ".join(n for n, u, v in zip(FIELDS, p, q) if u != v))
    return None if len(x) == len(y) and x else "%d and %d frames" % (len(x), len(y))


def compare(name, case):
    """-> first difference or None, instructions interpreted, recompiled, [(place, widths, how many)]"""
    base = os.path.join(OUT, name)
    with concurrent.futures.ThreadPoolExecutor(2) as two:
        jobs = [two.submit(run, case, "--ramlog", base + ".c.txt", "--misses", base + ".misses.txt"),
                two.submit(run, case, "--interp", "--ramlog", base + ".interp.txt", "--coverage", base + ".coverage.txt")]
        for j in jobs:
            j.result()
    with open(base + ".misses.txt") as f:
        lines = [line.split() for line in f]
    return (differences(base + ".c.txt", base + ".interp.txt"), int(lines[0][0]), int(lines[0][1]),
            [(int(a, 16), int(w), int(n)) for a, w, n in lines[1:]])


def merge(paths, to=COVERAGE):
    """adds coverage files to one; -> new entries, new instructions"""
    lock = os.path.join(ROOT, "build", "coverage.lock")         # several explorers may end at the same time
    for _ in range(300):
        try:
            os.close(os.open(lock, os.O_CREAT | os.O_EXCL))
            break
        except FileExistsError:
            time.sleep(0.1)
    else:
        raise SystemExit("%s is still there: remove it if nothing else is running" % lock)
    try:
        return merge_alone(paths, to)
    finally:
        os.remove(lock)


def merge_alone(paths, to):
    old = disasm.load_coverage([to] if os.path.exists(to) else [])
    new = disasm.load_coverage(list(paths))
    entered, ran = old[0] | new[0], old[1] | new[1]
    with open(to, "w", newline="\n") as f:
        f.write("".join("E %06X %d\n" % e for e in sorted(entered)))
        last = None
        for w in range(4):
            for a in sorted(a for a, mx in ran if mx == w):
                if last and last[1] == w and a - last[0] <= 4:
                    f.write(str(a - last[0]))
                else:
                    f.write("%sX %06X %d " % ("\n" if last else "", a, w))
                last = (a, w)
        f.write("\n")
    return len(entered) - len(old[0]), len(ran) - len(old[1])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cases", nargs="*")
    ap.add_argument("--coverage", action="store_true")
    args = ap.parse_args()
    with open(os.path.join(ROOT, "tests", "cases.yaml")) as f:
        cases = yaml.safe_load(f)
    cases = {n: c for n, c in cases.items() if not args.cases or n in args.cases}
    os.makedirs(OUT, exist_ok=True)
    start, failed = time.time(), 0
    with concurrent.futures.ThreadPoolExecutor(max(1, JOBS // 2)) as pool:
        for name, (bad, interpreted, compiled, places) in zip(cases, pool.map(compare, cases, cases.values())):
            failed += bad is not None
            print("%-16s %s; interpreted: %.3f %% of %.0f million instructions" % (
                name, "DIFFERENT from " + bad if bad else "%d frames the same" % cases[name]["frames"],
                100 * interpreted / (interpreted + compiled), (interpreted + compiled) / 1e6))
            for a, w, n in places[:8]:
                print("    from %06X/%d: %d" % (a, w, n))
            if len(places) > 8:
                print("    ...and %d other places" % (len(places) - 8))
    if args.coverage:
        print("%d new entries, %d new instructions" % merge([os.path.join(OUT, n + ".coverage.txt") for n in cases]))
    print("%.0f s" % (time.time() - start))
    return failed


if __name__ == "__main__":
    sys.exit(main())
