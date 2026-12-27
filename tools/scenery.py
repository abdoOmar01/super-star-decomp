"""Makes scenery for the wide picture: what stands beside a room, and beside a background that does not repeat.

    python tools/scenery.py OUT.bin

Rooms are maps of blocks. Behind the last column of a room, each block is taken from a place in some room with the
same blocks where the surroundings look the same: what is next to it towards the room, and above and below. If its
neighbours come from the same place, too, that is best, as whole trees and pillars stay whole.

Then Mender looks at the result as a whole and repairs it, so that things do not end where they never do in the game.
This is done for several beginnings, and the best one is kept. tools/ends.py shows what is left.

The result is made of the game's own maps, so like gen/ it must not be shared. Format: see runtime/wide.c.
"""
import collections
import os
import struct
import sys

# NumPy reserves memory for each thread it may use, up to 2 GB in every process of the pool. It needs only one.
for name in "OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS":
    os.environ.setdefault(name, "1")
import numpy as np  # noqa: E402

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
VARIANTS, MOST_VARIANTS = 6, 40         # that are tried for each side of a room; the most if there still are flaws,
MOST_ROWS = 1200                        # but not more than so many rows in all
PIECES = 12             # so many places in the maps are tried after that
# Corrected by hand, where nothing in the game goes with the edge of the room. Address of the room: [(row, first of the 16
# added columns, blocks)]
BY_HAND = {
    0xF1D39A: [(9, 0, [0x1A3, 0x1A1, 0x1A3, 0x1A1, 0x1A3, 0x19B, 0x19B, 0x244]),        # Bubbly Clouds: ground for the tree
               (10, 0, [0x1A1, 0x1A3, 0x1A1, 0x1A3, 0x1A1, 0x19A, 0x19A, 0x19A]),
               (11, 0, [0x232] * 8)],
    0xF09193: [(21, 0, [0x001] * 8)],                                                   # the first room of the cave: even ground
}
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
        known = ids[ids != NONE]
        self.numbers = np.searchsorted(known, c)        # of the pieces, in known
        p = np.array([picture(int(i)) for i in known])
        # the price of a piece under another one
        self.under = np.array([3 + 4 * (e != p[:, 0]).mean(1) for e in p[:, -1]])
        for u, v in self.stacked:
            if u != NONE:
                self.under[np.searchsorted(known, u), np.searchsorted(known, v)] = .7
        self.left_edge = p[:, :, 0]

    def grow(self, m, n, variant=0):
        """-> n more columns to the right of m, as a map"""
        dice = np.random.RandomState(variant)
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
                    cost += .05 * ((py * 31 + px * 17 + column * 7 + y * 3) % 13) / 13 if not variant else .8 * dice.random_sample(len(places))
                else:
                    places = self.any
                    cost = 4 + 6 * (self.picture(a)[:, -1] != self.left_edge[self.numbers[places[:, 0], places[:, 1]]]).mean(1) if a != NONE else np.zeros(len(places))
                best = np.argsort(cost, kind="stable")[:CHOICES]
                places, cost = places[best], cost[best]
                if y:
                    before, sums = choices[-1], costs[-1]
                    step = self.under[self.numbers[before[:, 0], before[:, 1]][:, None], self.numbers[places[:, 0], places[:, 1]]]
                    same = (before[:, None, 0] + 1 == places[None, :, 0]) & (before[:, None, 1] == places[None, :, 1])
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

    def grow(self, m, n, variant=0):
        return super().grow(m[:, ::-1], n, variant)[:, ::-1]


def block_picture(graphics, table):
    done = {}

    def picture(i):
        if i not in done:
            e = [table[(k * 0x5A0 + i * 2)] | table[k * 0x5A0 + i * 2 + 1] << 8 for k in range(9)]
            p = pixels(graphics, e)
            done[i] = np.block([[p[3 * y + x] for x in range(3)] for y in range(3)])
        return done[i]
    return picture


def room_colours(room):
    """[colour, red green blue] from 0 to 1; what the room does not name is grey"""
    out, o = np.full((128, 3), .5), rom.offset(item(room.head[0x19]))
    if o is not None:
        n = min(DATA[o], 128)
        c = np.frombuffer(DATA[o + 2:o + 2 + 2 * n], "<u2").astype(int)
        out[:n] = np.stack([c >> 5 * i & 31 for i in range(3)], 1) / 31
    return out


def edge_differences(a, b, colours):
    """a, b: edges [block, pixel] that touch -> in how many pixels there is something on one side only, and how much the
    colours differ where there is something on both; both [block of a, block of b]"""
    def soft(e):            # neighbours mixed, as the grain of a texture does not matter
        c = colours[e] * (e != 0)[:, :, None]
        c, n = np.pad(c, ((0, 0), (1, 1), (0, 0))), np.pad((e != 0).astype(float), ((0, 0), (1, 1)))
        return (c[:, :-2] + c[:, 1:-1] + c[:, 2:]) / np.maximum(n[:, :-2] + n[:, 1:-1] + n[:, 2:], 1)[:, :, None]
    x, y, some = soft(a), soft(b), b != 0
    open_, tone = np.empty((len(a), len(b))), np.empty((len(a), len(b)))
    for i in range(len(a)):
        open_[i] = ((a[i] != 0) != some).sum(1)
        tone[i] = (np.abs(x[i] - y).mean(2) * ((a[i] != 0) & some)).mean(1)
    return open_, tone


def usual(tone, pairs):
    """how much colours differ at most where blocks touch in the game, but for a few places"""
    return max(.08, float(np.percentile(tone[pairs], 95)))


class Mender:
    """Growing goes on column by column, so half a tree may turn out to have nothing to stand on. This looks at what was
    grown as a whole: things that end where they never do in the game, or that
    touch something of quite another colour, cost much, four blocks that are nowhere together
    cost something, and changes cost a little. Whole columns and whole rows are chosen anew in turns, each in the best
    possible way, until nothing gets better."""
    CHANGE, STRANGE, CUT, TONE, FOUR = .5, 1.0, 9.0, 1.0, 2.5
    PIECE = 7.0             # for each row, if it is not grown but a piece of a map
    FEW = 64

    def __init__(self, maps, picture, colours, avoid=()):
        seen = np.unique(np.concatenate([m.ravel() for m in maps]))
        self.ids, self.maps = seen, maps
        self.number = {int(b): i for i, b in enumerate(seen)}
        n = len(seen)
        p = np.array([picture(int(b)) for b in seen])
        k = [self.numbers(m) for m in maps]
        # [left, right] and [upper, lower]
        self.beside, self.no_end = self.price(p[:, :, -1], p[:, :, 0], colours, [np.concatenate(q) for q in zip(*((m[:, :-1].ravel(), m[:, 1:].ravel()) for m in k))])
        self.below, self.no_floor = self.price(p[:, -1], p[:, 0], colours, [np.concatenate(q) for q in zip(*((m[:-1].ravel(), m[1:].ravel()) for m in k))])
        self.first, self.last = np.zeros(n), np.zeros(n)            # in the first and last row
        at_top, at_end = np.zeros(n, bool), np.zeros(n, bool)
        fours = set()
        for k in k:
            at_top[k[0]] = at_end[k[-1]] = True
            fours |= set(zip(*(q.ravel().tolist() for q in (k[:-1, :-1], k[:-1, 1:], k[1:, :-1], k[1:, 1:]))))
        self.fours = fours
        # two of the four -> the other two, as places in a table
        self.others = {}
        self.mark = np.zeros(n * n, bool)
        for a, b, c, d in fours:
            for side, two, place in (("left", (a, c), b * n + d), ("right", (b, d), a * n + c), ("above", (a, b), c * n + d), ("under", (c, d), a * n + b)):
                self.others.setdefault((side,) + two, []).append(place)
        self.others = {k: np.array(v) for k, v in self.others.items()}
        self.first[~at_top & (p[:, 0] != 0).any(1)] = 2
        self.last[~at_end & (p[:, -1] != 0).any(1)] = 2
        self.never = np.where(np.isin(seen, list(avoid)), 50.0, 0)

    def price(self, a, b, colours, seen):
        """-> prices of all pairs, and which of them are flaws"""
        open_, tone = edge_differences(a, b, colours)
        tone /= usual(tone, tuple(seen))
        out = self.STRANGE + self.CUT * np.minimum(open_ / 3, 1) + open_ / 8 + self.TONE * self.CUT * np.minimum(tone, 1.5) ** 2 / 2
        flaws = (open_ >= 3) | (tone > 1)
        out[tuple(seen)] = 0
        flaws[tuple(seen)] = False
        return out, flaws

    def numbers(self, m):
        return np.vectorize(self.number.__getitem__, otypes=[int])(m)

    def best(self, cost, step, known):
        """the cheapest way through the rows of cost, if step[i, j] is the price for j after i. known: (side, blocks)
        that are beside this way"""
        n = step.shape[1]
        few = min(n, self.FEW)
        pick = np.sort(np.argpartition(cost, few - 1, 1)[:, :few], 1)       # only the best of each row have a chance
        total, back = cost[0, pick[0]], []
        for i in range(1, len(cost)):
            a, b = pick[i - 1], pick[i]
            t = total[:, None] + step[a[:, None], b]
            places = a[:, None] * n + b
            for side, k in known:
                here = self.others.get((side, k[i - 1], k[i]))
                if here is not None:
                    self.mark[here] = True
                    t -= self.FOUR * self.mark[places]
                    self.mark[here] = False
            back.append(t.argmin(0))
            total = t[back[-1], np.arange(few)] + cost[i, b]
        way = [int(total.argmin())]
        for b in back[::-1]:
            way.append(int(b[way[-1]]))
        return [int(pick[i, k]) for i, k in enumerate(way[::-1])]

    def total(self, k, was, x0):
        k4 = k[:, x0 - 1:]
        strange = sum(q not in self.fours for q in zip(*(q.ravel().tolist() for q in (k4[:-1, :-1], k4[:-1, 1:], k4[1:, :-1], k4[1:, 1:]))))
        return (self.FOUR * strange + self.beside[k[:, :-1], k[:, 1:]].sum() + self.below[k[:-1, x0:], k[1:, x0:]].sum() + self.first[k[0, x0:]].sum()
                + self.last[k[-1, x0:]].sum() + self.never[k[:, x0:]].sum() + self.CHANGE * (k != was).sum())

    def mend(self, m, x0):
        """m: a map whose first x0 columns stay"""
        k = self.numbers(m)
        was, (h, w), n = k.copy(), k.shape, len(self.ids)
        price = np.full((h, w, n), self.CHANGE) + self.never
        np.put_along_axis(price, was[:, :, None], self.never[was][:, :, None], 2)
        price[0] += self.first
        price[-1] += self.last
        last = self.total(k, was, x0)
        for _ in range(12):
            for x in list(range(x0, w)) + list(range(w - 2, x0 - 1, -1)):
                cost = price[:, x] + self.beside[k[:, x - 1]]
                known = [("left", k[:, x - 1].tolist())]
                if x + 1 < w:
                    cost = cost + self.beside[:, k[:, x + 1]].T
                    known.append(("right", k[:, x + 1].tolist()))
                k[:, x] = self.best(cost, self.below, known)
            for y in list(range(h)) + list(range(h - 2, -1, -1)):
                cost = price[y, x0 - 1:].copy()
                cost[0] = 1e6
                cost[0, k[y, x0 - 1]] = 0
                known = []
                if y:
                    cost[1:] += self.below[k[y - 1, x0:]]
                    known.append(("above", k[y - 1, x0 - 1:].tolist()))
                if y + 1 < h:
                    cost[1:] += self.below[:, k[y + 1, x0:]].T
                    known.append(("under", k[y + 1, x0 - 1:].tolist()))
                k[y, x0 - 1:] = self.best(cost, self.beside, known)
            now = self.total(k, was, x0)
            if now >= last - 1e-6:
                break
            last = now
        last = self.total(k, was, x0)
        flaws = self.no_end[k[:, x0 - 1:-1], k[:, x0:]].sum() + self.no_floor[k[:-1, x0:], k[1:, x0:]].sum()
        return flaws, last - self.CHANGE * (k != was).sum(), self.ids[k]

    def pieces(self, m, n):
        """-> m continued by n columns that are together in one of the maps, the ones that fit best first"""
        end, found = self.numbers(m[:, -1:])[:, 0], []
        for known in self.maps:
            if known.shape[0] == m.shape[0]:
                k = self.numbers(known)
                for x in range(known.shape[1] - n + 1):
                    found.append((self.beside[end, k[:, x]].sum() + self.never[k[:, x:x + n]].sum(), len(found), known[:, x:x + n]))
        return [np.concatenate([m, f[2]], 1) for f in sorted(found, key=lambda f: f[:2])[:PIECES]]

    def best_of(self, grown, x0):
        """grown(i) is variant i of a map"""
        found, pieces, start = None, None, grown(0)
        most = max(VARIANTS, min(MOST_VARIANTS, MOST_ROWS // len(start)))
        for i in range(most + PIECES):
            if i >= most:
                if pieces is None:
                    pieces = self.pieces(start[:, :x0], start.shape[1] - x0)
                if i - most >= len(pieces):
                    break
            if i:
                start = grown(i) if i < most else pieces[i - most]
            flaws, price, new = self.mend(start, x0)
            if i >= most:
                price += self.PIECE * len(new)
            if not found or price < found[1]:
                found = flaws, price, new
            if i + 1 >= VARIANTS and not found[0]:
                break
        return found[2]


def grow_rooms(group):
    """sides of rooms with the same blocks and graphics -> [(address, side, columns)]. group: blocks, graphics, all rooms
    that have them, [(address, side)]"""
    blocks, graphics, rows, part = group
    all_rooms = {a: Room(a) for a in rows}
    if blocks == RING_ROOM:
        return [(a, side, np.tile(all_rooms[a].map[:, [0, 1, -2, -1]], BLOCKS // 4)) for a, side in part]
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
    out = []
    for side in "left", "right":
        some = [all_rooms[a].map for a, s in part if s == side]
        if not some:
            continue
        # to the left, everything is seen in a mirror
        turn = (lambda m: m) if side == "right" else (lambda m: m[:, ::-1])
        turned, seen = [turn(m) for m in maps], lambda i: turn(picture(i))
        grower, menders = Grower(turned, seen, avoid, solid), {}
        for a in [a for a, s in part if s == side]:
            m, palette = turn(all_rooms[a].map), all_rooms[a].head[0x19]
            if palette not in menders:
                menders[palette] = Mender(turned, seen, room_colours(all_rooms[a]), avoid)
            out.append((a, side, turn(menders[palette].best_of(lambda i: np.concatenate([m[:, -2:], grower.grow(m, BLOCKS, i)], 1), 2)[:, 2:])))
    return out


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
    small, same = {}, {}
    for (b, g), rows in groups.items():
        for a in rows:
            r = Room(a)
            if r.w * 24 < 640:
                small[a] = r
                same[a] = next(o for o in rows if o in small and np.array_equal(small[o].map, r.map))
    work = []           # portions of sides of rooms, the big ones first
    for (b, g), rows in groups.items():
        sides = sorted(((a, s) for a in rows if same.get(a) == a for s in ("left", "right")), key=lambda t: -small[t[0]].h)
        n = max(1, sum(small[a].h for a, _ in sides) // 50)
        work += [(b, g, rows, sides[i::n]) for i in range(n) if sides[i::n]]
    work.sort(key=lambda w: -sum(small[a].h for a, _ in w[3]) * len(w[2]))
    out = []
    with concurrent.futures.ProcessPoolExecutor(min(12, os.cpu_count() or 1)) as pool:
        far = pool.map(grow_background, sorted({(r.far, r.far_graphics) for r in map(Room, sorted({r[3] for r in rooms.rooms()})) if r.far in NO_REPEAT}))
        grown = {(a, side): m for part in pool.map(grow_rooms, work, chunksize=1) for a, side, m in part}
        for a, r in small.items():
            m = np.concatenate([grown[same[a], "left"], grown[same[a], "right"]], 1)
            for y, x, blocks in BY_HAND.get(a, ()):
                m[y, x:x + len(blocks)] = blocks
            out.append((a, r.h, m))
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
