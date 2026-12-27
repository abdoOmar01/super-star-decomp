"""Looks for flaws in what tools/scenery.py adds beside the rooms: a thing that ends where in the game it never does
(half a tree, a branch without its bell), and blocks of quite different colours that never touch in the game.

    python tools/ends.py [gen/scenery.bin] [-v]        -v: every place

A few places are left: most of them are at the room's own edge, where the game has nothing that goes with it.
"""
import collections
import os
import struct
import sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rooms  # noqa: E402
import scenery as S  # noqa: E402


def load(name):
    """{address of a room: its added columns, 8 on the left and 8 on the right}"""
    with open(name, "rb") as f:
        b = f.read()
    n = struct.unpack_from("<I", b)[0]
    base, out, w = 4 + 12 * n, {}, 2 * S.BLOCKS
    for i in range(n):
        a, h, at = struct.unpack_from("<3I", b, 4 + 12 * i)
        if a > 0xFFFF and base + at + 2 * w * h <= len(b):
            out[a] = np.frombuffer(b, "<u2", h * w, base + at).reshape(h, w).astype(int)
    return out


def flaws(group, added):
    """group: rooms with the same blocks -> for each with something added: (room, [(column, row, side, cut, colour)])"""
    picture = S.block_picture(S.unpack(S.item(group[0].graphics)), S.unpack(S.item(group[0].blocks)))
    whole = {r.at: np.concatenate([added[r.at][:, :S.BLOCKS], r.map, added[r.at][:, S.BLOCKS:]], 1) for r in group if r.at in added}
    ids = np.unique(np.concatenate([m.ravel() for m in [r.map for r in group] + list(whole.values())]))
    p = np.array([picture(int(i)) for i in ids])
    wanted = [r for r in group if r.at in added]
    out = {r.at: [] for r in wanted}
    for side, a, b in (("right", p[:, :, -1], p[:, :, 0]), ("below", p[:, -1], p[:, 0])):
        def pairs(m):
            k = np.searchsorted(ids, m)
            return (k[:, :-1], k[:, 1:]) if side == "right" else (k[:-1], k[1:])
        seen = tuple(np.concatenate(q) for q in zip(*([e.ravel() for e in pairs(r.map)] for r in group)))
        known = {}          # by palette
        for r in wanted:
            if r.head[0x19] not in known:
                open_, tone = S.edge_differences(a, b, S.room_colours(r))
                most = S.usual(tone, seen)
                open_[seen] = tone[seen] = 0
                known[r.head[0x19]] = open_, tone / most
            open_, tone = known[r.head[0x19]]
            k = pairs(whole[r.at])
            for y, x in zip(*np.nonzero((open_[k] >= 3) | (tone[k] > 1))):
                out[r.at].append((int(x) - S.BLOCKS, int(y), side, int(open_[k][y, x]), float(tone[k][y, x])))
    return [(r, out[r.at]) for r in wanted]


def main():
    names = [a for a in sys.argv[1:] if a != "-v"]
    added, called, groups = load(names[0] if names else "gen/scenery.bin"), {}, collections.defaultdict(list)
    for r in rooms.rooms():
        called.setdefault(r[3], "%d.%d.%d" % tuple(r[:3]))
    for a in sorted(called):
        r = S.Room(a)
        if r.kind != 255 and r.blocks and (r.blocks, r.graphics) != S.THEATRE:
            groups[r.blocks, r.graphics].append(r)
    found = [f for g in groups.values() if any(r.at in added for r in g) for f in flaws(g, added)]
    places = [q for _, l in found for q in l]
    print("%d rooms with added scenery; something ends in %d places, colours do not match in %d; %d rooms are affected"
          % (len(found), sum(q[3] >= 3 for q in places), sum(q[3] < 3 for q in places), sum(bool(l) for _, l in found)))
    for r, l in sorted(found, key=lambda f: -len(f[1])):
        if l:
            print("%-7s %06X, %2d x %3d blocks: %3d cut, %3d colours, %d of all at the room's edge" % (
                called[r.at], r.at, r.w, r.h, sum(q[3] >= 3 for q in l), sum(q[3] < 3 for q in l), sum(q[2] == "right" and q[0] in (-1, r.w - 1) for q in l)))
            if "-v" in sys.argv:
                for q in l:
                    print("        column %3d row %3d, to the %s: %2d pixels open, colour %.1f" % q)


if __name__ == "__main__":
    main()
