"""The instructions of the 65816."""
import collections

_NAMES = """BRK ORA COP ORA TSB ORA ASL ORA PHP ORA ASL PHD TSB ORA ASL ORA BPL ORA ORA ORA TRB ORA ASL ORA CLC ORA INC TCS TRB ORA ASL ORA
JSR AND JSL AND BIT AND ROL AND PLP AND ROL PLD BIT AND ROL AND BMI AND AND AND BIT AND ROL AND SEC AND DEC TSC BIT AND ROL AND
RTI EOR WDM EOR MVP EOR LSR EOR PHA EOR LSR PHK JMP EOR LSR EOR BVC EOR EOR EOR MVN EOR LSR EOR CLI EOR PHY TCD JML EOR LSR EOR
RTS ADC PER ADC STZ ADC ROR ADC PLA ADC ROR RTL JMP ADC ROR ADC BVS ADC ADC ADC STZ ADC ROR ADC SEI ADC PLY TDC JMP ADC ROR ADC
BRA STA BRL STA STY STA STX STA DEY BIT TXA PHB STY STA STX STA BCC STA STA STA STY STA STX STA TYA STA TXS TXY STZ STA STZ STA
LDY LDA LDX LDA LDY LDA LDX LDA TAY LDA TAX PLB LDY LDA LDX LDA BCS LDA LDA LDA LDY LDA LDX LDA CLV LDA TSX TYX LDY LDA LDX LDA
CPY CMP REP CMP CPY CMP DEC CMP INY CMP DEX WAI CPY CMP DEC CMP BNE CMP CMP CMP PEI CMP DEC CMP CLD CMP PHX STP JML CMP DEC CMP
CPX SBC SEP SBC CPX SBC INC SBC INX SBC NOP XBA CPX SBC INC SBC BEQ SBC SBC SBC PEA SBC INC SBC SED SBC PLX XCE JSR SBC INC SBC""".split()

# by the lower five bits; the exceptions follow
_COLUMNS = {0x01: "indx", 0x03: "sr", 0x04: "dp", 0x05: "dp", 0x06: "dp", 0x07: "indl", 0x08: "imp", 0x09: "imm_m", 0x0A: "acc", 0x0B: "imp",
            0x0C: "abs", 0x0D: "abs", 0x0E: "abs", 0x0F: "long", 0x10: "rel", 0x11: "indy", 0x12: "ind", 0x13: "sry", 0x14: "dpx", 0x15: "dpx",
            0x16: "dpx", 0x17: "indly", 0x18: "imp", 0x19: "absy", 0x1A: "acc", 0x1B: "imp", 0x1C: "absx", 0x1D: "absx", 0x1E: "absx", 0x1F: "longx"}
_MODES = {0x00: "imm8", 0x02: "imm8", 0x42: "imm8", 0xC2: "imm8", 0xE2: "imm8", 0x20: "jump", 0x4C: "jump", 0x22: "far", 0x5C: "far",
          0x6C: "jump_ind", 0xDC: "jump_ind", 0x7C: "jump_table", 0xFC: "jump_table", 0x40: "imp", 0x60: "imp", 0x80: "rel", 0x82: "rell",
          0x62: "rell", 0x44: "move", 0x54: "move", 0xA0: "imm_x", 0xA2: "imm_x", 0xC0: "imm_x", 0xE0: "imm_x", 0xF4: "word", 0xD4: "dp",
          0x14: "dp", 0x1C: "abs", 0x96: "dpy", 0xB6: "dpy", 0xBE: "absy", 0x9C: "abs",
          0x5A: "imp", 0x7A: "imp", 0xDA: "imp", 0xFA: "imp", 0x8A: "imp", 0x9A: "imp", 0xAA: "imp", 0xBA: "imp", 0xCA: "imp", 0xEA: "imp"}
_SIZE = {"imp": 1, "acc": 1, "abs": 3, "absx": 3, "absy": 3, "long": 4, "longx": 4, "jump": 3, "far": 4, "jump_ind": 3, "jump_table": 3,
         "rell": 3, "move": 3, "word": 3}
NAMES = _NAMES
MODES = [_MODES.get(op) or _COLUMNS[op & 0x1F] for op in range(256)]
BRANCHES = {0x10: "!sa1.fn", 0x30: "sa1.fn", 0x50: "!sa1.fv", 0x70: "sa1.fv", 0x90: "!sa1.fc", 0xB0: "sa1.fc", 0xD0: "!sa1.fz", 0xF0: "sa1.fz"}

Insn = collections.namedtuple("Insn", "op name mode size value")


def size(op, m, x):
    mode = MODES[op]
    return 3 - m if mode == "imm_m" else 3 - x if mode == "imm_x" else _SIZE.get(mode, 2)


def target(pc, ins):
    """24-bit address a branch, jump or call with a fixed target goes to"""
    bank, after = pc & 0xFF0000, pc + ins.size
    if ins.mode == "rel":
        return bank | (after + (ins.value ^ 0x80) - 0x80 & 0xFFFF)
    if ins.mode == "rell":
        return bank | (after + ins.value & 0xFFFF)
    if ins.mode == "jump":
        return bank | ins.value
    return ins.value


_FORMS = {"dp": "$%02X", "dpx": "$%02X,x", "dpy": "$%02X,y", "ind": "($%02X)", "indx": "($%02X,x)", "indy": "($%02X),y", "indl": "[$%02X]",
          "indly": "[$%02X],y", "sr": "$%02X,s", "sry": "($%02X,s),y", "abs": "$%04X", "absx": "$%04X,x", "absy": "$%04X,y", "long": "$%06X",
          "longx": "$%06X,x", "imm8": "#$%02X", "word": "#$%04X", "move": "$%04X", "jump_table": "($%04X,x)"}


def text(pc, ins, names=None):
    if ins.mode in ("imp", "acc"):
        return ins.name
    if ins.mode in ("imm_m", "imm_x"):
        return "%s #$%0*X" % (ins.name, ins.size * 2 - 2, ins.value)
    if ins.mode in ("rel", "rell", "jump", "far"):
        t = target(pc, ins)
        return "%s %s" % (ins.name, (names or {}).get(t) or "$%06X" % t)
    if ins.mode == "jump_ind":
        return "%s %s" % (ins.name, ("[$%04X]" if ins.op == 0xDC else "($%04X)") % ins.value)
    return ins.name + " " + _FORMS[ins.mode] % ins.value


# ---- what an instruction does, with the functions of runtime/cpu65816.inc ----
_ALU = {"ORA": "op_ora", "AND": "op_and", "EOR": "op_eor", "ADC": "op_adc", "SBC": "op_sbc", "CMP": "op_cmp", "LDA": "set_a", "BIT": "op_bit"}
_SHIFT = {"ASL", "ROL", "LSR", "ROR", "INC", "DEC", "TSB", "TRB"}
_STORE = {"STA": "sa1.a", "STZ": "0", "STX": "sa1.x", "STY": "sa1.y"}


def code(op, value, m, x):
    """C code for anything that does not change the flow; value, m, x: C expressions. None = not one of these"""
    name, mode = NAMES[op], MODES[op]
    if mode == "imp":
        return None if name in ("RTI", "RTS", "RTL", "WAI", "STP", "XCE") else "i_%s();" % name.lower()
    if mode == "acc":
        return "on_a(op_%s);" % name.lower()
    if name in ("REP", "SEP", "PEA", "PEI"):
        return "i_%s(%s);" % (name.lower(), value)
    if mode in ("imm_m", "imm_x"):
        if name == "BIT":
            return "i_bit(%s);" % value
        if name in _ALU:
            return "%s(%s);" % (_ALU[name], value)
        r = "sa1." + name[2].lower()
        return "load_%s(%s);" % (name[2].lower(), value) if name[:2] == "LD" else "compare(%s, %s, %s);" % (r, value, x)
    at = "m_%s(%s%s); " % (mode, value, ", %d" % (name in _STORE or name in _SHIFT) if mode in ("absx", "absy", "indy") else "")
    if name in _STORE:
        return at + "store(%s, %s);" % (_STORE[name], x if name in ("STX", "STY") else m)
    if name in _SHIFT:
        return at + "modify(op_%s);" % name.lower()
    if name in _ALU:
        return at + "%s(load(%s));" % (_ALU[name], m)
    if name in ("LDX", "LDY"):
        return at + "load_%s(load(%s));" % (name[2].lower(), x)
    if name in ("CPX", "CPY"):
        return at + "compare(sa1.%s, load(%s), %s);" % (name[2].lower(), x, x)
    return None
