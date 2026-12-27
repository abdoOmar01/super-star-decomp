"""The rooms of the game, from the table at $FF:000C.

As a program: prints them, one line per stage.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rom  # noqa: E402

TABLE = 0xFF000C


def rooms():
    """-> list of (game, stage, room, address of its description)"""
    data = rom.load()

    def number(at, n=2):
        o = rom.offset(0xFF0000 | at)
        return int.from_bytes(data[o:o + n], "little")

    def level(at, step):
        """offsets in a table that ends where the first thing it points to begins"""
        out, end = [], 0x10000
        while at < end:
            out.append(number(at))
            end = min(end, out[-1])
            at += step
        return out

    games = level(TABLE & 0xFFFF, 2)
    stage_tables = sorted(set(games))
    first_rooms = number(games[0])
    stages = []         # (game, stage, offset of the list of rooms)
    for g, at in enumerate(games):
        end = min([t for t in stage_tables if t > at] + [first_rooms])
        stages += [(g, s, number(at + 2 * s)) for s in range((end - at) // 2)]
    starts = sorted({t for _, _, t in stages})
    end_of_all = min(number(t, 3) & 0xFFFF for t in starts if number(t, 3) >> 16 == 0xFF) if any(number(t, 3) >> 16 == 0xFF for t in starts) else 0x10000
    out = []
    for g, s, at in stages:
        end = min([t for t in starts if t > at] + [end_of_all])
        for r in range((end - at) // 4):
            p = number(at + 4 * r, 3)
            if p >> 16 < 0xC0:
                break
            out.append((g, s, r, p))
    return out


def main():
    last = None
    for g, s, r, p in rooms():
        if (g, s) != last:
            print("%sgame %d stage %d:" % ("\n" if last else "", g, s), end="")
        last = g, s
        print(" %06X" % p, end="")
    print()


if __name__ == "__main__":
    main()
