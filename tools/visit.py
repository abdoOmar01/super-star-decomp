"""Goes into rooms of the game directly, plays there at random, and compares the recompiled game
with the interpreted one: memory, time and picture of every frame.

    python tools/visit.py [GAME[.STAGE[.ROOM]] ...] [--exit KIND] [--frames N] [--seed N] [--two] [--weak] [--steady] [--jobs N] [--coverage] [--pictures DIR]
    python tools/visit.py --menus NUMBER | --map NUMBER ...
    python tools/visit.py ... --wide PIXELS

--exit leaves the first room of every stage soon after the start. KIND: 0 room again, 1 map, 2 game over,
3 stage finished, 4 game finished. --map makes that many attempts that go from the map of Dyna Blade to the
trials and to the fight with the enemy that walks there. --menus makes that many attempts in the menus,
with everything unlocked.

Without a place: all rooms. Every attempt begins in front of the first stage of Spring Breeze, where the
place is overwritten. Kirby gets a random ability and helper. --two: a second player joins in and plays, too.
--weak: one hit is enough for every enemy, so bosses get beaten, too. --steady: without the slowdown of
the console. --coverage adds what ran to tests/coverage.txt. Tells which code was interpreted because it was not known.

--wide does something else: it plays with a wide picture, and tells whether its middle is always like the original
picture, how many pictures came late, how often there was no place for an object, and what appears or vanishes
suddenly beside the middle (tools/appear.py).
"""
import argparse
import collections
import concurrent.futures
import os
import random
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import appear  # noqa: E402
import explore  # noqa: E402
import regress  # noqa: E402
import rooms  # noqa: E402

OUT = os.path.join(regress.ROOT, "build", "visit")
BEFORE = 3834           # frame of spring_breeze.txt before the stage begins
MENU = 1910             # on the board with the games
SHOWN = 4300            # the room is there
ON_MAP = 5400           # on the map of Dyna Blade, after a finished stage
# game, stage and room, in the forms the game keeps them
PLACE = lambda g, s, r: {"32EA": g, "32EC": 2 * g, "32EE": s, "32F0": 2 * s, "32F2": r, "32F4": 4 * r & 255, "32F5": 4 * r >> 8}


# 20 is none, and 21 (sleep) only ever exists while Kirby sleeps: see docs/notes.md
# explanations: the game has no pause there ($CF:9CCD holds 0) and would crash
NO_PAUSE = (8, 1), (8, 2)
ABILITIES = [0] + [a for a in range(0x18) if a not in (20, 21)]


def menu_keys(r, length):
    out, n = [], 0
    while n < length:
        k = r.choice("AAAASSRRLLUDDBYs"), r.randint(3, 8), r.choice((10, 20, 40, 90, 200))
        out += [(k[1], k[0]), (k[2], ".")]
        n += k[1] + k[2]
    return out


def menu(number, state, args):
    r = random.Random("menu %d %d" % (number, args.seed))
    base = os.path.join(OUT, "menu%d" % number)
    to_game = [k for _ in range(r.randint(0, 7)) for k in ((6, r.choice("RRDDL")), (24, "."))]
    with open(base + ".txt", "w") as f:
        f.write("%d .\n" % MENU + "".join("%d %s\n" % k for k in to_game + menu_keys(r, args.frames)))
    return compare(base, (number,), MENU + args.frames, ["--load", state, "--replay", base + ".txt"], args)


def from_map(number, state, args):
    """to one of the two trials, or into the enemy that walks over the map"""
    r = random.Random("map %d %d" % (number, args.seed))
    base = os.path.join(OUT, "map%d" % number)
    keys = explore.moves(r, args.frames)
    with open(base + ".txt", "w") as f:
        f.write("%d .\n" % (ON_MAP + 200) + "".join("%d %s\n" % k for k in (second_player(r, keys) if args.two else keys)))
    options = ["--load", state, "--replay", base + ".txt", "--poke", explore.HEALTH]
    to = number % 3
    for at, v in ({"7392": 0xFF, "7393": 0xFF} if to == 2 else {"32EE": 5 + to, "32F0": 2 * (5 + to), "7392": 1}).items():
        options += ["--poke", "%s=%X@%d-%d" % (at, v, ON_MAP + 5, ON_MAP + 5)]
    return compare(base, (number,), ON_MAP + 200 + args.frames, options, args)


def visit(place, state, args):
    r = random.Random("%s %d" % (place, args.seed))
    base = os.path.join(OUT, ("w%d_" % args.wide if args.wide else "") + "g%d_s%d_r%d" % place)
    keys = explore.moves(r, args.frames) if args.exit is None else menu_keys(r, args.frames)
    if args.two:
        keys = second_player(r, keys)
    if place[:2] in NO_PAUSE:
        keys = [(n, "/".join(b.replace("S", "") or "." for b in k.split("/"))) for n, k in keys]
    ability, helper = r.choice(ABILITIES), r.choice([0] + list(range(0x14)))
    with open(base + ".txt", "w") as f:
        f.write("# ability %d, helper %d\n" % (ability, helper))
        f.write("%d .\n" % SHOWN + "".join("%d %s\n" % k for k in keys))
    options = ["--load", state, "--replay", base + ".txt", "--poke", explore.HEALTH]
    for at, v in PLACE(*place).items():
        options += ["--poke", "%s=%X@%d-%d" % (at, v, BEFORE + 1, BEFORE + 3)]
    # as a demonstration does it, which this is not from then on
    for at, v in {"739A": 1, "750B": ability, "750C": 0, "750D": helper, "750E": 0}.items():
        options += ["--poke", "%s=%X@%d-%d" % (at, v, BEFORE + 1, BEFORE + 4)]
    options += ["--poke", "739A=0@%d-%d" % (BEFORE + 5, BEFORE + 5)]
    if args.exit is not None:
        for at, v in {"7394": args.exit, "3334": 15, "73A4": 1}.items():        # fades out, then leaves
            options += ["--poke", "%s=%X@%d-%d" % (at, v, SHOWN + 100, SHOWN + 100)]
    return compare(base, place, SHOWN + args.frames, options, args)


def compare(base, place, end, options, args):
    """-> dict with what was seen"""
    if args.wide:
        return wide(base, place, end, options, args)
    if args.weak:
        for at in range(0x18, 0x28, 2):
            options = options + ["--poke", "%X=1@%d-%d" % (0x77CE + at, end - args.frames + 200, end)]
            options += ["--poke", "%X=0@%d-%d" % (0x77CF + at, end - args.frames + 200, end)]
    options = [regress.EXE, "--headless", "--frames", str(end)] + ([] if args.steady else ["--original"]) + options
    c = ["--ramlog", base + ".c", "--misses", base + ".misses", "--watch", ",".join((explore.ROOM, "32EA", "32EE", "7390", "739C")), base + ".log"]
    if args.pictures:
        c += ["--shot", str(SHOWN + 100 if len(place) == 3 and args.exit is None else end - 1), os.path.join(args.pictures, os.path.basename(base) + ".bmp")]
    out = dict(base=base, bad=None, misses=[], interpreted=0, total=1, seen=set(), modes=set())
    for more in (c, ["--interp", "--ramlog", base + ".interp", "--coverage", base + ".coverage"]):
        try:
            p = subprocess.run(options + more, capture_output=True, text=True, timeout=300)
        except subprocess.TimeoutExpired:
            out["bad"] = "does not end"
            return out
        if p.returncode:
            out["bad"] = "exit code %d%s: %s" % (p.returncode, " interpreted" if "--interp" in more else "", p.stderr.strip()[:300])
            return out
    out["bad"] = regress.differences(base + ".c", base + ".interp")
    with open(base + ".misses") as f:
        lines = [line.split() for line in f]
    out["interpreted"], out["total"] = int(lines[0][0]), int(lines[0][0]) + int(lines[0][1])
    out["misses"] = [((int(a, 16), int(w)), int(n)) for a, w, n in lines[1:]]
    with open(base + ".log") as f:
        for line in f:
            _, room, game, stage, mode, _ = map(int, line.split())
            out["modes"].add(mode)
            if mode in (3, 13, 14):
                out["seen"].add((game, stage, room // 4))
    if out["bad"] is None:
        for ext in (".c", ".interp", ".misses", ".log"):
            os.remove(base + ext)
    return out


def wide(base, place, end, options, args):
    out = dict(base=base, bad=None, misses=[], interpreted=0, total=0, seen=set(), modes=set(), sudden=[], late=0, frames=0, full=0, excused=0)
    if args.weak:
        for at in range(0x18, 0x28, 2):
            options = options + ["--poke", "%X=1@%d-%d" % (0x77CE + at, end - args.frames + 200, end), "--poke", "%X=0@%d-%d" % (0x77CF + at, end - args.frames + 200, end)]
    begin = end - args.frames - 60
    p = subprocess.run([regress.EXE, "--headless", "--frames", str(end), "--wide", str(args.wide), "--check-wide", str(begin),
                        "--stats", base + ".stats", "--object-log", base + ".objects"] + options, capture_output=True, text=True)
    if p.returncode:
        out["bad"] = "exit code %d: %s" % (p.returncode, p.stderr.strip()[:300])
        return out
    before = full = 0
    with open(base + ".stats") as f:
        for line in f:
            v = list(map(int, line.split()))
            if v[0] <= begin:
                full = v[12]
                continue
            out["modes"].add(v[1])
            out["frames"] += 1
            out["late"] += v[2] == 0
            if v[10] != before and not out["bad"]:
                out["bad"] = "middle differs at frame %d (mode %d) by %d pixels" % (v[0], v[1], v[10] - before)
            before, out["excused"], out["full"] = v[10], v[11], v[12] - full
    out["sudden"] = appear.sudden(base + ".objects")
    out["seen"] = {place}
    for ext in (".stats", ".objects"):
        os.remove(base + ext)
    return out


def second_player(r, keys):
    """joins in, and plays something else at the same time"""
    a = [b for n, b in keys for _ in range(n)]
    b = [b for n, b in explore.moves(r, len(a)) for _ in range(n)]
    b[:200] = ["S" if i % 40 < 4 else "." for i in range(200)]
    out = []
    for pair in zip(a, b):
        if out and out[-1][1] == pair:
            out[-1][0] += 1
        else:
            out.append([1, pair])
    return [(n, "%s/%s" % p) for n, p in out]


def start_state(path):
    regress.run(dict(frames=BEFORE + 1, replay="spring_breeze.txt"), "--save-at", str(BEFORE), path)
    return path


def menu_state(path):
    """on the board with the games, after a file was chosen where everything is done"""
    done = [o for at in range(0x7F0A, 0x7F11) for o in ("--poke", "%X=FF@1700-%d" % (at, MENU - 20))]
    regress.run(dict(frames=MENU + 1, replay="spring_breeze.txt"), "--save-at", str(MENU), path, *done)
    return path


def map_state(path):
    keys = path + ".txt"
    with open(os.path.join(regress.ROOT, "tests", "replays", "spring_breeze.txt")) as f, open(keys, "w") as g:
        at = 0                      # the same up to the stage, then only A from time to time
        for line in f:
            n = line.split("#")[0].split()
            if n and at < BEFORE:
                g.write("%d %s\n" % (min(int(n[0]), BEFORE - at), n[1]))
                at += int(n[0])
        g.write("%d .\n" % (SHOWN + 200 - BEFORE) + "4 A\n36 .\n" * 14)
    pokes = ["%s=%X@%d-%d" % (a, v, BEFORE + 1, BEFORE + 3) for a, v in PLACE(1, 0, 0).items()]
    pokes += ["%s=%X@%d-%d" % (a, v, SHOWN + 100, SHOWN + 100) for a, v in {"7394": 3, "3334": 15, "73A4": 1}.items()]
    regress.run(dict(frames=ON_MAP + 1, replay=os.path.abspath(keys)), "--save-at", str(ON_MAP), path, *[o for p in pokes for o in ("--poke", p)])
    os.remove(keys)
    return path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("places", nargs="*")
    ap.add_argument("--frames", type=int, default=900)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--jobs", type=int, default=regress.JOBS)
    ap.add_argument("--exit", type=int, choices=range(5))
    ap.add_argument("--menus", type=int, default=0)
    ap.add_argument("--map", type=int, default=0)
    ap.add_argument("--two", action="store_true")
    ap.add_argument("--weak", action="store_true")
    ap.add_argument("--steady", action="store_true")
    ap.add_argument("--coverage", action="store_true")
    ap.add_argument("--pictures")
    ap.add_argument("--wide", type=int, default=0)
    args = ap.parse_args()
    chosen = [tuple(map(int, p.split("."))) for p in args.places] or [()]
    places = [r[:3] for r in rooms.rooms() if any(r[:len(c)] == c for c in chosen)]
    if args.exit is not None:
        places = [p for p in places if p[2] == 0 and (p[0] < 7 or args.exit != 4)]      # the others have no ending
    for d in (OUT, args.pictures):
        if d:
            os.makedirs(d, exist_ok=True)
    start = time.time()
    what, state = visit, start_state(os.path.join(OUT, "start%d.state" % os.getpid()))
    if args.menus:
        os.remove(state)
        places, what, state = range(args.menus), menu, menu_state(os.path.join(OUT, "menu%d.state" % os.getpid()))
    if args.map:
        os.remove(state)
        places, what, state = range(args.map), from_map, map_state(os.path.join(OUT, "map%d.state" % os.getpid()))
    results = []
    misses, seen, modes, files, bad, interpreted, total = collections.Counter(), set(), set(), [], 0, 0, 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for v in pool.map(lambda p: what(p, state, args), places):
            if v["bad"]:
                bad += 1
                print("%s: %s" % (v["base"], v["bad"]), flush=True)
            results.append(v)
            if not v["bad"]:
                files.append(v["base"] + ".coverage")
            modes |= v["modes"]
            interpreted += v["interpreted"]
            total += v["total"]
            seen |= v["seen"]
            for at, n in v["misses"]:
                misses[at] += n
    os.remove(state)
    if args.wide:
        print("%d attempts, %d pixels wide, modes %s; %d went wrong; %d of %d pictures late; no place for an object in %d of the attempts; %d sudden changes; %.0f s" % (
            len(places), args.wide, " ".join(map(str, sorted(modes))), bad, sum(v.get("late", 0) for v in results), sum(v.get("frames", 0) for v in results),
            sum(v.get("full", 0) > 0 for v in results), sum(len(v.get("sudden", ())) for v in results), time.time() - start))
        appear.report([(os.path.basename(v["base"]), v.get("sudden", ())) for v in results])
        return bad
    print("%d attempts, %d rooms seen, modes %s; %d went wrong; %.3f %% of the instructions interpreted, from %d places; %.0f s" % (
        len(places), len(seen), " ".join(map(str, sorted(modes))), bad, 100 * interpreted / max(1, total), len(misses), time.time() - start))
    for (a, w), n in misses.most_common(6):
        print("    from %06X/%d: %d" % (a, w, n))
    if args.coverage:
        files = [f for f in files if os.path.exists(f)]
        print("%d new entries, %d new instructions" % regress.merge(files))
        for f in files:
            os.remove(f)
    return bad


if __name__ == "__main__":
    sys.exit(main())
