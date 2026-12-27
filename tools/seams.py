"""Looks for places where the wide picture gives away that its sides were added.

    python tools/seams.py [WHAT ...] [--wide PIXELS] [--every N] [--frames N] [--pictures DIR] [--jobs N]

WHAT: games      every game from the board with the games: its title, story and start
      exits      every stage is finished, so the story, map or start of the next one follows; game over, too
      G[.S[.R]]  these rooms, a moment without playing
Without it: games and exits.

Two things are searched for:
  still   the same pattern is in the middle and beside it, and only in the middle it changes
  edge    a long, straight vertical edge where the original picture ends or in the added part, sharper than any
          in the middle

Neither is a proof: a wall may well end somewhere. --pictures keeps the worst picture of everything reported.
"""
import argparse
import concurrent.futures
import glob
import os
import shutil
import subprocess
import sys
import time

# NumPy reserves memory for each thread it may use, up to 2 GB in every process of the pool. It needs only one.
for name in "OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS":
    os.environ.setdefault(name, "1")
import numpy as np  # noqa: E402
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import regress  # noqa: E402
import rooms  # noqa: E402
import visit  # noqa: E402

OUT = os.path.join(regress.ROOT, "build", "seams")
# the way on the board from the first game
GAMES = {"breeze": "", "race": "R", "wishes": "RR", "dyna": "D", "cave": "DR", "meta": "RRD", "megaton": "RRDD", "sounds": "RRDDL",
         "samurai": "RRDDR", "arena": "RRDDRR"}
PIC = 256
HIDDEN = 8              # columns at the edge of the original picture where the game shows nothing
STILL = 40              # pixels in a row of tiles
EDGE = 40               # lines


def keys_file(name, keys):
    path = os.path.join(OUT, name + ".txt")
    with open(path, "w") as f:
        f.write("".join("%d %s\n" % k for k in keys))
    return path


def game(name, state):
    keys = [(visit.MENU + 110, ".")] + [k for c in GAMES[name] for k in ((6, c), (24, "."))] + [(20, ".")] + [(4, "A"), (66, ".")] * 60
    return ["--load", state, "--replay", keys_file(name, keys)], visit.MENU + 130, 6000


def place(p, state):
    options = ["--load", state]
    for at, v in visit.PLACE(*p).items():
        options += ["--poke", "%s=%X@%d-%d" % (at, v, visit.BEFORE + 1, visit.BEFORE + 3)]
    return options


def leave(p, state):
    """p: game, stage, way to leave"""
    name = "exit%d_%d_%d" % p
    options = place((p[0], p[1], 0), state) + ["--replay", keys_file(name, [(4400, ".")] + [(4, "A"), (70, ".")] * 28)]
    for at, v in {"7394": p[2], "3334": 15, "73A4": 1}.items():
        options += ["--poke", "%s=%X@4400-4400" % (at, v)]
    return options, 4420, 6400


def hashes(picture, y):
    """a number for each square of 8x8 pixels that begins at line y, by its left edge; is it more than one colour?"""
    band = picture[y:y + 8]
    column = np.zeros(band.shape[1], np.uint64)
    for line in band:
        column = (column ^ line) * np.uint64(0x100000001B3)
    out = np.zeros(band.shape[1] - 7, np.uint64)
    for i in range(8):
        out = (out ^ column[i:len(column) - 7 + i]) * np.uint64(0x100000001B3)
    changes = np.cumsum(np.concatenate([[0], (band[:, 1:] != band[:, :-1]).any(0)]))
    return out, changes[7:] - changes[:-7] > 2


def still(before, after, at):
    """-> pixels, line: the most in one row of tiles"""
    best = 0, 0
    for y in range(0, before.shape[0] - 7, 8):
        a, rich = hashes(before, y)
        b, _ = hashes(after, y)
        x = np.arange(len(a))
        middle = (x >= at + HIDDEN) & (x <= at + PIC - 8 - HIDDEN)
        side = (x <= at - 8) | (x >= at + PIC)
        same = a == b
        moving = np.setdiff1d(a[middle & rich & ~same], a[middle & same])
        n = int((side & same & np.isin(a, moving)).sum())
        best = max(best, (n, y))
    return best


def edges(picture, at):
    """-> lines, x: the longest vertical edge in the added part that is longer than all in the middle"""
    rgb = np.stack([picture >> 16 & 255, picture >> 8 & 255, picture & 255], -1).astype(int)
    sharp = np.abs(np.diff(rgb, axis=1)).max(-1) > 40           # between x and x + 1
    run, longest = np.zeros(sharp.shape[1], int), np.zeros(sharp.shape[1], int)
    for line in sharp:
        run = np.where(line, run + 1, 0)
        longest = np.maximum(longest, run)
    x = np.arange(len(longest))
    middle = (x >= at + HIDDEN) & (x < at + PIC - 1 - HIDDEN)
    known = longest[middle].max()
    outside = np.where(middle, 0, longest)
    worst = int(outside.argmax())
    return (int(outside[worst]), worst) if outside[worst] > max(EDGE, known) else (0, 0)


def look(job, args):
    name, (options, begin, end) = job
    if args.frames:
        end = min(end, begin + args.frames)
    folder = os.path.join(OUT, "%s_%d" % (name, args.wide))
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    p = subprocess.run([regress.EXE, "--headless", "--frames", str(end), "--wide", str(args.wide), "--shots", folder, str(args.every), "--shots-from", str(begin),
                        "--object-log", folder + ".log"] + options, capture_output=True, text=True)
    if p.returncode:
        return name, 0, [(0, "exit", 0, p.returncode, 0, 0)]
    where = {}
    with open(folder + ".log") as f:
        for line in f:
            v = line.split(None, 5)
            where[int(v[0])] = int(v[1]), int(v[3])
    found, before, pictures = {}, None, 0
    for path in sorted(glob.glob(os.path.join(folder, "*.bmp"))):
        frame = int(path[-10:-4])
        mode, at = where.get(frame, (-1, (args.wide - PIC) // 2))
        rgb = np.asarray(Image.open(path).convert("RGB")).astype(np.uint64)
        picture = rgb[..., 0] << np.uint64(16) | rgb[..., 1] << np.uint64(8) | rgb[..., 2]
        pictures += 1
        what = [("edge",) + edges(picture.astype(int), at)]
        if before is not None and before[1:] == (mode, at) and (before[0] != picture).any():
            what.append(("still",) + still(before[0], picture, at))
        for kind, n, w in what:
            if n >= (STILL if kind == "still" else EDGE):
                key = kind, mode, w // 8
                count = found.get(key, (0, 0, 0, 0))[0] + 1
                worse = n > found.get(key, (0, 0, 0, 0))[1]
                found[key] = (count,) + ((n, w, frame) if worse else found[key][1:])
                if worse and args.pictures:
                    shutil.copy(path, os.path.join(args.pictures, "%s_%d_%s_%d_%d.bmp" % (name, args.wide, kind, mode, w // 8)))
        before = picture, mode, at
    shutil.rmtree(folder)
    os.remove(folder + ".log")
    return name, pictures, sorted((-c, kind, mode, n, w, frame) for (kind, mode, _), (c, n, w, frame) in found.items())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("what", nargs="*")
    ap.add_argument("--wide", type=int, default=598)
    ap.add_argument("--every", type=int, default=10)
    ap.add_argument("--frames", type=int, default=0)
    ap.add_argument("--pictures")
    ap.add_argument("--jobs", type=int, default=regress.JOBS)
    args = ap.parse_args()
    for d in (OUT, args.pictures):
        if d:
            os.makedirs(d, exist_ok=True)
    begin = time.time()
    own = os.getpid()
    start, board = visit.start_state(os.path.join(OUT, "start%d.state" % own)), visit.menu_state(os.path.join(OUT, "board%d.state" % own))
    everywhere, jobs = sorted({r[:3] for r in rooms.rooms()}), []
    for w in args.what or ["games", "exits"]:
        if w == "games":
            jobs += [(g, game(g, board)) for g in GAMES]
        elif w == "exits":
            stages = sorted({p[:2] for p in everywhere if p[0] < 7})
            jobs += [("exit%d_%d_%d" % (s + (k,)), leave(s + (k,), start)) for s in stages for k in ((3, 2, 4) if s[1] == 0 else (3,))]
        else:
            chosen = tuple(map(int, w.split(".")))
            jobs += [("room%d_%d_%d" % p, (place(p, start), visit.BEFORE + 20, visit.SHOWN + 300)) for p in everywhere if p[:len(chosen)] == chosen]
    reported = 0
    with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
        for name, n, found in pool.map(look, jobs, [args] * len(jobs)):
            for count, kind, mode, size, where, frame in found:
                print("%-12s %-5s mode %2d: %3d %s at %s %3d, worst at frame %d; in %d of %d pictures" % (
                    name, kind, mode, size, "lines" if kind == "edge" else "pixels", "column" if kind == "edge" else "line", where, frame, -count, n))
            reported += len(found)
    os.remove(start)
    os.remove(board)
    print("%d runs, %d pixels wide, %d things reported; %.0f s" % (len(jobs), args.wide, reported, time.time() - begin))


if __name__ == "__main__":
    main()
