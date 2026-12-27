"""Plays by itself: many short random attempts, each from the save state of a place that
was reached before, preferring places that were tried less and rooms found last.

    python tools/explore.py START.state FRAME OUT_FOLDER [--diff] [--seconds S] [--jobs N] [--seed N]

--diff plays every attempt a second time in the interpreter, from the same state (which recompiled
code has saved), and compares memory, time and picture of every frame. What runs there is added
to tests/coverage.txt.

FRAME is the one START.state was saved at. Kirby's health is kept full. OUT_FOLDER gets a
picture and a save state of every room when it was first seen, and path.txt, the replay
that leads from START.state to the newest room.
"""
import argparse
import os
import random
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import regress  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "build", "cmake", "super-star.exe")
ROOM, X, Y, HEALTH = "32F4", "6894", "690E", "737C=46"
CELL = 32
MOVES = [   # (weight, how it is made up)
    (4, lambda r, d: [(r.randint(10, 60), d)]),
    (3, lambda r, d: [(12, d + "B"), (r.randint(10, 40), d)]),
    (4, lambda r, d: [(8, d + "B"), (8, d)] * r.randint(3, 10)),        # flying
    (2, lambda r, d: [(8, "B"), (8, "")] * r.randint(3, 10)),
    (4, lambda r, d: [(r.randint(3, 12), d), (8, ""), (5, "U"), (10, "")]),     # a door here?
    # breathe out, land, then look for a door in small steps
    (5, lambda r, d: [(4, "Y"), (r.randint(20, 40), "")] + [(r.randint(3, 8), d), (9, ""), (4, "U"), (12, "")] * r.randint(2, 5)),
    (2, lambda r, d: [(r.randint(20, 50), "Y"), (6, ""), (6, "Y")]),
    (1, lambda r, d: [(r.randint(10, 40), "D")]),
    (1, lambda r, d: [(4, "A"), (30, "")]),
    # abilities: standing, running, in the air, with every direction
    (3, lambda r, d: [(r.choice((3, 3, 30, 70)), r.choice(("", "U", "D", d)) + "Y"), (r.randint(6, 30), "")]),
    (2, lambda r, d: [(5, d), (3, ""), (r.randint(10, 30), d), (r.choice((4, 30)), d + "Y"), (20, "")]),
    (2, lambda r, d: [(12, "B"), (r.choice((4, 20)), r.choice(("U", "D", d, "")) + "Y"), (20, d)]),
    (1, lambda r, d: [(4, r.choice(("X", "l", "r", "lr"))), (20, "")]),
]


def moves(r, length):
    out, n = [], 0
    while n < length:
        d = r.choice("RRL")
        for t, b in r.choices([m for _, m in MOVES], [w for w, _ in MOVES])[0](r, d):
            t = min(t, length - n)
            if t:
                out.append((t, b or "."))
                n += t
    return out


def attempt(job, diff=False):
    """from a state on: -> list of (frame, room, x, y), one per frame; or None, exit code, message"""
    base, state, frame, keys, length = job
    with open(base + ".txt", "w") as f:
        f.write("%d .\n" % frame + "".join("%d %s\n" % k for k in keys))
    end = frame + length
    args = [EXE, "--headless", "--replay", base + ".txt", "--load", state, "--frames", str(end + 1), "--poke", HEALTH]
    p = subprocess.run(args + ["--save-at", str(end), base + ".state", "--watch", ",".join((ROOM, X, Y)), base + ".log",
                               "--shot", str(end), base + ".bmp", "--ramlog", base + ".c"], capture_output=True, text=True)
    if p.returncode or not os.path.exists(base + ".state"):
        return None, p.returncode, p.stderr
    if diff:
        q = subprocess.run(args + ["--ramlog", base + ".interp", "--coverage", base + ".coverage"], capture_output=True, text=True)
        bad = "exit code %d, %s" % (q.returncode, q.stderr) if q.returncode else regress.differences(base + ".c", base + ".interp")
        if bad:
            return None, 0, "interpreted, it is different from " + bad
    with open(base + ".log") as f:
        return [tuple(map(int, line.split())) for line in f][:length], 0, ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("start")
    ap.add_argument("frame", type=int)
    ap.add_argument("out")
    ap.add_argument("--seconds", type=float, default=50)
    ap.add_argument("--jobs", type=int, default=max(1, min(8, (os.cpu_count() or 2) - 2)))
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--diff", action="store_true")
    args = ap.parse_args()
    r = random.Random(args.seed)
    tmp = os.path.join(args.out, "places")
    os.makedirs(tmp, exist_ok=True)
    places = {None: dict(state=args.start, frame=args.frame, keys=[], tries=0, order=0)}
    rooms, coverage, count, failed, stop = [], [], 0, 0, time.time() + args.seconds
    with ThreadPoolExecutor(args.jobs) as pool:
        while time.time() < stop:
            jobs, origins = [], []
            newest = rooms[-1] if rooms else None
            for _ in range(args.jobs):
                here = [c for c in places if c and c[0] == newest and r.random() < 0.8] or list(places)
                c = min(here, key=lambda c: (places[c]["tries"] - 0.05 * places[c]["order"] / (len(places) + 1) + r.random() * 2))
                p = places[c]
                p["tries"] += 1
                length = r.choice((120, 200, 300))
                keys = moves(r, length)
                count += 1
                jobs.append((os.path.join(tmp, "a%05d" % count), p["state"], p["frame"], keys, length))
                origins.append(p)
            for job, p, (log, code, message) in zip(jobs, origins, pool.map(attempt, jobs, [args.diff] * len(jobs))):
                base, _, frame, keys, length = job
                if log is None:
                    failed += 1
                    print("FAILED, exit code %d: replay %s.txt from %s: %s" % (code, base, p["state"], message.strip()))
                    if failed >= 5:
                        raise SystemExit("too many failures")
                    continue
                if args.diff:
                    coverage.append(base + ".coverage")
                for ext in (".c", ".interp"):
                    if os.path.exists(base + ext):
                        os.remove(base + ext)
                _, room, x, y = log[-1]
                room //= 4
                cell = (room, x // CELL, y // CELL)
                if cell in places:
                    for ext in (".txt", ".state", ".log", ".bmp"):
                        os.remove(base + ext)
                    continue
                places[cell] = dict(state=base + ".state", frame=frame + length, keys=p["keys"] + keys, tries=0, order=len(places))
                if room not in rooms:
                    rooms.append(room)
                    name = os.path.join(args.out, "room%02d_%03d" % (len(rooms), room))
                    shutil.copy(base + ".bmp", name + ".bmp")
                    shutil.copy(base + ".state", name + ".state")
                    with open(os.path.join(args.out, "path.txt"), "w") as f:
                        f.write("%d .\n" % args.frame + "".join("%d %s\n" % k for k in places[cell]["keys"]))
                    print("room %3d after %4d attempts, at frame %d" % (room, count, frame + length), flush=True)
    print("%d attempts, %d places in %d rooms, %d failed" % (count, len(places) - 1, len(rooms), failed))
    if coverage:
        print("%d new entries, %d new instructions" % regress.merge(coverage))
        for c in coverage:
            os.remove(c)


if __name__ == "__main__":
    main()
