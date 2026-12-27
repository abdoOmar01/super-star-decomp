"""Compare with another emulator, Mesen 2: the same replay in both, then memory and pictures.

    python tools/reference.py [REPLAY] [--frames N] [--every K] [--pictures DIR]

Expects Mesen.exe in build/ext/mesen, with a settings.json beside it so that it does not
touch another installation (see docs/reference.md). The two need not take exactly the same
time for everything, so each picture is compared with those of a few frames around it.
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import time
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MESEN = os.path.join(ROOT, "build", "ext", "mesen")
HEAD, MEMORY = 16, 0x2800
SEARCH = 4                      # frames
TOLERANCE = 9                   # of 255: the two round brightness differently


def rom_path():
    import rom
    return rom.find_rom()


def read(path):
    """-> {frame: memory}, {frame: picture as rows of (r, g, b)}"""
    data = np.memmap(path, dtype=np.uint8, mode="r")
    at, memory, pictures = 0, {}, {}
    while at + HEAD + MEMORY <= len(data):
        n, _, w, h = struct.unpack("<4I", data[at:at + HEAD].tobytes())
        memory[n] = data[at + HEAD:at + HEAD + MEMORY]
        at += HEAD + MEMORY
        p = data[at:at + w * h * 4].reshape(h, w, 4)[:, :, 2::-1]
        top = 7 if h == 239 else 0              # the lines around the 224 that are used
        pictures[n] = p[top:top + 224]          # still in the file: most are never needed
        at += w * h * 4
    return memory, pictures


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("replay", nargs="?", default=os.path.join(ROOT, "tests", "replays", "spring_breeze.txt"))
    ap.add_argument("--frames", type=int, default=3000)
    ap.add_argument("--every", type=int, default=30)
    ap.add_argument("--fresh", action="store_true", help="run Mesen even if its result is there already")
    ap.add_argument("--from", type=int, default=0, dest="first")
    ap.add_argument("--pictures", help="folder for the pictures that differ, both beside each other")
    args = ap.parse_args()
    name = os.path.splitext(os.path.basename(args.replay))[0]
    base = os.path.join(ROOT, "build", "reference", name)
    os.makedirs(os.path.dirname(base), exist_ok=True)
    rows = [line.split()[:2] for line in open(args.replay) if line.strip() and line[0] != "#"]
    with open(os.path.join(ROOT, "tools", "reference.lua")) as f:
        script = f.read()
    script = ("OUT=%s REPLAY={%s} LAST=%d EVERY=%d FROM=%d\n%s" % (
            '"%s"' % (base + ".mesen").replace("\\", "/"), ",".join('{%s,"%s"}' % (n, b) for n, b in rows), args.frames, args.every, args.first, script))
    # Mesen gives the same every time, so it only runs again when something changed
    with open(os.path.join(MESEN, "settings.json")) as f:
        key = hashlib.sha256((script + f.read()).encode()).hexdigest()
    try:
        with open(base + ".key") as f:
            known = f.read() == key and os.path.exists(base + ".mesen") and not args.fresh
    except FileNotFoundError:
        known = False
    # a copy per replay: several can run at the same time, each with an empty battery save
    home = base + "_mesen"
    if not os.path.exists(os.path.join(MESEN, "settings.json")):
        raise SystemExit("Mesen.exe and its settings.json are missing in build/ext/mesen, see docs/reference.md")
    if not os.path.exists(os.path.join(home, "Mesen.exe")):
        shutil.copytree(MESEN, home, ignore=shutil.ignore_patterns("Saves", "Debugger", "SaveStates"))
    start = time.time()
    exe = os.path.join(ROOT, "build", "cmake", "super-star.exe")
    ours = subprocess.Popen([exe, "--headless", "--original", "--replay", args.replay, "--frames", str(args.frames),
                             "--shots-from", str(args.first - SEARCH), "--compare", base + ".ours", str(args.every)])
    failed = 0
    if not known:
        shutil.rmtree(os.path.join(home, "Saves"), ignore_errors=True)
        if os.path.exists(base + ".key"):
            os.remove(base + ".key")
        with open(base + ".lua", "w") as f:
            f.write(script)
        failed = subprocess.call([os.path.join(home, "Mesen.exe"), "--testRunner", "--timeout=300", rom_path(), base + ".lua"],
                                 cwd=home, stdout=subprocess.DEVNULL)
    if ours.wait() or failed:
        raise SystemExit("one of the two did not finish: ours %s, Mesen %s" % (ours.returncode, failed))
    (m1, p1), (m2, p2) = read(base + ".ours"), read(base + ".mesen")
    due = args.frames // args.every - max(args.first - 1, 0) // args.every
    if len(m2) != due:
        raise SystemExit("Mesen wrote %d of %d pictures" % (len(m2), due))
    with open(base + ".key", "w") as f:
        f.write(key)
    exact, shift, worst = 0, 0, []
    for n, want in sorted(p2.items()):
        best = None
        want = want.astype(np.int16)
        for d in sorted(range(-SEARCH, SEARCH + 1), key=lambda d: abs(d - shift)):
            if n + d in p1:
                bad = float((np.abs(p1[n + d].astype(np.int16) - want).max(axis=2) > TOLERANCE).mean())
                if best is None or bad < best[0]:
                    best = (bad, d)
                if not bad:
                    break
        bad, shift = best
        exact += bad == 0
        memory = int((m1[n + shift] != m2[n]).sum())
        worst.append((bad, n, shift, memory))
    print("%s: %d of %d pictures the same, %.0f s" % (name, exact, len(p2), time.time() - start))
    same_time = [n for n in sorted(p2) if n in m1 and (m1[n] != m2[n]).any()]
    if same_time:
        n = same_time[0]
        where = np.flatnonzero(m1[n] != m2[n])
        print("  first difference in frame %d: %s" % (n, " ".join(
            "$%04X=%02X/%02X" % (a + (0x3000 if a < 0x800 else 0x5800), m1[n][a], m2[n][a]) for a in where[:12])))
    groups = []
    for bad, n, d, memory in worst:             # stretches with the same distance in time
        if not groups or groups[-1][2] != d:
            groups.append([n, n, d, 0, 0.0])
        g = groups[-1]
        g[1], g[3], g[4] = n, max(g[3], memory), max(g[4], bad)
    for a, b, d, memory, bad in groups:
        print("  frame %5d-%5d: ours %+d, at most %d of %d bytes and %.2f%% of a picture differ" % (a, b, d, memory, MEMORY, bad * 100))
    if args.pictures:
        from PIL import Image
        os.makedirs(args.pictures, exist_ok=True)
        for bad, n, d, _ in worst:
            if bad:
                both = np.concatenate([p1[n + d], p2[n]], axis=1).astype(np.uint8)
                Image.fromarray(both, "RGB").save(os.path.join(args.pictures, "%s_%05d.bmp" % (name, n)))


main()
