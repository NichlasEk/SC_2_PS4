#!/usr/bin/env python3
"""
Pure-Python x86-32 instruction decoder with Capstone-compatible operand objects.
Designed so lift_x86.py can run in pure Python / WASI python.wasm in the browser
without native C extensions, while producing byte-for-byte identical lifted C99.
"""
import struct

# Capstone-compatible operand types
X86_OP_REG = 1
X86_OP_IMM = 2
X86_OP_MEM = 3

# Register IDs
X86_REG_INVALID = 0
X86_REG_EAX, X86_REG_ECX, X86_REG_EDX, X86_REG_EBX = 1, 2, 3, 4
X86_REG_ESP, X86_REG_EBP, X86_REG_ESI, X86_REG_EDI = 5, 6, 7, 8
X86_REG_AX, X86_REG_CX, X86_REG_DX, X86_REG_BX = 9, 10, 11, 12
X86_REG_SP, X86_REG_BP, X86_REG_SI, X86_REG_DI = 13, 14, 15, 16
X86_REG_AL, X86_REG_CL, X86_REG_DL, X86_REG_BL = 17, 18, 19, 20
X86_REG_AH, X86_REG_CH, X86_REG_DH, X86_REG_BH = 21, 22, 23, 24
X86_REG_ES, X86_REG_CS, X86_REG_SS, X86_REG_DS, X86_REG_FS, X86_REG_GS = 25, 26, 27, 28, 29, 30
X86_REG_ST0, X86_REG_ST1, X86_REG_ST2, X86_REG_ST3 = 31, 32, 33, 34
X86_REG_ST4, X86_REG_ST5, X86_REG_ST6, X86_REG_ST7 = 35, 36, 37, 38

REG32 = (X86_REG_EAX, X86_REG_ECX, X86_REG_EDX, X86_REG_EBX, X86_REG_ESP, X86_REG_EBP, X86_REG_ESI, X86_REG_EDI)
REG16 = (X86_REG_AX, X86_REG_CX, X86_REG_DX, X86_REG_BX, X86_REG_SP, X86_REG_BP, X86_REG_SI, X86_REG_DI)
REG8  = (X86_REG_AL, X86_REG_CL, X86_REG_DL, X86_REG_BL, X86_REG_AH, X86_REG_CH, X86_REG_DH, X86_REG_BH)
SEG_REGS = (X86_REG_ES, X86_REG_CS, X86_REG_SS, X86_REG_DS, X86_REG_FS, X86_REG_GS)
ST_REGS = (X86_REG_ST0, X86_REG_ST1, X86_REG_ST2, X86_REG_ST3, X86_REG_ST4, X86_REG_ST5, X86_REG_ST6, X86_REG_ST7)

SEG_PREFIX = {
    0x26: X86_REG_ES, 0x2E: X86_REG_CS, 0x36: X86_REG_SS,
    0x3E: X86_REG_DS, 0x64: X86_REG_FS, 0x65: X86_REG_GS,
}

CC_NAMES = ("o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g")
ALU_NAMES = ("add", "or", "adc", "sbb", "and", "sub", "xor", "cmp")
SHIFT_NAMES = ("rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar")

class MemOp:
    __slots__ = ("segment", "base", "index", "scale", "disp")
    def __init__(self, segment=0, base=0, index=0, scale=1, disp=0):
        self.segment = segment
        self.base = base
        self.index = index
        self.scale = scale
        self.disp = disp

class Operand:
    __slots__ = ("type", "size", "reg", "imm", "mem")
    def __init__(self, typ, size, reg=0, imm=0, mem=None):
        self.type = typ
        self.size = size
        self.reg = reg
        self.imm = imm
        self.mem = mem

class Insn:
    __slots__ = ("address", "size", "mnemonic", "op_str", "operands")
    def __init__(self, address, size, mnemonic, operands, op_str=""):
        self.address = address
        self.size = size
        self.mnemonic = mnemonic
        self.operands = operands
        self.op_str = op_str

def _reg_op(r, sz):
    return Operand(X86_OP_REG, sz, reg=r)

def _imm_op(v, sz):
    return Operand(X86_OP_IMM, sz, imm=v)

def _mem_op(sz, seg=0, base=0, index=0, scale=1, disp=0):
    return Operand(X86_OP_MEM, sz, mem=MemOp(seg, base, index, scale, disp))

def _s8(b):
    return b - 256 if b >= 128 else b

def _s16(buf, pos):
    return struct.unpack_from("<h", buf, pos)[0]

def _u16(buf, pos):
    return struct.unpack_from("<H", buf, pos)[0]

def _s32(buf, pos):
    return struct.unpack_from("<i", buf, pos)[0]

def _u32(buf, pos):
    return struct.unpack_from("<I", buf, pos)[0]

def _reg_for(idx, sz):
    if sz == 1: return REG8[idx]
    if sz == 2: return REG16[idx]
    return REG32[idx]

def _decode_modrm(buf, pos, sz, seg, addr16=False):
    m = buf[pos]
    pos += 1
    mod = (m >> 6) & 3
    reg = (m >> 3) & 7
    rm = m & 7
    if mod == 3:
        return reg, _reg_op(_reg_for(rm, sz), sz), pos
    if addr16:
        # 16-bit addressing mode (rare in 32-bit PE)
        rm16_base = (X86_REG_BX, X86_REG_BX, X86_REG_BP, X86_REG_BP, X86_REG_SI, X86_REG_DI, X86_REG_BP, X86_REG_BX)
        rm16_idx  = (X86_REG_SI, X86_REG_DI, X86_REG_SI, X86_REG_DI, 0, 0, 0, 0)
        if mod == 0 and rm == 6:
            disp = _u16(buf, pos); pos += 2
            return reg, _mem_op(sz, seg, 0, 0, 1, disp), pos
        base = rm16_base[rm]
        idx = rm16_idx[rm]
        disp = 0
        if mod == 1:
            disp = _s8(buf[pos]); pos += 1
        elif mod == 2:
            disp = _s16(buf, pos); pos += 2
        return reg, _mem_op(sz, seg, base, idx, 1, disp), pos
    # 32-bit addressing mode
    base = 0
    index = 0
    scale = 1
    disp = 0
    if rm == 4:
        sib = buf[pos]; pos += 1
        scale = 1 << ((sib >> 6) & 3)
        idx_r = (sib >> 3) & 7
        base_r = sib & 7
        if idx_r != 4:
            index = REG32[idx_r]
        if base_r == 5 and mod == 0:
            disp = _s32(buf, pos); pos += 4
        else:
            base = REG32[base_r]
    elif rm == 5 and mod == 0:
        disp = _s32(buf, pos); pos += 4
    else:
        base = REG32[rm]
    if mod == 1:
        disp = _s8(buf[pos]); pos += 1
    elif mod == 2:
        disp = _s32(buf, pos); pos += 4
    return reg, _mem_op(sz, seg, base, index, scale, disp), pos

def _decode_fpu(buf, pos, op, seg, addr16, addr):
    m = buf[pos]
    mod = (m >> 6) & 3
    reg = (m >> 3) & 7
    rm = m & 7
    if mod != 3:
        # Memory forms
        if op == 0xD8:
            mn = ("fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr")[reg]
            _, rmop, pos = _decode_modrm(buf, pos, 4, seg, addr16)
            return Insn(addr, pos, mn, [rmop])
        if op == 0xD9:
            mn_tbl = ("fld", None, "fst", "fstp", "fldenv", "fldcw", "fnstenv", "fnstcw")
            sz_tbl = (4, 4, 4, 4, 28, 2, 28, 2)
            mn = mn_tbl[reg]
            if mn is None: return None
            _, rmop, pos = _decode_modrm(buf, pos, sz_tbl[reg], seg, addr16)
            return Insn(addr, pos, mn, [rmop])
        if op == 0xDA:
            mn = ("fiadd", "fimul", "ficom", "ficomp", "fisub", "fisubr", "fidiv", "fidivr")[reg]
            _, rmop, pos = _decode_modrm(buf, pos, 4, seg, addr16)
            return Insn(addr, pos, mn, [rmop])
        if op == 0xDB:
            mn_tbl = ("fild", "fisttp", "fist", "fistp", None, "fld", None, "fstp")
            sz_tbl = (4, 4, 4, 4, 4, 10, 4, 10)
            mn = mn_tbl[reg]
            if mn is None: return None
            _, rmop, pos = _decode_modrm(buf, pos, sz_tbl[reg], seg, addr16)
            return Insn(addr, pos, mn, [rmop])
        if op == 0xDC:
            mn = ("fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr")[reg]
            _, rmop, pos = _decode_modrm(buf, pos, 8, seg, addr16)
            return Insn(addr, pos, mn, [rmop])
        if op == 0xDD:
            mn_tbl = ("fld", "fisttp", "fst", "fstp", "frstor", None, "fnsave", "fnstsw")
            sz_tbl = (8, 8, 8, 8, 108, 8, 108, 2)
            mn = mn_tbl[reg]
            if mn is None: return None
            _, rmop, pos = _decode_modrm(buf, pos, sz_tbl[reg], seg, addr16)
            return Insn(addr, pos, mn, [rmop])
        if op == 0xDE:
            mn = ("fiadd", "fimul", "ficom", "ficomp", "fisub", "fisubr", "fidiv", "fidivr")[reg]
            _, rmop, pos = _decode_modrm(buf, pos, 2, seg, addr16)
            return Insn(addr, pos, mn, [rmop])
        if op == 0xDF:
            mn_tbl = ("fild", "fisttp", "fist", "fistp", "fbld", "fild", "fbstp", "fistp")
            sz_tbl = (2, 2, 2, 2, 10, 8, 10, 8)
            mn = mn_tbl[reg]
            _, rmop, pos = _decode_modrm(buf, pos, sz_tbl[reg], seg, addr16)
            return Insn(addr, pos, mn, [rmop])
    # Register forms (mod == 3)
    pos += 1
    st0 = _reg_op(X86_REG_ST0, 10)
    sti = _reg_op(ST_REGS[rm], 10)
    if op == 0xD8:
        mn = ("fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr")[reg]
        return Insn(addr, pos, mn, [sti])
    if op == 0xD9:
        if reg == 0: return Insn(addr, pos, "fld", [sti])
        if reg == 1: return Insn(addr, pos, "fxch", [sti])
        if m == 0xD0: return Insn(addr, pos, "fnop", [])
        d9_tbl = {
            0xE0: "fchs", 0xE1: "fabs", 0xE4: "ftst", 0xE5: "fxam",
            0xE8: "fld1", 0xE9: "fldl2t", 0xEA: "fldl2e", 0xEB: "fldpi",
            0xEC: "fldlg2", 0xED: "fldln2", 0xEE: "fldz",
            0xF0: "f2xm1", 0xF1: "fyl2x", 0xF2: "fptan", 0xF3: "fpatan",
            0xF4: "fxtract", 0xF5: "fprem1", 0xF6: "fdecstp", 0xF7: "fincstp",
            0xF8: "fprem", 0xF9: "fyl2xp1", 0xFA: "fsqrt", 0xFB: "fsincos",
            0xFC: "frndint", 0xFD: "fscale", 0xFE: "fsin", 0xFF: "fcos",
        }
        if m in d9_tbl: return Insn(addr, pos, d9_tbl[m], [])
        return Insn(addr, pos, "fnop", [])
    if op == 0xDA:
        if m == 0xE9: return Insn(addr, pos, "fucompp", [])
        cmov = ("fcmovb", "fcmove", "fcmovbe", "fcmovu")
        if reg < 4: return Insn(addr, pos, cmov[reg], [st0, sti])
        return None
    if op == 0xDB:
        if m == 0xE2: return Insn(addr, pos, "fnclex", [])
        if m == 0xE3: return Insn(addr, pos, "fninit", [])
        if reg < 4:
            return Insn(addr, pos, ("fcmovnb", "fcmovne", "fcmovnbe", "fcmovnu")[reg], [st0, sti])
        if reg == 5: return Insn(addr, pos, "fucomi", [st0, sti])
        if reg == 6: return Insn(addr, pos, "fcomi", [st0, sti])
        return None
    if op == 0xDC:
        mn = ("fadd", "fmul", "fcom", "fcomp", "fsubr", "fsub", "fdivr", "fdiv")[reg]
        return Insn(addr, pos, mn, [sti, st0])
    if op == 0xDD:
        if reg == 0: return Insn(addr, pos, "ffree", [sti])
        if reg == 2: return Insn(addr, pos, "fst", [sti])
        if reg == 3: return Insn(addr, pos, "fstp", [sti])
        if reg == 4: return Insn(addr, pos, "fucom", [sti])
        if reg == 5: return Insn(addr, pos, "fucomp", [sti])
        return None
    if op == 0xDE:
        if m == 0xD9: return Insn(addr, pos, "fcompp", [])
        mn = ("faddp", "fmulp", None, None, "fsubrp", "fsubp", "fdivrp", "fdivp")[reg]
        if mn is None: return None
        return Insn(addr, pos, mn, [sti, st0])
    if op == 0xDF:
        if m == 0xE0: return Insn(addr, pos, "fnstsw", [_reg_op(X86_REG_AX, 2)])
        if reg == 5: return Insn(addr, pos, "fucomip", [st0, sti])
        if reg == 6: return Insn(addr, pos, "fcomip", [st0, sti])
        return None
    return None

def decode_one(buf, off, addr):
    end = len(buf)
    pos = off
    seg = 0
    op16 = False
    addr16 = False
    rep = 0  # 0xF2 or 0xF3
    lock = False
    while pos < end:
        b = buf[pos]
        if b in SEG_PREFIX:
            seg = SEG_PREFIX[b]; pos += 1
        elif b == 0x66:
            op16 = True; pos += 1
        elif b == 0x67:
            addr16 = True; pos += 1
        elif b == 0xF0:
            lock = True; pos += 1
        elif b in (0xF2, 0xF3):
            rep = b; pos += 1
        else:
            break
    if pos >= end:
        return None

    osz = 2 if op16 else 4
    op = buf[pos]; pos += 1

    def make(mn, ops):
        if rep == 0xF3 and mn in ("movsb", "movsw", "movsd", "stosb", "stosw", "stosd", "lodsb", "lodsw", "lodsd", "scasb", "scasw", "scasd", "cmpsb", "cmpsw", "cmpsd"):
            mn = "rep " + mn
        elif rep == 0xF2 and mn in ("scasb", "scasw", "scasd", "cmpsb", "cmpsw", "cmpsd"):
            mn = "repne " + mn
        elif lock:
            mn = "lock " + mn
        return Insn(addr, pos - off, mn, ops)

    # 0x00..0x3F: ALU r/m, r / r, r/m / al/eax, imm / push/pop seg / DAA..AAS
    if op < 0x40:
        lo = op & 7
        alu = ALU_NAMES[(op >> 3) & 7]
        if lo == 0:
            r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
            return make(alu, [rm, _reg_op(REG8[r], 1)])
        if lo == 1:
            r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
            return make(alu, [rm, _reg_op(_reg_for(r, osz), osz)])
        if lo == 2:
            r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
            return make(alu, [_reg_op(REG8[r], 1), rm])
        if lo == 3:
            r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
            return make(alu, [_reg_op(_reg_for(r, osz), osz), rm])
        if lo == 4:
            imm = buf[pos]; pos += 1
            return make(alu, [_reg_op(X86_REG_AL, 1), _imm_op(imm, 1)])
        if lo == 5:
            imm = _u16(buf, pos) if op16 else _s32(buf, pos)
            pos += osz
            return make(alu, [_reg_op(_reg_for(0, osz), osz), _imm_op(imm, osz)])
        if op == 0x0F:
            # 2-byte escape
            op2 = buf[pos]; pos += 1
            if 0x80 <= op2 <= 0x8F:
                rel = _s16(buf, pos) if op16 else _s32(buf, pos)
                pos += osz
                return make("j" + CC_NAMES[op2 & 0xF], [_imm_op((addr + (pos - off) + rel) & 0xFFFFFFFF, osz)])
            if 0x90 <= op2 <= 0x9F:
                _, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
                return make("set" + CC_NAMES[op2 & 0xF], [rm])
            if 0x40 <= op2 <= 0x4F:
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make("cmov" + CC_NAMES[op2 & 0xF], [_reg_op(_reg_for(r, osz), osz), rm])
            if op2 == 0xAF:
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make("imul", [_reg_op(_reg_for(r, osz), osz), rm])
            if op2 in (0xB6, 0xBE):
                r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
                return make("movzx" if op2 == 0xB6 else "movsx", [_reg_op(_reg_for(r, osz), osz), rm])
            if op2 in (0xB7, 0xBF):
                r, rm, pos = _decode_modrm(buf, pos, 2, seg, addr16)
                return make("movzx" if op2 == 0xB7 else "movsx", [_reg_op(_reg_for(r, osz), osz), rm])
            if op2 in (0xA4, 0xAC):
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                imm = buf[pos]; pos += 1
                return make("shld" if op2 == 0xA4 else "shrd", [rm, _reg_op(_reg_for(r, osz), osz), _imm_op(imm, 1)])
            if op2 in (0xA5, 0xAD):
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make("shld" if op2 == 0xA5 else "shrd", [rm, _reg_op(_reg_for(r, osz), osz), _reg_op(X86_REG_CL, 1)])
            if op2 in (0xA3, 0xAB, 0xB3, 0xBB):
                mn = {0xA3: "bt", 0xAB: "bts", 0xB3: "btr", 0xBB: "btc"}[op2]
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make(mn, [rm, _reg_op(_reg_for(r, osz), osz)])
            if op2 == 0xBA:
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                imm = buf[pos]; pos += 1
                mn = (None, None, None, None, "bt", "bts", "btr", "btc")[r]
                if mn is None: return None
                return make(mn, [rm, _imm_op(imm, 1)])
            if op2 in (0xBC, 0xBD):
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make("bsf" if op2 == 0xBC else "bsr", [_reg_op(_reg_for(r, osz), osz), rm])
            if 0xC8 <= op2 <= 0xCF:
                return make("bswap", [_reg_op(REG32[op2 & 7], 4)])
            if op2 == 0xC0:
                r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
                return make("xadd", [rm, _reg_op(REG8[r], 1)])
            if op2 == 0xC1:
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make("xadd", [rm, _reg_op(_reg_for(r, osz), osz)])
            if op2 == 0xB0:
                r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
                return make("cmpxchg", [rm, _reg_op(REG8[r], 1)])
            if op2 == 0xB1:
                r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make("cmpxchg", [rm, _reg_op(_reg_for(r, osz), osz)])
            if op2 == 0x31: return make("rdtsc", [])
            if op2 == 0xA2: return make("cpuid", [])
            if op2 == 0x0B: return make("ud2", [])
            if op2 == 0x1F:
                _, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
                return make("nop", [rm])
            if op2 == 0xA0: return make("push", [_reg_op(X86_REG_FS, 2)])
            if op2 == 0xA1: return make("pop", [_reg_op(X86_REG_FS, 2)])
            if op2 == 0xA8: return make("push", [_reg_op(X86_REG_GS, 2)])
            if op2 == 0xA9: return make("pop", [_reg_op(X86_REG_GS, 2)])
            if op2 == 0xC7:
                r, rm, pos = _decode_modrm(buf, pos, 8, seg, addr16)
                if r == 1: return make("cmpxchg8b", [rm])
                return make("nop", [])
            # MMX/SSE/etc fallback (advance modrm if present)
            if op2 in (0x77,): return make("emms", [])
            if op2 in (0x6E, 0x7E, 0x6F, 0x7F, 0xD5, 0xDB, 0xDF, 0xEB, 0xEF, 0xFC, 0xFD, 0xFE,
                       0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B,
                       0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0xD1, 0xD2, 0xD3, 0xD8, 0xD9, 0xDC,
                       0xDD, 0xE1, 0xE2, 0xE5, 0xE8, 0xE9, 0xEC, 0xED, 0xF1, 0xF2, 0xF3, 0xF5,
                       0xF8, 0xF9, 0xFA, 0x10, 0x11, 0x28, 0x29, 0x58, 0x59, 0x5C, 0x5E, 0x18):
                _, rm, pos = _decode_modrm(buf, pos, 8, seg, addr16)
                if op2 in (0x71, 0x72, 0x73): pos += 1
                return make(f"op0f_{op2:02x}", [rm])
            return None
        # Push/pop seg & BCD
        misc = {
            0x06: ("push", [_reg_op(X86_REG_ES, 2)]), 0x07: ("pop", [_reg_op(X86_REG_ES, 2)]),
            0x0E: ("push", [_reg_op(X86_REG_CS, 2)]),
            0x16: ("push", [_reg_op(X86_REG_SS, 2)]), 0x17: ("pop", [_reg_op(X86_REG_SS, 2)]),
            0x1E: ("push", [_reg_op(X86_REG_DS, 2)]), 0x1F: ("pop", [_reg_op(X86_REG_DS, 2)]),
            0x27: ("daa", []), 0x2F: ("das", []), 0x37: ("aaa", []), 0x3F: ("aas", []),
        }
        if op in misc:
            return make(*misc[op])
        return None

    # 0x40..0x5F: inc/dec/push/pop reg
    if 0x40 <= op <= 0x47: return make("inc", [_reg_op(_reg_for(op & 7, osz), osz)])
    if 0x48 <= op <= 0x4F: return make("dec", [_reg_op(_reg_for(op & 7, osz), osz)])
    if 0x50 <= op <= 0x57: return make("push", [_reg_op(_reg_for(op & 7, osz), osz)])
    if 0x58 <= op <= 0x5F: return make("pop", [_reg_op(_reg_for(op & 7, osz), osz)])

    if op == 0x60: return make("pushaw" if op16 else "pushal", [])
    if op == 0x61: return make("popaw" if op16 else "popal", [])
    if op == 0x68:
        imm = _s16(buf, pos) if op16 else _s32(buf, pos); pos += osz
        return make("push", [_imm_op(imm, osz)])
    if op == 0x69:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        imm = _s16(buf, pos) if op16 else _s32(buf, pos); pos += osz
        return make("imul", [_reg_op(_reg_for(r, osz), osz), rm, _imm_op(imm, osz)])
    if op == 0x6A:
        imm = _s8(buf[pos]); pos += 1
        return make("push", [_imm_op(imm, 1)])
    if op == 0x6B:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        imm = _s8(buf[pos]); pos += 1
        return make("imul", [_reg_op(_reg_for(r, osz), osz), rm, _imm_op(imm, 1)])
    if op == 0x6E: return make("outsb", [])
    if op == 0x6F: return make("outsw" if op16 else "outsd", [])
    if 0x70 <= op <= 0x7F:
        rel = _s8(buf[pos]); pos += 1
        return make("j" + CC_NAMES[op & 0xF], [_imm_op((addr + (pos - off) + rel) & 0xFFFFFFFF, 4)])

    # 0x80..0x83: ALU r/m, imm
    if op in (0x80, 0x82):
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        imm = buf[pos]; pos += 1
        return make(ALU_NAMES[r], [rm, _imm_op(imm, 1)])
    if op == 0x81:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        imm = _u16(buf, pos) if op16 else _s32(buf, pos); pos += osz
        return make(ALU_NAMES[r], [rm, _imm_op(imm, osz)])
    if op == 0x83:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        imm = _s8(buf[pos]); pos += 1
        return make(ALU_NAMES[r], [rm, _imm_op(imm, 1)])

    if op == 0x84:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        return make("test", [rm, _reg_op(REG8[r], 1)])
    if op == 0x85:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make("test", [rm, _reg_op(_reg_for(r, osz), osz)])
    if op == 0x86:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        return make("xchg", [rm, _reg_op(REG8[r], 1)])
    if op == 0x87:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make("xchg", [rm, _reg_op(_reg_for(r, osz), osz)])
    if op == 0x88:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        return make("mov", [rm, _reg_op(REG8[r], 1)])
    if op == 0x89:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make("mov", [rm, _reg_op(_reg_for(r, osz), osz)])
    if op == 0x8A:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        return make("mov", [_reg_op(REG8[r], 1), rm])
    if op == 0x8B:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make("mov", [_reg_op(_reg_for(r, osz), osz), rm])
    if op == 0x8C:
        r, rm, pos = _decode_modrm(buf, pos, 2, seg, addr16)
        return make("mov", [rm, _reg_op(SEG_REGS[r % 6], 2)])
    if op == 0x8D:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make("lea", [_reg_op(_reg_for(r, osz), osz), rm])
    if op == 0x8E:
        r, rm, pos = _decode_modrm(buf, pos, 2, seg, addr16)
        return make("mov", [_reg_op(SEG_REGS[r % 6], 2), rm])
    if op == 0x8F:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make("pop", [rm])

    if op == 0x90: return make("nop", [])
    if 0x91 <= op <= 0x97:
        return make("xchg", [_reg_op(_reg_for(0, osz), osz), _reg_op(_reg_for(op & 7, osz), osz)])
    if op == 0x98: return make("cbw" if op16 else "cwde", [])
    if op == 0x99: return make("cwd" if op16 else "cdq", [])
    if op == 0x9B: return make("wait", [])
    if op == 0x9C: return make("pushfw" if op16 else "pushfd", [])
    if op == 0x9D: return make("popfw" if op16 else "popfd", [])
    if op == 0x9E: return make("sahf", [])
    if op == 0x9F: return make("lahf", [])

    if op == 0xA0:
        disp = _u16(buf, pos) if addr16 else _u32(buf, pos); pos += 2 if addr16 else 4
        return make("mov", [_reg_op(X86_REG_AL, 1), _mem_op(1, seg, 0, 0, 1, disp)])
    if op == 0xA1:
        disp = _u16(buf, pos) if addr16 else _u32(buf, pos); pos += 2 if addr16 else 4
        return make("mov", [_reg_op(_reg_for(0, osz), osz), _mem_op(osz, seg, 0, 0, 1, disp)])
    if op == 0xA2:
        disp = _u16(buf, pos) if addr16 else _u32(buf, pos); pos += 2 if addr16 else 4
        return make("mov", [_mem_op(1, seg, 0, 0, 1, disp), _reg_op(X86_REG_AL, 1)])
    if op == 0xA3:
        disp = _u16(buf, pos) if addr16 else _u32(buf, pos); pos += 2 if addr16 else 4
        return make("mov", [_mem_op(osz, seg, 0, 0, 1, disp), _reg_op(_reg_for(0, osz), osz)])

    if op == 0xA4: return make("movsb", [])
    if op == 0xA5: return make("movsw" if op16 else "movsd", [])
    if op == 0xA6: return make("cmpsb", [])
    if op == 0xA7: return make("cmpsw" if op16 else "cmpsd", [])
    if op == 0xA8:
        imm = buf[pos]; pos += 1
        return make("test", [_reg_op(X86_REG_AL, 1), _imm_op(imm, 1)])
    if op == 0xA9:
        imm = _u16(buf, pos) if op16 else _s32(buf, pos); pos += osz
        return make("test", [_reg_op(_reg_for(0, osz), osz), _imm_op(imm, osz)])
    if op == 0xAA: return make("stosb", [])
    if op == 0xAB: return make("stosw" if op16 else "stosd", [])
    if op == 0xAC: return make("lodsb", [])
    if op == 0xAD: return make("lodsw" if op16 else "lodsd", [])
    if op == 0xAE: return make("scasb", [])
    if op == 0xAF: return make("scasw" if op16 else "scasd", [])

    if 0xB0 <= op <= 0xB7:
        imm = buf[pos]; pos += 1
        return make("mov", [_reg_op(REG8[op & 7], 1), _imm_op(imm, 1)])
    if 0xB8 <= op <= 0xBF:
        imm = _u16(buf, pos) if op16 else _u32(buf, pos); pos += osz
        return make("mov", [_reg_op(_reg_for(op & 7, osz), osz), _imm_op(imm, osz)])

    if op == 0xC0:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        imm = buf[pos]; pos += 1
        return make(SHIFT_NAMES[r], [rm, _imm_op(imm, 1)])
    if op == 0xC1:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        imm = buf[pos]; pos += 1
        return make(SHIFT_NAMES[r], [rm, _imm_op(imm, 1)])
    if op == 0xC2:
        imm = _u16(buf, pos); pos += 2
        return make("ret", [_imm_op(imm, 2)])
    if op == 0xC3: return make("ret", [])
    if op == 0xC6:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        imm = buf[pos]; pos += 1
        return make("mov", [rm, _imm_op(imm, 1)])
    if op == 0xC7:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        imm = _u16(buf, pos) if op16 else _u32(buf, pos); pos += osz
        return make("mov", [rm, _imm_op(imm, osz)])
    if op == 0xC8:
        sz_f = _u16(buf, pos); lv = buf[pos + 2]; pos += 3
        return make("enter", [_imm_op(sz_f, 2), _imm_op(lv, 1)])
    if op == 0xC9: return make("leave", [])
    if op == 0xCA:
        imm = _u16(buf, pos); pos += 2
        return make("retf", [_imm_op(imm, 2)])
    if op == 0xCB: return make("retf", [])
    if op == 0xCC: return make("int3", [])
    if op == 0xCD:
        imm = buf[pos]; pos += 1
        return make("int", [_imm_op(imm, 1)])
    if op == 0xCE: return make("into", [])
    if op == 0xCF: return make("iretd", [])

    if op == 0xD0:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        return make(SHIFT_NAMES[r], [rm, _imm_op(1, 1)])
    if op == 0xD1:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make(SHIFT_NAMES[r], [rm, _imm_op(1, 1)])
    if op == 0xD2:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        return make(SHIFT_NAMES[r], [rm, _reg_op(X86_REG_CL, 1)])
    if op == 0xD3:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        return make(SHIFT_NAMES[r], [rm, _reg_op(X86_REG_CL, 1)])
    if op == 0xD4: pos += 1; return make("aam", [])
    if op == 0xD5: pos += 1; return make("aad", [])
    if op == 0xD7: return make("xlatb", [])

    if 0xD8 <= op <= 0xDF:
        res = _decode_fpu(buf, pos, op, seg, addr16, addr)
        if res is None: return None
        res.size = res.size - off
        return res

    if op in (0xE0, 0xE1, 0xE2, 0xE3):
        rel = _s8(buf[pos]); pos += 1
        mn = {0xE0: "loopne", 0xE1: "loope", 0xE2: "loop", 0xE3: "jecxz"}[op]
        return make(mn, [_imm_op((addr + (pos - off) + rel) & 0xFFFFFFFF, 4)])
    if op == 0xE8:
        rel = _s16(buf, pos) if op16 else _s32(buf, pos); pos += osz
        return make("call", [_imm_op((addr + (pos - off) + rel) & 0xFFFFFFFF, osz)])
    if op == 0xE9:
        rel = _s16(buf, pos) if op16 else _s32(buf, pos); pos += osz
        return make("jmp", [_imm_op((addr + (pos - off) + rel) & 0xFFFFFFFF, osz)])
    if op == 0xEB:
        rel = _s8(buf[pos]); pos += 1
        return make("jmp", [_imm_op((addr + (pos - off) + rel) & 0xFFFFFFFF, 4)])

    if op == 0xEE: return make("out", [_reg_op(X86_REG_DX, 2), _reg_op(X86_REG_AL, 1)])
    if op == 0xEF: return make("out", [_reg_op(X86_REG_DX, 2), _reg_op(_reg_for(0, osz), osz)])
    if op == 0xF4: return make("hlt", [])
    if op == 0xF5: return make("cmc", [])
    if op == 0xF6:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        if r in (0, 1):
            imm = buf[pos]; pos += 1
            return make("test", [rm, _imm_op(imm, 1)])
        mn = (None, None, "not", "neg", "mul", "imul", "div", "idiv")[r]
        return make(mn, [rm])
    if op == 0xF7:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        if r in (0, 1):
            imm = _u16(buf, pos) if op16 else _s32(buf, pos); pos += osz
            return make("test", [rm, _imm_op(imm, osz)])
        mn = (None, None, "not", "neg", "mul", "imul", "div", "idiv")[r]
        return make(mn, [rm])
    if op == 0xF8: return make("clc", [])
    if op == 0xF9: return make("stc", [])
    if op == 0xFA: return make("cli", [])
    if op == 0xFB: return make("sti", [])
    if op == 0xFC: return make("cld", [])
    if op == 0xFD: return make("std", [])
    if op == 0xFE:
        r, rm, pos = _decode_modrm(buf, pos, 1, seg, addr16)
        if r == 0: return make("inc", [rm])
        if r == 1: return make("dec", [rm])
        return None
    if op == 0xFF:
        r, rm, pos = _decode_modrm(buf, pos, osz, seg, addr16)
        mn = ("inc", "dec", "call", "lcall", "jmp", "ljmp", "push", None)[r]
        if mn is None: return None
        return make(mn, [rm])
    return None
