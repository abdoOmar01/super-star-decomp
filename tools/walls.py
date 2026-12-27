"""Continues the walls behind framed text to both sides, for tools/scenery.py.

Such a wall is a map of 32 x 32 tiles with a frame in it. There are figures on it, which stand here and there on a plain
colour, or foods on a chequered ground. What the edge of the map cuts is made whole after one of the same kind; the
other places get more whole figures, which never touch each other. The same is made each time.
"""
import collections
import random
import numpy as np

SIDE = 44               # new columns on each side, as in runtime/grow.c
W = H = 32
FRAME = 3               # columns beside the frame
H_FLIP, V_FLIP = 0x4000, 0x8000
MARGIN = 4              # rows above and below the map, where figures may begin


def tiles(*spans):
    """numbers of tiles: single ones and (first, last)"""
    out = set()
    for s in spans:
        out |= set(range(s[0], s[1] + 1)) if isinstance(s, tuple) else {s}
    return out


# address of the packed map: the plain tile, the kinds of figures (the numbers of their tiles), the band
FIGURES = {
    0xE85314: (0x14, [tiles((0x02, 0x06), (0x12, 0x13), (0x15, 0x16), (0x22, 0x26), (0x30, 0x35)),              # star
                      tiles((0x08, 0x0C), 0x18, 0x19, 0x1B, 0x1C, (0x28, 0x2C), (0x36, 0x3B)),                  # crown
                      tiles(0x0D, 0x0E, 0x1D, 0x1E), tiles(0x2D, 0x2E, 0x3D, 0x3E), tiles(0x1A), tiles(0x3C),
                      tiles(0x07), tiles(0x17), tiles(0x20), tiles(0x27)], tiles(0x0F, 0x1F)),
    0xE8B6B8: (0x06, [tiles((0x01, 0x05), (0x10, 0x15), (0x20, 0x2E), (0x30, 0x35), 0x37, 0x38),                # wing
                      tiles((0x07, 0x0E), (0x17, 0x1E)), tiles(0x16)], set()),                                   # shell, star
}
FIGURES[0xE8B104] = FIGURES[0xE8B6B8]
CHEQUERED = 0xE9E84F, 0xEA4DE4


def neighbours(y, x):
    return [(y + dy, x + dx) for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dy or dx]


def components(m, kind):
    """the figures of a kind on the map: lists of places"""
    left = {(y, x) for y in range(H) for x in range(W) if m[y, x] & 0x3FF in kind}
    while left:
        todo, found = [left.pop()], []
        while todo:
            at = todo.pop()
            found.append(at)
            for n in neighbours(*at):
                if n in left:
                    left.remove(n)
                    todo.append(n)
        yield sorted(found)


def flipped(figure, flip):
    """a figure is {(y, x): entry}, with y and x from 0 on"""
    h, w = 1 + max(y for y, _ in figure), 1 + max(x for _, x in figure)
    return {(h - 1 - y if flip & V_FLIP else y, w - 1 - x if flip & H_FLIP else x): e ^ flip for (y, x), e in figure.items()}


def framed(m):
    """what the frame hides: rows and columns of its corners"""
    inside = np.argwhere((m & 0x3FF) == 0)
    return inside.min(0) - 1, inside.max(0) + 1


def whole_figures(maps, kinds, log):
    """for each kind, the figures that are nowhere cut"""
    out = []
    for kind in kinds:
        full = []
        for m in maps:
            (top, left), (bottom, right) = framed(m)
            for c in components(m, kind):
                # It has all tiles of its kind, and neither the frame nor the left or right edge cuts it. The upper and
                # lower edge may: then others have more tiles. Where two touch, there are still more.
                near = [n for at in c for n in neighbours(*at)]
                if {int(m[at]) & 0x3FF for at in c} == kind and not any(x in (-1, W) or (top <= y <= bottom and left <= x <= right) for y, x in near):
                    full.append({at: int(m[at]) for at in c})
        size = collections.Counter(map(len, full)).most_common(1)[0][0]
        out.append([{(y - min(v for v, _ in f), x - min(u for _, u in f)): e for (y, x), e in f.items()} for f in full if len(f) == size])
        log("%d whole figures with %d tiles, %d x %d" % (len(out[-1]), size, 1 + max(x for _, x in out[-1][0]), 1 + max(y for y, _ in out[-1][0])))
    return out


def continue_figures(m, plain, kinds, band, whole, log):
    (top, left), (bottom, right) = framed(m)
    ground = collections.Counter(int(e) for e in m.ravel() if e & 0x3FF == plain).most_common(1)[0][0]
    wide = {}                   # (y, x) -> entry; x from the left edge of the map

    def on_map(y, x):
        return 0 <= y < H and 0 <= x < W

    def seen(y, x):
        return on_map(y, x) and not (top <= y <= bottom and left <= x <= right)

    cut, weight = [], []
    for kind, some in zip(kinds, whole):
        found = [{at: int(m[at]) for at in c} for c in components(m, kind)]
        least = len(some[0])
        cut.append([f for f in found if len(f) != least])
        weight.append(sum(map(len, found)) / least)

    def fits(figure, y0, x0, gap):
        for y, x in figure:
            for v, u in (neighbours(y + y0, x + x0) + [(y + y0, x + x0)] if gap else [(y + y0, x + x0)]):
                if (v, u) in wide or (on_map(v, u) and m[v, u] & 0x3FF != plain):
                    return False
        return True

    # the band goes on in its direction
    for x in range(W, W + SIDE):
        for y in range(-MARGIN, H + MARGIN):
            before = wide.get((y - 1, x - 1)) if x > W else int(m[y - 1, W - 1]) if 0 < y <= H else 0
            if before and before & 0x3FF in band:
                wide[y, x] = before
    # what is cut by an edge
    for k, kind in enumerate(kinds):
        flips = [flipped(whole[k][0], i) for i in (0, H_FLIP, V_FLIP, H_FLIP | V_FLIP)]
        for here in cut[k]:
            if not any(x in (0, W - 1) for _, x in here):
                continue
            best, most = None, 0
            for f in flips:
                for (y, x), e in f.items():
                    for (v, u), t in here.items():
                        if e & 0xC3FF != t & 0xC3FF:
                            continue
                        placed = {(y1 + v - y, x1 + u - x): e for (y1, x1), e in f.items()}
                        shown = {p: e for p, e in placed.items() if seen(*p)}
                        right_ones = sum(p in here and (here[p] ^ e) & 0xC3FF == 0 for p, e in shown.items())
                        if right_ones > most and right_ones * 4 >= 3 * len(shown):
                            best, most = {p: e & 0xC3FF | t & 0x3C00 for p, e in placed.items() if not 0 <= p[1] < W}, right_ones
            if best is None:
                y, x = min(here)
                log("no whole figure for what is cut at row %d, column %d: tile %03X" % (y, x, here[y, x] & 0x3FF))
            else:
                wide.update({p: e for p, e in best.items() if p not in wide})
    # more of them, as many as on the map; the large ones first
    area = sum(seen(y, x) for y in range(H) for x in range(W))
    chance = random.Random(1)
    for begin in (-SIDE, W):
        for k in sorted(range(len(kinds)), key=lambda k: -len(whole[k][0])):
            some = whole[k]
            flips = [0] if len(some[0]) == 1 else [0, H_FLIP, V_FLIP, H_FLIP | V_FLIP]
            goal = weight[k] * SIDE * (H + 2 * MARGIN) / area
            have = sum(1 for (y, x), e in wide.items() if begin <= x < begin + SIDE and e & 0x3FF in kinds[k]) / len(some[0])
            for _ in range(4000):
                if have >= goal:
                    break
                f = flipped(chance.choice(some), chance.choice(flips))
                y0 = chance.randrange(-MARGIN, H + MARGIN - max(y for y, _ in f))
                x0 = begin + chance.randrange(0, SIDE - max(x for _, x in f))
                if fits(f, y0, x0, True):
                    wide.update({(y + y0, x + x0): e for (y, x), e in f.items()})
                    have += 1
    out = np.full((H, SIDE + W + SIDE), ground)
    out[:, SIDE:SIDE + W] = m
    for (y, x), e in wide.items():
        if 0 <= y < H:
            out[y, x + SIDE] = e
    return out


def continue_chequered(m, log):
    """squares of 2 x 2 tiles, and foods of 4 x 4, whose tiles are beside each other in the graphics"""
    out = np.zeros((H, SIDE + W + SIDE), int)
    out[:, SIDE:SIDE + W] = m
    foods = {0x30 | e & 0xC: e & 0xFC00 for e in m.ravel().tolist() if 0x30 <= e & 0x3FF < 0x70}
    chance = random.Random(3)
    for begin, x_of in ((0, lambda x: x % 4), (SIDE + W, lambda x: 28 + x % 4)):
        for x in range(begin, begin + SIDE):
            for y in range(H):
                out[y, x] = m[28 + y % 4, x_of(x - SIDE)]
        taken = []
        for _ in range(200):
            x, y = 2 * chance.randrange(1, (SIDE - 4) // 2), 2 * chance.randrange(0, (H - 4) // 2)
            if foods and len(taken) < 7 and all(abs(x - u) > 6 or abs(y - v) > 5 for u, v in taken):
                taken.append((x, y))
                b = sorted(foods)[len(taken) % len(foods)]
                for v in range(4):
                    out[y + v, begin + x:begin + x + 4] = [foods[b] | b + 16 * v + u for u in range(4)]
    log("%d kinds of food" % len(foods))
    return out


def check(at, wide, whole):
    """does every figure in the new columns stand alone and whole? What the ends of the new part cut does not count."""
    plain, kinds, band = FIGURES[at]
    wrong, seen, high, width = [], set(), wide.shape[0], wide.shape[1]
    new = {(y, x) for y in range(high) for x in range(width) if not SIDE <= x < SIDE + W and wide[y, x] & 0x3FF != plain and wide[y, x] & 0x3FF not in band}
    shapes = [{frozenset((p, e & 0xC3FF) for p, e in flipped(f[0], i).items()) for i in (0, H_FLIP, V_FLIP, H_FLIP | V_FLIP)} for f in whole]
    for start in sorted(new):
        if start in seen:
            continue
        todo, c = [start], set()
        while todo:
            p = todo.pop()
            if p in c:
                continue
            c.add(p)
            todo += [n for n in neighbours(*p) if n in new]
        seen |= c
        here = {(p, int(wide[p]) & 0xC3FF) for p in c}
        (y0, x0) = start
        # it must be what is visible of one figure at some place
        ok = False
        for forms in shapes:
            for f in forms:
                for (y, x), e in f:
                    if e == int(wide[start]) & 0xC3FF:
                        placed = {((v + y0 - y, u + x0 - x), t) for (v, u), t in f}
                        shown = {(p, t) for p, t in placed if 0 <= p[0] < high and 0 <= p[1] < width and not SIDE <= p[1] < SIDE + W}
                        ok |= here <= shown and all(int(wide[p]) & 0xC3FF == t for p, t in shown)
        if not ok:
            wrong.append((y0, x0 - SIDE, "%03X" % (wide[start] & 0x3FF)))
    return wrong


def walls(unpack, log=lambda s: None):
    """-> [(address, rows, map with SIDE more columns on both sides)]"""
    out = []
    maps = {at: np.frombuffer(unpack(at), "<u2").astype(int).reshape(H, W) for at in sorted(FIGURES) + sorted(CHEQUERED)}
    for at, m in maps.items():
        def say(text):
            log("%06X: %s" % (at, text))
        if at in FIGURES:
            plain, kinds, band = FIGURES[at]
            whole = whole_figures([maps[k] for k in FIGURES if FIGURES[k] is FIGURES[at]], kinds, say)
            out.append((at, H, continue_figures(m, plain, kinds, band, whole, say)))
            wrong = check(at, out[-1][2], whole)
            if wrong:
                say("not whole or not alone, at row, column, tile: %s" % wrong)
        else:
            out.append((at, H, continue_chequered(m, say)))
    return out
