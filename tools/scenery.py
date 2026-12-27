"""Makes scenery for the wide picture: what stands beside a room, and beside a background that does not repeat.

    python tools/scenery.py OUT.bin

Rooms are maps of blocks. Behind the last column of a room, each block is taken from a place in some room with the
same blocks where the surroundings look the same: what is next to it towards the room, and above and below. If its
neighbours come from the same place, too, that is best, as whole trees and pillars stay whole.

The result is made of the game's own maps, so like gen/ it must not be shared. Format: see runtime/wide.c.
"""
import collections
import os
import struct
import sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rom  # noqa: E402
import rooms  # noqa: E402
import walls  # noqa: E402

DATA = rom.load()
BLOCKS = 8              # columns of 24 pixels: (598 - 248) / 2 are needed
TILES = 48              # columns of 8 pixels, for backgrounds
NO_REPEAT = 188, 217, 219, 220, 221, 226     # backgrounds with an edge that shows (their numbers as packed things)
AVOID = [0x0E, 0x0F, 0x3E, 0x54, 0x8E, 0x8F] + list(range(0x5A, 0x60)) + list(range(0x70, 0x79))   # kinds of blocks: ladders, doors, fuses, what can be broken
SOLID = range(0x50, 0x79)
ONCE = {246: range(0x05, 0x24)}         # blocks that belong to one thing: Halberd's reactor
THEATRE = 233, 6                        # its rooms (blocks, graphics) are continued by runtime/wide.c
RING = 219              # the background of King Dedede's ring
RING_ROOM = 247         # blocks of the ring; on both sides of it are 2 columns of spectators
CHOICES = 48
NONE = -1               # in canvases: not in a room
REVERSED = [int("{:08b}".format(i)[::-1], 2) for i in range(256)]


def number(at, n=2):
    o = rom.offset(at)
    return int.from_bytes(DATA[o:o + n], "little")


def unpack(at):
    """the packed data there, as $00:889A does it"""
    o, out = rom.offset(at), bytearray()
    while DATA[o] != 0xFF:
        kind, n = DATA[o] >> 5, (DATA[o] & 31) + 1
        o += 1
        if kind == 7:
            kind, n = DATA[o - 1] >> 2 & 7, ((DATA[o - 1] & 3) << 8 | DATA[o]) + 1
            o += 1
        if kind == 0:
            out += DATA[o:o + n]
            o += n
        elif kind == 1:
            out += DATA[o:o + 1] * n
            o += 1
        elif kind == 2:
            out += DATA[o:o + 2] * n
            o += 2
        elif kind == 3:
            out += bytes((DATA[o] + i) & 255 for i in range(n))
            o += 1
        else:
            p = DATA[o] << 8 | DATA[o + 1]
            o += 2
            for i in range(n):
                out.append(REVERSED[out[p + i]] if kind == 5 else out[p - i] if kind == 6 else out[p + i])
    return bytes(out)


def item(i):
    """address of a packed thing by its number, $01:80DB"""
    return number((number(0xFF0002) + 3 * i) | 0xFF0000, 3)


class Room:
    def __init__(self, at):
        self.at = at
        self.head = [number(at + i, 1) for i in range(0x3A)]
        y = 0x3A
        for _ in range(6):
            y += number(at + y)
        self.w, self.h = number(at + y + 2), number(at + y + 4)
        m, n = unpack(at + y + 6), self.w * self.h
        self.map = (np.frombuffer(m[:n], np.uint8).astype(int) | np.frombuffer(m[n:2 * n], np.uint8).astype(int) << 8).reshape(self.h, self.w) & 0x3FF
        self.graphics, self.blocks, self.far = self.head[0x18], self.head[0x1B] | self.head[0x1C] << 8, self.head[0x20]
        self.far_graphics, self.kind = self.head[0x1D], self.head[4]


def pixels(graphics, entries):
    """8x8 pictures of tiles, as numbers of colours with the palette"""
    bits = np.unpackbits(np.frombuffer(graphics, np.uint8)).reshape(-1, 32, 8)
    tiles = sum(bits[:, [2 * y + p % 2 + p // 2 * 16 for y in range(8)]].astype(int) << p for p in range(4))
    out = np.zeros((len(entries), 8, 8), int)
    for i, e in enumerate(entries):
        t = tiles[e & 0x3FF] if e & 0x3FF < len(tiles) else np.zeros((8, 8), int)
        if e & 0x4000:
            t = t[:, ::-1]
        if e & 0x8000:
            t = t[::-1]
        out[i] = np.where(t, t + (e >> 10 & 7) * 16, 0)
    return out


class Grower:
    """knows maps that are made of the same pieces, and continues one of them to the right"""
    def __init__(self, maps, picture, avoid=(), solid=()):
        self.solid = set(solid)
        self.picture = picture                  # piece -> 2D array, for places where nothing known fits
        height = max(m.shape[0] for m in maps) + 4
        parts = []
        for m in maps:
            p = np.full((height, m.shape[1] + 4), NONE)
            p[2:2 + m.shape[0], 2:-2] = m
            parts.append(p)
        self.canvas = np.concatenate(parts, 1)
        self.avoid = np.isin(self.canvas, list(avoid)) if avoid else np.zeros(self.canvas.shape, bool)
        self.is_solid = np.isin(self.canvas, list(solid)) if solid else self.avoid
        self.after = collections.defaultdict(list)      # piece -> places to the right of it
        c = self.canvas
        for y, x in zip(*np.nonzero((c[:, :-1] != NONE) & (c[:, 1:] != NONE))):
            self.after[c[y, x]].append((y, x + 1))
        self.after = {k: np.array(v) for k, v in self.after.items()}
        self.stacked = set(zip(*(a.tolist() for a in (c[:-1][c[1:] != NONE], c[1:][c[1:] != NONE]))))
        ids, first = np.unique(c, return_index=True)
        self.any = np.array([np.unravel_index(f, c.shape) for i, f in zip(ids, first) if i != NONE])
        self.edges = {}

    def misfit(self, a, b, below):
        """how different are two pieces where they touch? 0 to 1"""
        k = a, b, below
        if k not in self.edges:
            p, q = self.picture(a), self.picture(b)
            self.edges[k] = float(np.mean(p[-1] != q[0]) if below else np.mean(p[:, -1] != q[:, 0]))
        return self.edges[k]

    def grow(self, m, n):
        """-> n more columns to the right of m, as a map"""
        c, h = self.canvas, m.shape[0]
        near = np.full(h + 4, NONE)
        far = near.copy()
        near[2:-2] = m[:, -1]
        far[2:-2] = m[:, -2] if m.shape[1] > 1 else NONE
        source = [None] * h
        out = np.zeros((h, n), int)
        for column in range(n):
            choices, costs, back = [], [], []
            for y in range(h):
                a = int(near[y + 2])
                places = self.after.get(a)
                if places is not None:
                    py, px = places[:, 0], places[:, 1]
                    cost = np.zeros(len(places))
                    for dy, dx, weight in ((-1, 1, 1.0), (1, 1, 1.0), (0, 2, .6), (-2, 1, .5), (2, 1, .5), (-1, 2, .3), (1, 2, .3)):
                        want = (near if dx == 1 else far)[y + 2 + dy]
                        x = px - dx
                        there = c[np.clip(py + dy, 0, c.shape[0] - 1), x]
                        cost += weight * ((there != want) & (want != NONE)) * np.where(there == NONE, .5, 1)
                    if source[y] is not None:
                        cost += .5 * ((py != source[y][0]) | (px != source[y][1] + 1))
                    cost += 5.0 * self.avoid[py, px]
                    if a in self.solid and int(far[y + 2]) in self.solid:       # rock stays rock
                        cost += 1.5 * ~self.is_solid[py, px]
                    # among equals, not always the first one
                    cost += .05 * ((py * 31 + px * 17 + column * 7 + y * 3) % 13) / 13
                else:
                    places = self.any
                    cost = np.array([4 + 6 * self.misfit(a, int(c[p[0], p[1]]), False) for p in places]) if a != NONE else np.zeros(len(places))
                best = np.argsort(cost, kind="stable")[:CHOICES]
                places, cost = places[best], cost[best]
                if y:
                    before, sums = choices[-1], costs[-1]
                    step = np.empty((len(before), len(places)))
                    up = c[before[:, 0], before[:, 1]].tolist()
                    here = c[places[:, 0], places[:, 1]].tolist()
                    same = (before[:, None, 0] + 1 == places[None, :, 0]) & (before[:, None, 1] == places[None, :, 1])
                    for i, u in enumerate(up):
                        for j, v in enumerate(here):
                            step[i, j] = .7 if (u, v) in self.stacked else 3 + 4 * self.misfit(u, v, True)
                    step[same] = 0
                    total = sums[:, None] + step
                    pick = np.argmin(total, 0)
                    back.append(pick)
                    cost = cost + total[pick, np.arange(len(places))]
                choices.append(places)
                costs.append(cost)
            k = int(np.argmin(costs[-1]))
            for y in range(h - 1, -1, -1):
                source[y] = tuple(choices[y][k])
                out[y, column] = c[source[y]]
                if y:
                    k = int(back[y - 1][k])
            far, near = near, np.full(h + 4, NONE)
            near[2:-2] = out[:, column]
        return out


class Mirrored(Grower):
    """the same to the left; everything is seen in a mirror"""
    def __init__(self, maps, picture, avoid=(), solid=()):
        super().__init__([m[:, ::-1] for m in maps], lambda i: picture(i)[:, ::-1], avoid, solid)

    def grow(self, m, n):
        return super().grow(m[:, ::-1], n)[:, ::-1]


def block_picture(graphics, table):
    done = {}

    def picture(i):
        if i not in done:
            e = [table[(k * 0x5A0 + i * 2)] | table[k * 0x5A0 + i * 2 + 1] << 8 for k in range(9)]
            p = pixels(graphics, e)
            done[i] = np.block([[p[3 * y + x] for x in range(3)] for y in range(3)])
        return done[i]
    return picture


def grow_rooms(group):
    """the rooms with the same blocks and graphics -> [(address, height, left columns + right columns)]"""
    blocks, graphics, rows = group
    all_rooms = {a: Room(a) for a in rows}
    if blocks == RING_ROOM:
        return [(a, r.h, np.tile(r.map[:, [0, 1, -2, -1]], BLOCKS // 2)) for a, r in all_rooms.items()]
    table = unpack(item(blocks))
    picture = block_picture(unpack(item(graphics)), table)
    maps = [r.map for r in all_rooms.values()]
    kinds = table[0x32A0:0x32A0 + 0x2D0]
    avoid = [i for i in range(len(kinds)) if kinds[i] in AVOID or i in ONCE.get(blocks, ())]
    # the upper half of a door
    under = collections.defaultdict(list)
    for m in maps:
        for u, v in zip(m[:-1].ravel().tolist(), m[1:].ravel().tolist()):
            under[u].append(v < len(kinds) and kinds[v] in (0x0F, 0x8F))
    avoid += [i for i, v in under.items() if i not in avoid and sum(v) > .8 * len(v)]
    solid = [i for i in range(len(kinds)) if kinds[i] in SOLID]
    right, left = Grower(maps, picture, avoid, solid), Mirrored(maps, picture, avoid, solid)
    return [(a, r.h, np.concatenate([left.grow(r.map, BLOCKS), right.grow(r.map, BLOCKS)], 1)) for a, r in all_rooms.items() if r.w * 24 < 640]


def grow_background(which):
    """a map of 8x8 tiles; the left one is seen in a mirror as well, but its tiles are not changed"""
    number_, graphics = which
    at = item(number_)
    w, h = number(at), number(at + 2)
    m = np.frombuffer(unpack(at + 4), "<u2").astype(int)[:w * h].reshape(h, w)
    if number_ == RING:         # it repeats, but not the names above it, only the lamps between them
        sides = m[:, [i % w for i in list(range(-TILES, 0)) + list(range(w, w + TILES))]]
        sides[:4] = m[:4, 36:39][:, [(i - 36) % 3 for i in list(range(-TILES, 0)) + list(range(w, w + TILES))]]
        return number_, h, sides
    ids = np.unique(m).tolist()
    p = dict(zip(ids, pixels(unpack(item(graphics)), [i & 0xFC00 | (i & 0x3FF) - 0x280 & 0x3FF for i in ids])))
    return number_, h, np.concatenate([Mirrored([m], p.get).grow(m, TILES), Grower([m], p.get).grow(m, TILES)], 1)


def main():
    import concurrent.futures
    groups = collections.defaultdict(list)
    for a in sorted({r[3] for r in rooms.rooms()}):
        r = Room(a)
        if r.kind != 255 and r.blocks and (r.blocks, r.graphics) != THEATRE:
            groups[r.blocks, r.graphics].append(a)
    work = sorted(((b, g, rows) for (b, g), rows in groups.items()), key=lambda w: -len(w[2]))
    out = []
    with concurrent.futures.ProcessPoolExecutor(min(12, os.cpu_count() or 1)) as pool:
        far = pool.map(grow_background, sorted({(r.far, r.far_graphics) for r in map(Room, sorted({r[3] for r in rooms.rooms()})) if r.far in NO_REPEAT}))
        for part in pool.map(grow_rooms, work):
            out += part
        out += far
    out += walls.walls(unpack)
    out.sort(key=lambda t: t[0])
    # number; for each: address, rows, where; then the blocks, row by row, 16 bits each
    head, body = struct.pack("<I", len(out)), b""
    for a, h, m in out:
        head += struct.pack("<III", a, h, len(body))
        body += m.astype("<u2").tobytes()
    data = head + body
    old = None
    if os.path.exists(sys.argv[1]):
        with open(sys.argv[1], "rb") as f:
            old = f.read()
    if data != old:
        with open(sys.argv[1], "wb") as f:
            f.write(data)
    print("scenery for %d rooms and backgrounds, %d bytes" % (len(out), len(data)))


if __name__ == "__main__":
    main()
