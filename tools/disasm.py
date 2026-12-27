"""Finds the code of the game that runs on the SA-1, and divides it into functions.

A place in the code is a node: (24-bit address, M * 2 + X), as the widths of the
registers decide how long instructions are.

* Functions begin at the entries in the config, at the targets of calls, in jump tables, at
  constants given to routines or variables that take the address of code, and where the interpreter
  saw something jump (tests/coverage*.txt).
* Each is followed through branches and jumps. On the way the analysis knows constants in
  A, X and Y and what lies on the stack, and so the widths after PLP.
* Some routines take their own return address from the stack and keep it: they let the script of
  an object wait. What follows such a call is an entry of its own. This is found out, not configured.
* What several functions share becomes a function of its own, so that in the end every node
  belongs to exactly one.

As a program: prints what was found.
    python tools/disasm.py [--list ADDRESS]
"""
import collections
import glob
import os
import re
import sys

import yaml

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bytecode  # noqa: E402
import m65816  # noqa: E402
import rom  # noqa: E402

CONFIG = os.path.join(rom.ROOT, "config", "super-star.yaml")
STOPS = {0x00, 0x02, 0x42, 0xDB}        # BRK, COP, WDM, STP: the game has none, so this is not code
LEFT_OUT = {0xCB, 0xFB, 0x40}           # WAI, XCE, RTI: left to the interpreter


def load_config():
    with open(CONFIG) as f:
        cfg = yaml.safe_load(f) or {}
    for k in ("entries", "pointer_tables", "not_code", "data_follows", "code_variables", "object_tables"):
        cfg[k] = cfg.get(k) or []
    cfg["data_follows"] = {int(str(a), 16) for a in cfg["data_follows"]}
    cfg["code_variables"] = {int(str(a), 16): b for a, b in dict(cfg["code_variables"] or {}).items()}
    for k in ("tables_behind", "script_arguments", "script_reads", "names", "code_arguments", "table_sizes", "hooks"):
        cfg[k] = {int(str(a), 16): v for a, v in (cfg.get(k) or {}).items()}
    return cfg


def load_coverage(paths=None):
    """-> nodes where something jumped to, nodes that ran"""
    entered, ran = set(), set()
    for p in paths if paths is not None else sorted(glob.glob(os.path.join(rom.ROOT, "tests", "coverage*.txt"))):
        for line in open(p):
            w = line.split()
            if w[0] == "E":
                entered.add((int(w[1], 16), int(w[2])))
            elif w[0] == "X":
                a, mx = int(w[1], 16), int(w[2])
                ran.add((a, mx))
                for d in w[3] if len(w) > 3 else "":
                    a += int(d)
                    ran.add((a, mx))
    return entered, ran


class Function:
    def __init__(self):
        self.exits = set()      # widths it returns with
        self.takes = False      # takes its return address from the stack
        self.tails = set()      # entries it goes on to with its own return address on top
        self.calls = set()


class Analyzer:
    def __init__(self, cfg=None, coverage=None):
        self.data = rom.load()
        self.cfg = cfg or load_config()
        self.entered, self.ran = load_coverage(coverage)
        self.origin = {}                            # entry -> why
        self.functions = {}
        self.insns = {}                             # node -> Insn, None = no code
        self.next = collections.defaultdict(set)    # node -> nodes it can go to inside a function
        self.after_call = {}                        # node of a call -> node behind it, or None if it does not come back
        self.jumps_out = {}                         # node -> entries of a jump table
        self.users = collections.defaultdict(set)   # function -> functions that have to know when it changes
        self.not_code = [tuple(int(x, 16) for x in r.split("-")) for r in self.cfg["not_code"]]
        self.unknown_jumps = {}
        self.guess = {}                             # tables of unknown size: address -> bank of the targets
        self.read = {}
        self.scripts, self.bad_scripts = set(), []  # places in scripts that were read
        self.queue = collections.deque()
        self.queued = set()

    # ---- reading ----
    def byte(self, a):
        o = rom.offset(a)
        return None if o is None else self.data[o]

    def number(self, a, n):
        v = 0
        for i in range(n):
            b = self.byte((a & 0xFF0000) | (a + i & 0xFFFF))
            if b is None:
                return None
            v |= b << 8 * i
        return v

    def decode(self, node):
        if node not in self.insns:
            pc, mx = node
            op, ins = self.byte(pc), None
            if op is not None and op not in STOPS and not any(a <= pc <= b for a, b in self.not_code):
                n = m65816.size(op, mx >> 1, mx & 1)
                v = self.number(pc + 1, n - 1) if n > 1 else 0
                if v is not None:
                    ins = m65816.Insn(op, m65816.NAMES[op], m65816.MODES[op], n, v)
            self.insns[node] = ins
        return self.insns[node]

    # ---- finding ----
    def entry(self, node, why):
        if self.byte(node[0]) is None:
            return False
        if node not in self.origin:
            self.origin[node] = why
            self.functions[node] = Function()
            self.revisit(node)
        return True

    def revisit(self, node):
        if node not in self.queued:
            self.queued.add(node)
            self.queue.append(node)

    def run(self):
        cfg = self.cfg
        for e in cfg["entries"]:
            a, _, mx = str(e).partition("/")
            self.entry((int(a, 16), int(mx or 0)), "config")
        for t in cfg["pointer_tables"]:
            self.pointer_table(t)
        for t in cfg["object_tables"]:
            at = int(str(t["at"]), 16)
            for i in range(t["count"]):
                self.object(self.number(at + 4 * i, 2), self.number(at + 4 * i + 2, 2), "object %d" % i)
        for node in sorted(self.entered):
            self.entry(node, "coverage")
        while self.queue:
            while self.queue:
                node = self.queue.popleft()
                self.queued.discard(node)
                self.follow(node)
            self.guess_tables()
        self.divide()
        return self

    def guess_tables(self):
        """Tables whose size nothing tells: they go on as long as what they point to looks like code."""
        code = {n[0] for n, i in self.insns.items() if i}
        for at, bank in list(self.guess.items()):
            here, first = at, 0x10000
            while here not in code and (here & 0xFFFF) < first and here - at < 0x100:
                p = self.number(here, 2)
                if p is None or not self.plausible(bank | p):
                    break
                if p > at & 0xFFFF:
                    first = min(first, p)
                self.entry((bank | p, 0), "guessed from table %06X" % at)
                here += 2

    def plausible(self, a, mx=0):
        if a & 0xFFFF < 0x8000 and not a & 0x800000:
            return False
        for _ in range(12):
            ins = self.decode((a, mx))
            if ins is None or ins.op in LEFT_OUT or (ins.mode == "imm8" and ins.name in ("REP", "SEP") and ins.value & 0xCF):
                return False
            if ins.name in ("RTS", "RTL", "JMP", "JML", "BRA", "BRL", "JSR", "JSL"):
                return True
            if ins.name in ("REP", "SEP"):
                mx = mx & ~(ins.value >> 4) if ins.name == "REP" else mx | ins.value >> 4 & 3
            a = (a & 0xFF0000) | (a + ins.size & 0xFFFF)
        return True

    def object(self, low, bank, why):
        """how an object is run: bit 14 of the word with the bank says by code, else by a script"""
        if bank & 0x4000:
            if self.plausible((bank & 0xFF) << 16 | low):
                self.entry(((bank & 0xFF) << 16 | low, 0), why)
        else:
            self.script((bank & 0xFF) << 16 | low, bytecode.OBJECT, why)

    def script(self, at, kind, why):
        code, bad = bytecode.walk(self.number, at, kind, self.scripts, self.reads)
        self.bad_scripts += [(b, why) for b in bad]
        for a in sorted(code):
            if self.plausible(a):
                self.entry((a, 0), "script of " + why)

    def reads(self, a, mx=0, depth=0):
        """how many bytes of the script that called it a routine takes: it moves $3D"""
        if a in self.cfg["script_reads"]:
            return self.cfg["script_reads"][a]
        if (a, mx) in self.read or depth > 6:
            return self.read.get((a, mx), 0)
        self.read[a, mx] = 0
        n, at, seen, todo, w = 0, a, set(), [], mx
        while (at, w) not in seen:
            seen.add((at, w))
            ins = self.decode((at, w))
            if ins is None or ins.op in (0x60, 0x6B, 0x40, 0x6C, 0x7C, 0xDC):
                break
            if ins.op == 0xE6 and ins.value == 0x3D:
                n += 1
            to = m65816.target(at, ins) if ins.mode in ("rel", "rell", "jump", "far") else None
            if ins.op in (0x20, 0x22):
                n += self.reads(to, w, depth + 1)
            elif ins.name in ("REP", "SEP"):
                w = w & ~(ins.value >> 4 & 3) if ins.name == "REP" else w | ins.value >> 4 & 3
            at = to if ins.name in ("BRA", "BRL", "JMP", "JML") else (at & 0xFF0000) | (at + ins.size & 0xFFFF)
        self.read[a, mx] = n
        return n

    def pointer_table(self, t):
        at, size, step = int(str(t["at"]), 16), t.get("size", 3), t.get("step", t.get("size", 3))
        for i in range(t.get("count", 0x100)):
            p = self.number(at + i * step, size)
            if p is None:
                continue
            if "count" not in t and p & 0xFFFF and not self.plausible(p):
                break
            if size == 2:
                p |= int(str(t["bank"]), 16) << 16 if "bank" in t else at & 0xFF0000
            if p & 0xFFFF:
                self.entry((p + t.get("add", 0), t.get("widths", 0)), "table %06X" % at)

    def jump_table(self, pc, mx, at, limit):
        """Its size: from the config, or up to the code that follows, or from the comparison before it."""
        n = self.cfg["table_sizes"].get(pc)
        out, first = [], 0x10000
        while len(out) < (n or limit or 0x100):
            here = at + 2 * len(out)
            if n is None and here >= first:
                return out
            p = self.number((pc & 0xFF0000) | (here & 0xFFFF), 2)
            if p is None or (n is None and not self.plausible((pc & 0xFF0000) | p, mx)):
                break
            out.append(p)
            if p > at:
                first = min(first, p)
        if n or limit:
            return out
        self.unknown_jumps[pc] = 0x7C
        self.guess[(pc & 0xFF0000) | at] = pc & 0xFF0000
        return []

    def follow(self, start):
        f = self.functions[start]
        before = (set(f.exits), f.takes)
        seen = set()
        # (node, A, X, Y, limit for an index, stack); on the stack: ("p", widths) or a number of bytes; "below" = its return address was taken
        todo = [(start, None, None, None, None, ())]
        while todo:
            node, a, x, y, limit, stack = todo.pop()
            if node in seen:
                continue
            seen.add(node)
            if node != start and node in self.functions and not stack:
                f.tails.add(node)
                self.users[node].add(start)
                self.merge(f, self.functions[node])
                continue
            ins = self.decode(node)
            if ins is None:
                continue
            pc, mx = node
            m, w = mx >> 1, mx & 1
            op, name, mode = ins.op, ins.name, ins.mode
            after = (pc & 0xFF0000) | (pc + ins.size & 0xFFFF)

            def go(to, widths=mx, a=a, x=x, y=y, limit=limit, stack=stack, note=True):
                if note:
                    self.next[node].add((to, widths))
                todo.append(((to, widths), a, x, y, limit, stack))

            if op in LEFT_OUT:
                if op == 0xFB:
                    self.entry((after, mx), "after XCE")
                continue
            if op in m65816.BRANCHES:
                go(m65816.target(pc, ins))
                go(after)
            elif name in ("BRA", "BRL"):
                go(m65816.target(pc, ins))
            elif op in (0x4C, 0x5C):
                t = m65816.target(pc, ins)
                self.constant(t, a, x, y)
                go(t)
            elif op in (0x20, 0x22):
                t = m65816.target(pc, ins)
                self.constant(t, a, x, y)
                callee = (t, mx)
                f.calls.add(callee)
                back = [mx]
                if self.entry(callee, "call from %06X" % pc):
                    c = self.functions[callee]
                    self.users[callee].add(start)
                    if c.exits:
                        back = sorted(c.exits, key=lambda e: (e != mx, e))
                    elif c.takes:
                        back = []
                    if t in self.cfg["tables_behind"]:
                        self.table_behind(after, self.cfg["tables_behind"][t])
                    elif c.takes and t not in self.cfg["data_follows"]:
                        self.entry((after, 0), "waits at %06X" % pc)
                    for e in back[1:]:
                        self.entry((after, e), "widths after %06X" % pc)
                self.after_call[node] = (after, back[0]) if back else None
                if back:
                    self.next[node] = {(after, back[0])}
                    go(after, back[0], None, None, None, None, note=False)
                else:
                    self.next[node] = set()
            elif op in (0x7C, 0xFC):
                targets = [t for t in (((pc & 0xFF0000) | p, mx) for p in self.jump_table(pc, mx, ins.value, limit)) if self.entry(t, "table at %06X" % pc)]
                self.jumps_out[node] = targets
                if op == 0xFC:
                    self.after_call[node] = (after, mx)
                    go(after, mx, None, None, None, None)
                else:
                    for t in targets:
                        if not stack:
                            f.tails.add(t)
                            self.users[t].add(start)
                            self.merge(f, self.functions[t])
            elif op in (0x6C, 0xDC):
                self.unknown_jumps[pc] = op
            elif op in (0x60, 0x6B):
                if not stack:
                    f.exits.add(mx)
            else:
                nmx = mx
                if name == "REP":
                    nmx = mx & ~(ins.value >> 4 & 3)
                elif name == "SEP":
                    nmx = mx | (ins.value >> 4 & 3)
                elif name == "PLP":
                    if stack and isinstance(stack[-1], tuple):
                        nmx = stack[-1][1]
                    stack = stack[:-1]
                elif name in ("PHP", "PHA", "PHX", "PHY", "PHB", "PHK", "PHD", "PEA", "PEI", "PER"):
                    item = ("p", mx) if name == "PHP" else 2 - m if name == "PHA" else 2 - w if name in ("PHX", "PHY") else 1 if name in ("PHB", "PHK") else 2
                    if "below" not in stack:
                        stack = stack + (item,)
                elif name in ("PLA", "PLX", "PLY", "PLB", "PLD"):
                    n = 2 - m if name == "PLA" else 2 - w if name in ("PLX", "PLY") else 1 if name == "PLB" else 2
                    while n > 0 and stack and stack[-1] != "below":
                        top = stack[-1]
                        k = 1 if isinstance(top, tuple) else top
                        stack = stack[:-1] + ((k - n,) if k > n else ())
                        n -= k
                    if n > 0:
                        f.takes = True
                        stack = ("below",)
                elif name in ("TXS", "TCS"):
                    stack = ("below",)
                if name in ("STA", "STX", "STY") and mode in ("abs", "absx", "absy") and ins.value in self.cfg["code_variables"]:
                    v = {"STA": a, "STX": x, "STY": y}[name]
                    bank = pc & 0xFF0000 if self.cfg["code_variables"][ins.value] == "same" else 0
                    if isinstance(v, tuple):
                        self.guess[v[1]] = bank
                    elif v is not None and self.plausible(bank | v):
                        self.entry((bank | v, 0), "put into %04X" % ins.value)
                # constants
                imm = ins.value if mode in ("imm_m", "imm_x") else None
                if name == "LDA":
                    a = ("table", ins.value) if mode == "longx" and not m and ins.value >> 16 == pc >> 16 else imm if not m else None
                elif name == "LDX":
                    x = imm if not w else None
                elif name == "LDY":
                    y = imm if not w else None
                elif name == "TAX":
                    x = a
                elif name == "TAY":
                    y = a
                elif name == "TXA":
                    a = x
                elif name == "TYA":
                    a = y
                elif name == "TXY":
                    y = x
                elif name == "TYX":
                    x = y
                elif name in ("PLA", "ADC", "SBC", "AND", "ORA", "EOR", "XBA", "TDC", "TSC", "MVN", "MVP") or mode == "acc":
                    a = None
                elif name in ("INX", "DEX", "PLX", "TSX"):
                    x = None
                elif name in ("INY", "DEY", "PLY"):
                    y = None
                if name == "CMP" and mode == "imm_m" and ins.value <= 0x200:
                    limit = ins.value
                elif name == "AND" and mode == "imm_m":
                    limit = ins.value + 1 if ins.value + 1 & ins.value == 0 and ins.value < 0x100 else None
                elif name in ("LDA", "LDX", "PLA", "PLX"):
                    limit = None
                if name in ("MVN", "MVP"):
                    self.next[node].add(node)
                go(after, nmx, a, x, y, limit, stack)
        if (f.exits, f.takes) != before:
            for u in list(self.users[start]):
                self.revisit(u)

    def table_behind(self, at, how):
        """what an object does in each case, and maybe a full address for something else"""
        for i in range(how["words"]):
            p = self.number(at + 2 * i, 2)
            if self.plausible(at & 0xFF0000 | p):
                self.entry((at & 0xFF0000 | p, 0), "table behind a call at %06X" % at)
        if "far" in how:
            p = self.number(at + how["far"], 3)
            if p & 0xFFFF != 0xFFFF and self.byte(p) is not None and self.plausible(p):
                self.entry((p, 0), "table behind a call at %06X" % at)

    @staticmethod
    def merge(f, other):
        f.exits |= other.exits
        f.takes |= other.takes

    def constant(self, t, a, x, y):
        """routines that get the address of code"""
        kind = self.cfg["script_arguments"].get(t)
        how = self.cfg["code_arguments"].get(t) or kind and kind[:2]
        if not how:
            return
        r = {"A": a, "X": x, "Y": y}
        low, bank = r[how[0]], r[how[1]] if len(how) > 1 else None
        if kind:
            if isinstance(low, int) and isinstance(bank, int):
                if kind.endswith("object"):
                    self.object(low, bank, "one given to %06X" % t)
                elif bank < 0x100:
                    self.script(bank << 16 | low, bytecode.ANIMATION, "one given to %06X" % t)
        elif isinstance(low, int) and isinstance(bank, int) and bank < 0x100 and self.plausible(bank << 16 | low):
            self.entry((bank << 16 | low, 0), "given to %06X" % t)

    # ---- dividing ----
    def reach(self, entries):
        """nodes that belong to code, from the entries on"""
        seen, todo = set(entries), list(entries)
        while todo:
            n = todo.pop()
            if self.decode(n) is None:
                continue
            for t in self.next.get(n, ()):
                if t not in seen:
                    seen.add(t)
                    todo.append(t)
        return seen

    def divide(self):
        entries = set(self.functions)
        while True:
            self.owner = owner = {}
            shared = set()
            for e in sorted(entries):
                owner[e] = e
                todo = [e]
                while todo:
                    n = todo.pop()
                    if self.decode(n) is None:
                        continue
                    for t in self.next.get(n, ()):
                        if t in entries or t in shared:
                            continue
                        if t not in owner:
                            owner[t] = e
                            todo.append(t)
                        elif owner[t] != e:
                            shared.add(t)
            if not shared:
                break
            for t in shared:
                self.origin.setdefault(t, "shared")
            entries |= shared
        self.bodies = collections.defaultdict(list)
        for n, e in owner.items():
            self.bodies[e].append(n)
        for b in self.bodies.values():
            b.sort()

    def bad(self):
        """nodes that cannot be code"""
        return sorted(n for n in self.owner if self.insns[n] is None)


def name(node):
    return "f_%06X" % node[0] + ("" if not node[1] else "_m%dx%d" % (node[1] >> 1, node[1] & 1))


def main():
    an = Analyzer().run()
    if len(sys.argv) == 3 and sys.argv[1] == "--list":
        at = int(sys.argv[2], 16)
        for e in sorted({an.owner[n] for n in an.owner if n[0] == at}):
            print("%s: %s" % (name(e), an.origin[e]))
            for n in an.bodies[e]:
                ins = an.insns[n]
                print("  %06X  %s" % (n[0], m65816.text(n[0], ins, an.cfg["names"]) if ins else "no code"))
        return
    kinds = collections.Counter(re.sub(r" (at |from |after |to )?[0-9A-F]{6}.*", "", w) for w in an.origin.values())
    print("%d functions, %d instructions, %d bytes" % (len(an.bodies), len(an.owner), sum(an.insns[n].size for n in an.owner if an.insns[n])))
    print("found by: " + ", ".join("%s %d" % k for k in kinds.most_common()))
    print("by bank: " + " ".join("%02X:%d" % k for k in sorted(collections.Counter(n[0] >> 16 for n in an.owner).items())))
    both = collections.Counter(n[0] for n in an.owner)
    print("addresses with several widths: %d" % sum(v > 1 for v in both.values()))
    bad = an.bad()
    print("no code: %d places, in %d functions: %s" % (len(bad), len({an.owner[n] for n in bad}), " ".join("%s(%s)" % (name(n), an.origin[an.owner[n]]) for n in bad[:12])))
    print("scripts: %d instructions; %d places that are none: %s" % (len(an.scripts), len(an.bad_scripts), " ".join("%06X(%s)" % b for b in an.bad_scripts[:12])))
    print("jumps to unknown places: " + " ".join("%06X:%02X" % k for k in sorted(an.unknown_jumps.items())))
    missing = sorted(an.ran - set(an.owner))
    print("ran, but not found: %d of %d %s" % (len(missing), len(an.ran), " ".join("%06X/%d" % n for n in missing[:20])))


if __name__ == "__main__":
    main()
