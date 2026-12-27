"""The two script languages of the game's objects, as far as needed to find code in them.

Objects are run either by code of their own or by a script for $00:928F. $00:9392 runs simpler
scripts, mostly for the pictures of an animation. Both share most of their instructions.

An instruction is known by the routine that does it. What follows its byte in the script:
  a number         so many bytes that do not matter here
  code             3 bytes, address of code. It may read more from the script
  code0            2 bytes, address of code in bank 0
  coden            1 byte, number of a routine in the table at $00:B84D
  goto, far goto   2 or 3 bytes, address in the script; maybe: it also goes on. call: the same, and comes back
  switch           a byte with the number of addresses that follow; goes on behind them as well
  end              nothing comes after it
"""
_WHAT = {
    0x9453: "end", 0x9463: "end", 0x9519: "end", 0x9570: "end",
    0x947A: "code", 0x9963: "code", 0x95E3: "code0", 0x9983: "coden",
    0x958F: "goto", 0x957C: "far goto", 0x952F: "maybe", 0x94F2: "far maybe", 0x95A9: "maybe", 0x95B5: "maybe", 0x94D1: "maybe",
    0x94EB: "maybe", 0x9544: "switch", 0x9597: "switch",
    0x946D: 1, 0x9491: 0, 0x9497: 1, 0x94B3: 0, 0x94B8: 0, 0x95C1: 3, 0x95D7: 2, 0x95EF: 2, 0x95FB: 2, 0x960B: 3, 0x962A: 3,
    0x963F: 4, 0x9652: 4, 0x9668: 2, 0x967B: 4, 0x969A: 4, 0x96AC: 3, 0x96B3: 5, 0x96EC: 1, 0x9703: 1, 0x971A: 1, 0x9731: 1,
    0x99D7: 0, 0x99E7: 0, 0x9748: 2, 0x975A: 2, 0x976C: 2, 0x977C: 2, 0x978C: 3, 0x97A4: 3, 0x97BC: 3, 0x97D5: 3, 0x97EE: 1,
    0x9806: 3, 0x982D: 3, 0x9854: 3, 0x9882: 3, 0x99A0: 2, 0x99AC: 1, 0x98C5: 2, 0x98B0: 1, 0x993C: 1, 0x9955: 0, 0x995C: 0,
    0x99F1: 2, 0x99FD: 2, 0x9A09: 2, 0x9A15: 2, 0x99BB: 1, 0x99C9: 1, 0x98D1: 4, 0x9902: 3, 0x9936: 5, 0x9A21: 0, 0x9A31: 2,
    0x9A3D: 2, 0x9A49: 2, 0x9A55: 2, 0x9A61: 0, 0x9A71: 2, 0x9A7D: 2, 0x9A89: 2, 0x9A95: 2, 0x9AA1: 0, 0x9AAD: 0, 0x9AB9: 2, 0x9AC5: 2}
OBJECT, ANIMATION = 0x92E4, 0x93E1      # tables of these routines
ROUTINES = 0x00B84D
NEW_OBJECT = 15         # of these: a byte, then the address of a script for an object


def walk(number, start, kind, seen, reads):
    """-> (addresses of code, places that make no sense). number(address, size) reads the ROM; reads(address):
    how much the code there takes from the script; seen: places that were walked before, is added to"""
    code, bad, todo = set(), [], [start]
    while todo:
        at = todo.pop()
        while (kind, at) not in seen:
            seen.add((kind, at))
            bank, here = at & 0xFF0000, at
            op = number(at, 1)
            if op is None:
                bad.append(here)
                break
            at += 1
            if kind == ANIMATION:       # the lowest bit: how long it waits follows
                at += op & 1
                n = op >> 1
                ok = n < 57
            else:                       # from $40 on: how long it waits is the lower half
                n = op if op < 0x40 else 50 + (op >> 4)
                ok = True
            what = _WHAT.get(number(kind + 2 * n, 2)) if ok else None
            if what is None:
                bad.append(here)
                break
            if what == "end":
                break
            if isinstance(what, int):
                at += what
            elif what == "code":
                to = number(at, 3)
                code.add(to)
                at += 3 + (reads(to) if number(kind + 2 * n, 2) == 0x9963 else 0)
            elif what == "code0":
                code.add(number(at, 2))
                at += 2
            elif what == "coden":
                r = number(at, 1)
                to = number(ROUTINES + 3 * r, 3)
                if r >= 24:
                    bad.append(here)
                    break
                code.add(to)
                if r == NEW_OBJECT and kind == OBJECT:
                    todo.append(number(at + 2, 3))
                at += 1 + reads(to)
            elif what == "switch":
                n = number(at, 1)
                todo += [bank | number(at + 1 + 2 * i, 2) for i in range(n)]
                at += 1 + 2 * n
            else:
                size = 3 if what.startswith("far") else 2
                to = number(at, size)
                todo.append(to if size == 3 else bank | to)
                if what.endswith("goto"):
                    break
                at += size
            at = bank | at & 0xFFFF
    return code, bad
