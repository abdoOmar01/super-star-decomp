"""Write a replay from a list of key presses.

    python tools/replay.py OUT.txt FRAME:BUTTONS[*LENGTH] ...

Buttons as in --replay (BYsSUDLRAXlr), pressed for 5 frames unless LENGTH says otherwise.
"run:FROM-TO" fills a stretch with running, jumping, inhaling and swallowing to the right,
"fly:FROM-TO" with flying to the right, "doors:FROM-TO" with walking there and trying to enter doors.
"""
import sys


PATTERNS = {
    "run": ((70, "R"), (15, "RB"), (40, "R"), (30, "RY"), (15, "R"), (12, "D"), (8, "")),
    # some steps back now and then: many doors are just before a wall
    "doors": ((9, "R"), (4, ""), (4, "U"), (12, "")) * 6 + ((14, "RB"), (25, "R"), (25, "RY"), (30, ""))
             + ((8, "L"), (6, ""), (4, "U"), (12, "")) * 6 + ((60, "R"), (14, "RB"), (30, "R"), (14, "RB"), (30, "R")),
    "fly": ((10, "RB"), (12, "R")) * 12 + ((8, "RY"), (50, "R")),
}


def presses(words):
    for w in words:
        at, what = w.split(":")
        if at in PATTERNS:
            t, end = map(int, what.split("-"))
            while t < end:
                for n, b in PATTERNS[at]:
                    if b:
                        yield t, n, b
                    t += n
        else:
            b, _, n = what.partition("*")
            yield int(at), int(n or 5), b


def main():
    now, lines = 0, []
    for at, n, b in presses(sys.argv[2:]):
        if at < now:
            sys.exit("%d:%s begins before the one before it ends" % (at, b))
        if at > now:
            lines.append("%d ." % (at - now))
        lines.append("%d %s" % (n, b))
        now = at + n
    with open(sys.argv[1], "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


main()
