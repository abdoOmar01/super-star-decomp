"""Loads the ROM. As a program: prints the path of the right one."""
import glob
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXPECTED_SHA1 = "cca1e67fa230bf4f60154f5ea55d06568229dc5d"


def find_rom():
    """the right ROM in the project folder, whatever its name"""
    files = sorted(glob.glob(os.path.join(glob.escape(ROOT), "*.sfc")) + glob.glob(os.path.join(glob.escape(ROOT), "*.smc")))
    seen = []
    for p in files:
        with open(p, "rb") as f:
            sha1 = hashlib.sha1(f.read()).hexdigest()
        if sha1 == EXPECTED_SHA1:
            return p
        seen.append("%s has SHA-1 %s" % (os.path.basename(p), sha1))
    raise SystemExit("Put the ROM of Kirby Super Star (USA) into %s\nIts SHA-1 must be %s: all code addresses belong to it.\n%s"
                     % (ROOT, EXPECTED_SHA1, "\n".join(seen) or "There is no .sfc file."))


def offset(address):
    """place in the ROM of what the processors see at a 24-bit address; None = no ROM there"""
    bank, a = address >> 16, address & 0xFFFF
    if bank >= 0xC0:
        return address & 0x3FFFFF
    if a < 0x8000 or bank & 0x40:
        return None
    return ((bank >> 5 & 1) | bank >> 7 << 1) << 20 | (bank & 0x1F) << 15 | (a & 0x7FFF)


def load():
    with open(find_rom(), "rb") as f:
        return f.read()


if __name__ == "__main__":
    sys.stdout.write(find_rom())
