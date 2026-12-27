"""Do objects appear suddenly inside the wide picture? They should come in at its edges.

    python tools/appear.py LOG ...

LOG: from super-star --object-log (slot:kind:drawn:x,y; drawn is 2 if the place is one of the screen, not of the room). tools/visit.py --wide uses this for every room it goes to. Looks at the part
of the picture that the console did not show, for objects that are drawn for the first time, or for the last
time, well inside it and not beside another one, from which a shot, a star or an item may come.
"""
import collections
import sys

INSIDE = 24             # pixels
HIDDEN = 12             # frames it was not drawn: less is a kind of blinking
BESIDE = 56             # pixels
NEW_ROOM = 40           # frames after a room was entered, or the picture jumped
OLD = 3                 # frames: others were just made there, such as explosions


def sudden(path):
    """-> [(what, kind, frame, age, x, y, slot)], with what = "appears" or "vanishes", x from the left edge of the wide picture"""
    out, known, room, since = [], {}, None, 0
    with open(path) as f:
        for line in f:
            frame, mode, width, at, place, *objects = line.split()
            frame, width, at = int(frame), int(width), int(at)
            if (mode, place) != room:
                room, since = (mode, place), frame
            now = {}
            for o in objects:
                slot, kind, drawn, xy = o.split(":")
                now[int(slot)] = (kind, drawn == "1") + tuple(map(int, xy.split(",")))
            quiet = mode in ("3", "13", "14") and frame - since > NEW_ROOM

            def alone(slot, x, y):
                return all(abs(o[2] - x) + abs(o[3] - y) > BESIDE for s, o in now.items() if s != slot and o[1])

            def beside(x, y):
                return (INSIDE < x + at < at - INSIDE or at + 256 + INSIDE < x + at < width - INSIDE) and 0 < y < 160

            for slot, (kind, drawn, x, y) in now.items():
                k = known.get(slot)
                if not k or k["last"] != frame - 1 or k["kind"] != kind:
                    k = known[slot] = dict(kind=kind, born=frame, drawn=-99, place=None)
                k["last"] = frame
                if drawn:
                    if quiet and frame - k["drawn"] > HIDDEN and beside(x, y) and alone(slot, x, y):
                        out.append(("appears", kind, frame, frame - k["born"], x + at, y, slot))
                    k["drawn"], k["place"] = frame, (x, y)
            for slot in [s for s, k in known.items() if k["last"] < frame]:
                k = known.pop(slot)
                if quiet and k["drawn"] == frame - 1 and beside(*k["place"]) and alone(slot, *k["place"]):
                    out.append(("vanishes", k["kind"], frame, frame - k["born"], k["place"][0] + at, k["place"][1], slot))
    return out


def report(found, most=12):
    """found: [(name of the run, sudden())]"""
    kinds = collections.defaultdict(list)
    for name, events in found:
        for what, kind, *rest in events:
            kinds[what, kind].append((name, rest))
    for (what, kind), l in sorted(kinds.items(), key=lambda k: -len(k[1]))[:most]:
        print("  kind %-4s %-8s %4d:" % (kind, what, len(l)), "; ".join("%s frame %d age %d at %d,%d slot %d" % ((n,) + tuple(r)) for n, r in l[:3]))


if __name__ == "__main__":
    logs = [(p, sudden(p)) for p in sys.argv[1:]]
    report(logs, 99)
    print("%d sudden changes in %d runs" % (sum(len(e) for _, e in logs), len(logs)))
