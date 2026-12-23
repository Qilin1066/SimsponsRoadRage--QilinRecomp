#!/usr/bin/env python3
"""Instruction test: lifted C++ vs the processor itself, one instruction at a time.

difftest.py runs a game's whole functions under an emulator, so it covers what
those functions happen to do with random data, and needs the game. This one
needs no game. It assembles a short function for each instruction form the
lifter supports (every operand size, high-byte registers, memory operands),
followed by setcc, lahf and the fused conditions that read each flag the
instruction defines, and runs it twice from the same states:

  1. the assembled bytes in a 32-bit x86 process, on the real processor;
  2. the C++ `qilin lift` writes for them (wrapped in a small XBE), built as a
     game's is.

Registers, memory, xmm and MMX registers, the x87 stack, its tags, TOP and
condition codes are then compared bit for bit. The states are picked for the
edges: NaNs quiet and signalling, infinities, denormals, both zeros, values
that overflow a conversion, shift counts past the width, both precision
controls the games use, and every rounding mode for the conversions.

Usage:
  insns.py --qilin build/qilin [--cxx "python -m ziglang c++"] [--work DIR]
           [--vectors 48] [--seed 1] [--only TEXT]

Runs on 64-bit Windows on x86-64 (the 32-bit half is a Win32 program), with a
Clang that has both targets, such as Zig's. Exit status 1 on any mismatch.
"""
import argparse
import concurrent.futures as cf
import math
import os
import random
import re
import shlex
import struct
import subprocess
import sys
import tempfile
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

BASE, TEXT = 0x10000, 0x11000
BUF, BUF_SIZE = 0x0A000000, 512
SRC, DST, REC, STACK = BUF + 0x20, BUF + 0xA0, BUF + 0x120, BUF + 0x1F0

# ---------------------------------------------------------------- the cases
SINGLES = {"C": "b", "P": "p", "Z": "z", "S": "s", "O": "o"}
FUSED = [("be", "CZ"), ("nbe", "CZ"), ("l", "SO"), ("nl", "SO"), ("le", "ZSO"), ("nle", "ZSO")]


class Case:
    """text: the instructions; flags: those defined after them; kind: the
    states it wants (int, sse, mmx, x87, trans: x87 results rounded to
    double); depth: the values on the x87 stack; rc: every rounding mode."""

    def __init__(self, text, flags="", kind="int", depth=0, rc=False, count=0):
        self.text, self.flags, self.kind, self.depth, self.rc, self.count = text, flags, kind, depth, rc, count

    def bodies(self):
        """The function's text, once with each flag read alone and once with the conditions the lifter fuses."""
        lines = self.text.split("; ")
        if not self.flags:
            return [lines]
        single = [f"set{SINGLES[f]} byte ptr [ebp+{k}]" for k, f in enumerate("CPZSO") if f in self.flags]
        if set("CPAZS") <= set(self.flags):
            single += ["mov dword ptr [ebp+16], eax", "lahf", "mov byte ptr [ebp+8], ah"]
        out = [lines + single]
        fused = [f"set{c} byte ptr [ebp+{k}]" for k, (c, need) in enumerate(FUSED) if set(need) <= set(self.flags)]
        if fused:
            out.append(lines + fused)
        return out


def cases():
    out = []
    add = lambda *a, **k: out.append(Case(*a, **k))  # noqa: E731
    regs = {32: ("eax", "ecx", "dword"), 16: ("ax", "cx", "word"), 8: ("al", "cl", "byte")}
    allf = "CPAZSO"
    for w, (a, b, m) in regs.items():
        mem = f"{m} ptr [esi+4]"
        high = [("ah", "cl"), ("dl", "ch"), ("bh", "ah")] if w == 8 else []
        for op in ("add", "sub", "cmp", "adc", "sbb", "and", "or", "xor", "test"):
            pre = "cmp edx, ebx; " if op in ("adc", "sbb") else ""
            fl = "CPZSO" if op in ("and", "or", "xor", "test") else allf
            for d, s in [(a, b), (mem, b), (a, mem), (a, a)] + high:
                if op == "test" and s == mem:
                    continue
                add(f"{pre}{op} {d}, {s}", fl)
            for imm in ("1", "-1", "0x7F", "-128"):
                add(f"{pre}{op} {a}, {imm}", fl)
                add(f"{pre}{op} {mem}, {imm}", fl)
        for op in ("inc", "dec", "neg", "not"):
            for d in [a, mem] + (["ah"] if w == 8 else []):
                pre = "cmp edx, ebx; " if op in ("inc", "dec", "not") else ""
                add(f"{pre}{op} {d}", allf)
        for op in ("shl", "shr", "sar", "rol", "ror", "rcl", "rcr"):
            rotate = op[0] == "r"
            for d in [a, mem] + (["ah"] if w == 8 else []):
                for n in (1, 2, w // 2 - 1, w - 1) + ((w, w + 1, 31) if rotate and w < 32 else (31,)):
                    # A rotate leaves ZF, SF, PF and AF as the cmp left them; OF is defined for a count of 1.
                    fl = ("CPAZS" if rotate else "CPZS") + ("O" if n == 1 else "")
                    if n:
                        add(f"cmp edx, ebx; {op} {d}, {n}", fl)
            for d in [regs[w][0].replace("a", "d"), mem]:
                add(f"cmp edx, ebx; {op} {d}, cl", "CPZS" if not rotate else "CPAZS", count=w)
        add(f"xchg {a}, {b}"), add(f"xchg {mem}, {b}")
        add(f"xadd {a}, {b}", allf), add(f"xadd {mem}, {b}", allf), add(f"xadd {a}, {a}", allf)
        dst = regs[w][1]
        add(f"cmpxchg {mem}, {dst}", allf), add(f"cmpxchg {regs[w][0].replace('a', 'd')}, {dst}", allf)
        add(f"mov {a}, {mem}; cmpxchg {mem}, {dst}", allf)
        for op in ("mul", "imul"):
            for s in (b, mem, a) + (("ch",) if w == 8 else ()):
                add(f"{op} {s}", "CO")
        for op in ("div", "idiv"):
            for s in (b, mem):
                add(f"{op} {s}")
                if w == 32:
                    add(f"xor edx, edx; {op} {s}"), add(f"cdq; {op} {s}")
                elif w == 16:
                    add(f"cwd; {op} {s}"), add(f"xor edx, edx; {op} {s}")
                else:
                    add(f"cbw; {op} {s}"), add(f"movzx eax, al; {op} {s}")
        x = {32: "d", 16: "w", 8: "b"}[w]
        for df in ("cld", "std"):
            for op in (f"movs{x}", f"stos{x}", f"rep movs{x}", f"rep stos{x}"):
                add(f"{df}; and ecx, 7; {op}; cld")
            for op in (f"cmps{x}", f"scas{x}"):
                add(f"{df}; {op}; cld", allf)
                for rep in ("repe", "repne"):
                    add(f"{df}; and ecx, 7; cmp edx, ebx; {rep} {op}; cld", allf)
        # Copies that overlap by less than an element, both ways.
        for shift in (1, 3, 5, -1, -3, -5):
            add(f"lea edi, [esi+{shift}]; mov ecx, 5; rep movs{x}")
            add(f"std; lea edi, [esi+{shift}]; mov ecx, 5; rep movs{x}; cld")
    for op in ("movzx", "movsx"):
        for d, s in (("eax", "cl"), ("eax", "ch"), ("ax", "cl"), ("eax", "cx"), ("edx", "byte ptr [esi+3]"), ("edx", "word ptr [esi+3]"),
                     ("dx", "byte ptr [esi+3]")):
            add(f"{op} {d}, {s}")
    for t in ("cdq", "cwd", "cwde", "cbw", "bswap ecx", "mov al, bh", "mov ch, dl", "mov ax, dx", "lea eax, [ecx+edx*8-5]", "lea ax, [ecx+edx*2+7]",
              "lea ebx, [esi+ecx*4]", "push eax; pop word ptr [esi]; pop dx", "push esp; pop eax", "push ax; pop cx",
              "push dword ptr [esi]; pop dword ptr [esp+4]", "push -5; pop eax", "mov ebx, esi; and eax, 0x1F; xlatb"):
        add(t)
    add("cmp edx, ebx; stc", allf), add("cmp edx, ebx; clc", allf), add("cmp edx, ebx; cmc", allf), add("cmp edx, ebx; sahf", allf)
    for c in ("o", "no", "b", "nb", "z", "nz", "be", "nbe", "s", "ns", "p", "np", "l", "nl", "le", "nle"):
        add(f"cmp edx, ebx; cmov{c} eax, ecx"), add(f"cmp dl, bh; cmov{c} ax, word ptr [esi]")
        add(f"cmp edx, ebx; j{c} 1f; mov eax, 7; 1: inc ecx"), add(f"test eax, ebx; j{c} 1f; mov eax, 7; 1: inc ecx")
    for op in ("shld", "shrd"):
        for d in ("eax", "dword ptr [esi]"):
            for n in (1, 7, 31):
                add(f"{op} {d}, edx, {n}", "CPZS" + ("O" if n == 1 else ""))
            add(f"cmp edx, ebx; {op} {d}, edx, cl", "CPZS", count=32)
    for op in ("bsf", "bsr"):
        for s in ("ecx", "dword ptr [esi]"):
            add(f"{op} eax, {s}", "Z")
        add(f"{op} ax, cx", "Z")
    for op in ("bt", "bts", "btr", "btc"):
        add(f"{op} eax, ecx", "C"), add(f"{op} eax, 21", "C"), add(f"{op} dword ptr [esi], 13", "C")
        add(f"movsx ecx, cl; {op} dword ptr [esi+16], ecx", "C")
    add("imul eax, ecx", "CO"), add("imul eax, dword ptr [esi], -77", "CO"), add("imul ax, cx", "CO"), add("imul dx, word ptr [esi], 1234", "CO")
    add("imul ecx, edx, 0x12345", "CO")
    add("jecxz 1f; mov eax, 7; 1: inc ebx"), add("jcxz 1f; mov eax, 7; 1: inc ebx")

    s = dict(kind="sse")
    for op in ("add", "sub", "mul", "div", "min", "max"):
        for src in ("xmm1", "dword ptr [esi]", "xmm0"):
            add(f"{op}ss xmm0, {src}", **s)
        for src in ("xmm1", "xmmword ptr [edi]", "xmm0"):
            add(f"{op}ps xmm0, {src}", **s)
    for op in ("sqrtss xmm0, xmm1", "sqrtss xmm0, dword ptr [esi]", "xorps xmm0, xmm1", "xorps xmm0, xmm0", "andps xmm0, xmmword ptr [edi]",
               "andnps xmm0, xmm1", "orps xmm2, xmm3", "movss xmm0, xmm1", "movss xmm0, dword ptr [esi]", "movss dword ptr [esi], xmm1",
               "movaps xmm0, xmmword ptr [edi]", "movaps xmm3, xmm4", "movaps xmmword ptr [edi], xmm2", "movaps xmm0, xmmword ptr [edi+4]",
               "movups xmm0, xmmword ptr [esi]", "movups xmmword ptr [esi], xmm5", "movntps xmmword ptr [edi], xmm1",
               "movhlps xmm0, xmm1", "movlhps xmm0, xmm1", "movlhps xmm0, xmm0", "movlps xmm0, qword ptr [esi]", "movhps xmm0, qword ptr [esi]",
               "movlps qword ptr [esi], xmm1", "movhps qword ptr [esi], xmm1", "unpcklps xmm0, xmm1", "unpckhps xmm0, xmm1",
               "unpcklps xmm0, xmmword ptr [edi]", "shufps xmm0, xmm1, 0x1B", "shufps xmm0, xmm0, 0x93", "shufps xmm0, xmmword ptr [edi], 0xE4",
               "movmskps eax, xmm1", "cvtsi2ss xmm0, ecx", "cvtsi2ss xmm0, dword ptr [esi]", "cvttss2si eax, xmm1",
               "cvtss2si eax, xmm1", "cvttss2si eax, dword ptr [esi]", "cvtss2si eax, dword ptr [esi]"):
        add(op, **s)
    for p in range(8):
        add(f"cmpss xmm0, xmm1, {p}", **s), add(f"cmpps xmm0, xmm1, {p}", **s)
    for op in ("comiss", "ucomiss"):
        for src in ("xmm1", "dword ptr [esi]", "xmm0"):
            add(f"{op} xmm0, {src}", allf, **s)
            add(f"{op} xmm0, {src}; lahf; test ah, 0x44; jp 1f; mov ebx, 7; 1: inc ecx", **s)

    m = dict(kind="mmx")
    for op in ("paddb paddw paddd paddsb paddsw paddusb paddusw psubb psubw psubd psubsb psubsw psubusb psubusw pmullw pmulhw pmulhuw "
               "pmaddwd pand pandn por pxor pcmpeqb pcmpeqw pcmpeqd pcmpgtb pcmpgtw pcmpgtd packssdw packsswb packuswb punpckhbw punpckhwd "
               "punpckhdq pavgb pavgw pminub pmaxub pminsw pmaxsw psllw pslld psllq psrlw psrld psrlq psraw psrad").split():
        for src in ("mm1", "qword ptr [esi]", "mm0"):
            add(f"{op} mm0, {src}", **m)
        if op[:3] in ("psl", "psr"):
            for n in (0, 1, 15, 16, 31, 32, 63, 64, 255):
                add(f"{op} mm0, {n}", **m)
    for op in ("punpcklbw", "punpcklwd", "punpckldq"):
        for src in ("mm1", "dword ptr [esi]", "mm0"):
            add(f"{op} mm0, {src}", **m)
    for op in ("movd mm0, ecx", "movd eax, mm1", "movd mm0, dword ptr [esi]", "movd dword ptr [esi], mm1", "movq mm0, mm1", "movq mm0, qword ptr [esi]",
               "movq qword ptr [esi], mm1", "movntq qword ptr [edi], mm1", "emms", "paddw mm0, mm1; emms", "pshufw mm0, mm1, 0x1B",
               "pshufw mm0, qword ptr [esi], 0x72", "cvtps2pi mm0, xmm1", "cvttps2pi mm0, xmm1", "cvtps2pi mm0, qword ptr [esi]",
               "cvttps2pi mm0, qword ptr [esi]", "cvtpi2ps xmm0, mm1"):
        add(op, **m)

    f = dict(kind="x87")
    for op in ("fadd", "fsub", "fsubr", "fmul", "fdiv", "fdivr"):
        for o in ("dword ptr [esi]", "qword ptr [esi]", "st, st(1)", "st(1), st", "st, st"):
            add(f"{op} {o}", depth=2, **f)
        add(f"{op}p st(1), st", depth=2, **f)
        # What the C library's own operations do, a value made at this precision used again.
        add(f"{op} dword ptr [esi]; {op} dword ptr [esi+4]; {op}p st(1), st", depth=2, **f)
        i = "fi" + op[1:]
        add(f"{i} dword ptr [esi+4]", depth=1, **f), add(f"{i} word ptr [esi+4]", depth=1, **f)
    for t, d in (("fsqrt", 1), ("fld dword ptr [esi]", 1), ("fld qword ptr [esi]", 1), ("fld tbyte ptr [esi]", 0), ("fld st(1)", 2),
                 ("fild dword ptr [esi+4]", 0), ("fild word ptr [esi+4]", 0), ("fild qword ptr [esi]", 0), ("fldz", 0), ("fld1", 0),
                 ("fstp tbyte ptr [esi]", 1), ("fst qword ptr [esi]", 1), ("fstp qword ptr [esi]", 1), ("fchs", 1), ("fabs", 1),
                 ("fst st(1)", 2), ("fstp st(1)", 2), ("fst st(3)", 1), ("fstp st(0)", 2), ("fxch st(1)", 2), ("fxch st(2)", 3),
                 ("ffree st(1)", 2), ("fincstp", 2), ("fdecstp", 2), ("fscale", 2), ("fprem", 2), ("fldenv [esi]", 0),
                 ("fnstcw word ptr [esi]", 0), ("fninit", 2), ("fnsave [esi]; frstor [esi]", 3),
                 ("cmp edx, ebx; fcmovb st, st(1)", 2), ("cmp edx, ebx; fcmovnbe st, st(1)", 2)):
        if t != "fldenv [esi]":
            add(t, depth=d, **f)
    for t in ("fst dword ptr [esi]", "fstp dword ptr [esi]", "fist dword ptr [esi]", "fistp dword ptr [esi]", "fist word ptr [esi]",
              "fistp word ptr [esi]", "fistp qword ptr [esi]", "frndint"):
        add(t, depth=1, rc=True, **f)
    for t, d in (("fcom dword ptr [esi]", 1), ("fcom qword ptr [esi]", 1), ("fcomp st(1)", 2), ("fcom st(1)", 2), ("fcompp", 2), ("fucompp", 2),
                 ("fucom st(1)", 2), ("ftst", 1), ("fxam", 1), ("fxam", 0), ("ficom dword ptr [esi+4]", 1), ("ficom word ptr [esi+4]", 1),
                 ("fld qword ptr [esi]; fxam", 0), ("fnclex", 1)):
        # The condition codes, not the exception bits: those aren't kept (docs/recompiler-core.md).
        add(f"{t}; fnstsw ax; and eax, {'0x4500' if (t, d) == ('fxam', 0) else '0x7F00'}", depth=d, **f)
        add(f"{t}; fnstsw ax; test ah, 0x41; jne 1f; mov ebx, 7; 1: test ah, 5; jp 1f; mov ecx, 9; 1: xor eax, eax", depth=d, **f)
    for op in ("fcomi", "fcomip", "fucomi", "fucomip"):
        add(f"{op} st, st(1)", allf, depth=2, **f)
    for t, d in (("fsin", 1), ("fcos", 1), ("fsincos", 1), ("fptan", 1), ("fpatan", 2), ("fyl2x", 2), ("f2xm1", 1), ("fldpi", 0), ("fldl2e", 0),
                 ("fldl2t", 0), ("fldlg2", 0), ("fldln2", 0)):
        add(t, kind="trans", depth=d)
    return out


# ---------------------------------------------------------------- the states
F32 = [0, 0x80000000, 0x3F800000, 0xBF800000, 0x3F000000, 0x40490FDB, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC12345, 0x7F812345, 0xFFA00001,
       1, 0x80000001, 0x007FFFFF, 0x00800000, 0x7F7FFFFF, 0xFF7FFFFF, 0x4F000000, 0xCF000000, 0x4EFFFFFF, 0xCF000001, 0x5F000000, 0x3FC00000,
       0x40200000, 0xBFC00000, 0x46FFFE00, 0x46FFFF00, 0xC7000000, 0xC7000100, 0x3EFFFFFF, 0x4B000001, 0x4B7FFFFF, 0x34000000]
INT = [0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF, 0xFFFFFFFE,
       0xFFFFFF80, 0xFFFF8000, 0xFFFF7FFF, 0x55555555, 0xAAAAAAAA, 0x0F0F0F10, 0x80808080, 0x7F7F7F7F]
F64 = [0, 1 << 63, 0x3FF0000000000000, 0xBFF0000000000000, 0x7FF0000000000000, 0xFFF0000000000000, 0x7FF8000000000000, 0xFFF8000000012345,
       0x7FF0000000012345, 0xFFF4000000000000, 1, 0x800FFFFFFFFFFFFF, 0x0010000000000000, 0x7FEFFFFFFFFFFFFF, 0x41DFFFFFFFC00000,
       0x41E0000000000000, 0xC1E0000000000000, 0xC1E0000000200000, 0x43E0000000000000, 0xC3E0000000000000, 0x43DFFFFFFFFFFFFF,
       0x40DFFFC000000000, 0x40DFFFE000000000, 0xC0E0000000000000, 0xC0E0001000000000, 0x3FE0000000000000, 0x3FF8000000000000,
       0x4004000000000000, 0xBFF8000000000000, 0x3FDFFFFFFFFFFFFF, 0x3FF0000010000000, 0x3FF0000030000000, 0x3FF0000010000001,
       0x47EFFFFFF0000000, 0x47EFFFFFEFFFFFFF, 0x36A0000000000000, 0x3690000000000000, 0x3690000000000001, 0x380FFFFFF0000000,
       0x4340000000000001, 0x400921FB54442D18]


def rnd_i(r):
    return r.choice(INT) if r.random() < 0.6 else r.getrandbits(32)


def rnd_f(r):
    x = r.random()
    if x < 0.5:
        return r.choice(F32)
    if x < 0.9:
        return struct.unpack("<I", struct.pack("<f", r.uniform(-1000, 1000)))[0]
    return r.getrandbits(32)


def rnd_d(r, kind):
    x = r.random()
    if kind == "trans":  # in and out of range, no NaN payloads to round
        if x < 0.25:
            return r.choice([v for v in F64 if v >> 52 & 0x7FF not in (0, 0x7FF)] + F64[:2] + F64[4:6])
        return struct.unpack("<Q", struct.pack("<d", r.uniform(-1, 1) * 10 ** r.randrange(-3, 4)))[0]
    if x < 0.5:
        return r.choice(F64)
    if x < 0.7:  # a float's value: what the games' registers hold
        return struct.unpack("<Q", struct.pack("<d", struct.unpack("<f", struct.pack("<f", r.uniform(-1000, 1000)))[0]))[0]
    if x < 0.95:
        return struct.unpack("<Q", struct.pack("<d", r.uniform(-1, 1) * 2.0 ** r.randrange(-40, 70)))[0]
    return r.getrandbits(64)


# struct State in insns.h: fn, fault, 8 registers, cw, sw, top, valid; mm; st (doubles in and the lifted
# side's out); st80 (the processor's out); xmm; mem.
REC_FMT = struct.Struct(f"<2I8I4I8Q8Q16Q32I{BUF_SIZE}s")


def state(r, case, addr):
    kind = case.kind
    mem = bytearray()
    while len(mem) < BUF_SIZE:
        if kind == "int":
            mem += struct.pack("<I", rnd_i(r))
        elif kind == "sse" or (kind != "mmx" and r.random() < 0.5):
            mem += struct.pack("<2I", rnd_f(r), rnd_f(r) if kind == "sse" or r.random() < 0.7 else rnd_i(r))
        elif kind == "mmx":
            mem += struct.pack("<2I", *((r.randrange(70), 0) if r.random() < 0.3 else (rnd_i(r), rnd_f(r))))
        else:
            mem += struct.pack("<Q", rnd_d(r, kind))
    if "tbyte" in case.text:  # an extended real with its integer bit, a zero, an infinity or a NaN
        mant = (1 << 63) | r.getrandbits(63)
        se = r.choice([0x3FFF, 0xBFFF, 0x7FFF, 0x4000 + r.randrange(-1100, 1100), 0x3FFF - r.randrange(1022, 1090)])
        mem[0x20:0x2A] = struct.pack("<QH", mant if r.random() < 0.8 else 1 << 63, se)
    regs = [rnd_i(r) for _ in range(8)]
    if case.count and r.random() < 0.8:  # counts inside the width most of the time, and past it (masked to 5 bits)
        regs[1] = r.choice([0, 1, 2, case.count - 1, 32, 33, 64 + case.count // 2, r.randrange(case.count)])
    unaligned = 0 if kind != "int" else r.randrange(4)
    regs[4], regs[5], regs[6], regs[7] = STACK, REC, SRC + unaligned, DST + (0 if kind != "int" else r.randrange(4))
    if "std" in case.text and "lea edi" not in case.text:
        regs[6] += 32
        regs[7] += 32
    if r.random() < 0.4:  # equal operands, for ZF and the string compares
        regs[r.choice((0, 2))] = regs[r.choice((1, 3))]
        mem[DST - BUF:DST - BUF + 32] = mem[SRC - BUF:SRC - BUF + 32]
    rc = r.randrange(4) if case.rc else 0
    pc = r.choice((0, 2))
    cw = 0x7F | (3 if kind == "trans" else pc) << 8 | rc << 10
    top = (8 - case.depth) & 7 if r.random() < 0.7 else r.randrange(8)
    valid = sum(1 << ((top + k) & 7) for k in range(case.depth))
    st = [rnd_d(r, kind) for _ in range(8)]
    for p in range(8):  # as fld leaves them: a register never holds a signalling NaN
        if (st[p] & ~(1 << 63)) > 0x7FF0000000000000:
            st[p] |= 1 << 51
    if kind == "trans":
        # Within what the instructions take (f2xm1: 1; the processor reduces an
        # angle by a pi of 66 bits, the runtime by the true one, which a double shows in large ones).
        most = 1.0 if "f2xm1" in case.text else 1000.0 if re.search("sin|cos|tan", case.text) and "atan" not in case.text else math.inf
        for p in range(8):
            v = struct.unpack("<d", struct.pack("<Q", st[p]))[0]
            if math.isfinite(v) and abs(v) > most:
                st[p] = struct.unpack("<Q", struct.pack("<d", math.fmod(v, most)))[0]
    mm = [(r.choice(INT) << 32 | r.choice(INT)) if r.random() < 0.5 else r.randrange(70) if r.random() < 0.4 else r.getrandbits(64)
          for _ in range(8)]
    if kind == "mmx":
        valid, top = 0, 0
    xmm = [rnd_f(r) for _ in range(32)]
    return REC_FMT.pack(addr, 0, *regs, cw, 0, top, valid, *mm, *st, *([0] * 16), *xmm, bytes(mem))


# ---------------------------------------------------------------- the comparison
def d2x80(b):
    sign, e, m = b >> 63, (b >> 52) & 0x7FF, b & ((1 << 52) - 1)
    if e == 0x7FF:
        return (1 << 63) | (m << 11), sign << 15 | 0x7FFF
    if e == 0:
        if m == 0:
            return 0, sign << 15
        sh = 53 - m.bit_length()
        return m << (11 + sh), sign << 15 | (1 - 1023 + 16383 - sh)
    return (1 << 63) | (m << 11), sign << 15 | (e - 1023 + 16383)


def x80_float(mant, se):
    e = se & 0x7FFF
    if e == 0x7FFF:
        return math.nan if mant << 1 & (1 << 64) - 1 else math.copysign(math.inf, -1 if se >> 15 else 1)
    try:
        return math.ldexp(mant / (1 << 63), e - 16383) * (-1 if se >> 15 else 1)
    except OverflowError:
        return math.copysign(math.inf, -1 if se >> 15 else 1)


def out_of_double(mant, se):
    e = se & 0x7FFF
    return mant != 0 and e != 0x7FFF and not 16383 - 1022 <= e <= 16383 + 1023


def compare(case, before, native, lifted):
    """What differs, as text; None: nothing; "range": the processor's x87 value is outside a double's range."""
    b, n, m = REC_FMT.unpack(before), REC_FMT.unpack(native), REC_FMT.unpack(lifted)
    if n[1] or m[1]:
        return None if bool(n[1]) == bool(m[1]) else f"the processor {'faults' if n[1] else 'returns'}, the lifted code {'traps' if m[1] else 'returns'}"
    names = ["eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"]
    diff = [f"{names[k]} {n[2 + k]:08X}, lifted {m[2 + k]:08X}" for k in range(8) if n[2 + k] != m[2 + k]]
    diff += [f"xmm{k // 4}[{k % 4}] {n[46 + k]:08X}, lifted {m[46 + k]:08X}" for k in range(32) if n[46 + k] != m[46 + k]]
    if case.kind in ("x87", "trans", "mmx"):
        ns, ms = n[11] & 0x4700, m[11] & 0x4700
        if "fprem" in case.text and ns & 0x400:
            return "range"  # the processor stopped part way (C2); the runtime reduces fully, where the caller's loop ends
        if "fxam" in case.text and ns & 0x4500 == 0x4100:
            ns, ms = ns & ~0x200, ms & ~0x200  # an empty register's sign: whatever was left there
        if case.kind == "trans":  # C1 is the direction the processor rounded in
            ns, ms = ns & ~0x200, ms & ~0x200
        elif "fcom" not in case.text and "fucom" not in case.text and "fxam" not in case.text and "ftst" not in case.text and "fprem" not in case.text:
            ns = ms = 0  # C1 likewise; the others are undefined
        for name, x, y in (("cw", n[10], m[10]), ("status", ns, ms), ("top", n[12], m[12]), ("tags", n[13], m[13])):
            if x != y:
                diff.append(f"{name} {x:04X}, lifted {y:04X}")
        if case.kind == "mmx":
            diff += [f"mm{k} {n[14 + k]:016X}, lifted {m[14 + k]:016X}" for k in range(8) if n[14 + k] != m[14 + k]]
        else:
            for p in range(8):
                if not n[13] >> p & 1:
                    continue
                x, y = (n[30 + 2 * p], n[31 + 2 * p]), d2x80(m[22 + p])
                if x == y:
                    continue
                if out_of_double(*x) or (case.text.count("; f") and y[0] << 1 & (1 << 64) - 1 == 0 and x[0] << 1 & (1 << 64) - 1):
                    return "range"  # the last value, or one on the way to it
                if case.kind == "trans" or "fscale" in case.text or "fild qword" in case.text or "tbyte" in case.text:
                    u, v = x80_float(*x), x80_float(*y)
                    if u == v or (u != u and v != v and x[1] == y[1]) or abs(u - v) <= math.ulp(u):
                        continue
                diff.append(f"r{p} {x[1]:04X}.{x[0]:016X}, lifted {y[1]:04X}.{y[0]:016X}")
    a, c = n[78], m[78]
    if a != c:
        at = [k for k in range(BUF_SIZE) if a[k] != c[k] and not STACK - BUF - 64 <= k < STACK - BUF]
        if at and "fnsave" not in case.text:
            k = at[0]
            diff.append(f"memory at +{k:X}: {a[k:k + 8].hex()}, lifted {c[k:k + 8].hex()}")
    return "; ".join(diff) or None


# ---------------------------------------------------------------- building
def write_xbe(path, text):
    size = (len(text) + 0xFFF) & ~0xFFF
    img = bytearray(0x1000) + text.ljust(size, b"\xCC") + bytes(0x1000)
    rdata = TEXT + size

    def put(o, *v):
        struct.pack_into(f"<{len(v)}I", img, o, *v)
    img[:4] = b"XBEH"
    put(0x104, BASE, 0x1000, rdata + 0x1000 - BASE)
    put(0x118, BASE + 0x400, 2, BASE + 0x200)
    put(0x128, TEXT ^ 0xA8FC57AB)
    put(0x130, 0x10000)
    put(0x158, rdata ^ 0x5B6D40B6)
    for k, (flags, va, n, raw, name) in enumerate(((6, TEXT, size, 0x1000, 0x300), (2, rdata, 0x1000, 0x1000 + size, 0x308))):
        put(0x200 + k * 56, flags, va, n, raw, n, BASE + name)
        put(0x200 + k * 56 + 28, BASE + 0x380 + 4 * k, BASE + 0x390 + 4 * k)
    img[0x300:0x306], img[0x308:0x30F] = b".text\0", b".rdata\0"
    put(0x400, 0x1D0)
    open(path, "wb").write(img)


def object_text(path):
    """The .text section of a 32-bit COFF object."""
    d = open(path, "rb").read()
    n, opt = struct.unpack_from("<H", d, 2)[0], struct.unpack_from("<H", d, 16)[0]
    for k in range(n):
        o = 20 + opt + 40 * k
        if d[o:o + 8].rstrip(b"\0") == b".text":
            size, raw, _, _, relocs = struct.unpack_from("<IIIIH", d, o + 16)
            if relocs:
                sys.exit("insns: the assembled cases have relocations")
            return d[raw:raw + size]
    sys.exit("insns: no .text in the assembled cases")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--qilin", required=True)
    ap.add_argument("--cxx", default=f'"{sys.executable}" -m ziglang c++')
    ap.add_argument("--work", default=os.path.join(tempfile.gettempdir(), "qilin-insns"))
    ap.add_argument("--vectors", type=int, default=48, help="states per function")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--only", help="the cases whose text holds this")
    ap.add_argument("--build-jobs", type=int, default=2)
    ap.add_argument("--show", type=int, default=2, help="mismatches shown per case")
    args = ap.parse_args()
    if os.name != "nt":
        sys.exit("insns: the processor's half is a Win32 program: run it on Windows")
    os.makedirs(args.work, exist_ok=True)
    cxx = [c.strip('"') for c in shlex.split(args.cxx, posix=False)]
    path = lambda n: os.path.join(args.work, n)  # noqa: E731

    funcs = [(c, body) for c in cases() if not args.only or args.only in c.text for body in c.bodies()]
    if not funcs:
        sys.exit("insns: no case matches")
    lines = [".intel_syntax noprefix", ".text"]
    lines += [f"call f{k}" for k in range(len(funcs))] + ["ret"]
    for k, (_, body) in enumerate(funcs):
        lines += [".balign 16, 0xCC", f"f{k}:", *body, "ret"]
    open(path("cases.s"), "w").write("\n".join(lines) + "\n")
    x86 = [*cxx, "-target", "x86-windows-gnu"]
    subprocess.run([*x86, "-c", path("cases.s"), "-o", path("cases.o")], check=True)
    text = object_text(path("cases.o"))
    # The calls at the start give each function's address.
    addrs = [TEXT + 5 * k + 5 + struct.unpack_from("<i", text, 5 * k + 1)[0] for k in range(len(funcs))]
    open(path("cases.bin"), "wb").write(text)
    write_xbe(path("cases.xbe"), text)

    gen = path("gen")
    lift = subprocess.run([args.qilin, "lift", path("cases.xbe"), "--out", gen, "--any-build", "--inline", "0"], capture_output=True, text=True)
    print((lift.stdout.splitlines() or [lift.stderr])[0])
    flags = ["-std=c++23", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", "-DQILIN_CHECKED_MEMORY",
             "-I", os.path.join(ROOT, "recomp", "runtime")]
    srcs = [os.path.join(gen, f) for f in sorted(os.listdir(gen)) if f.endswith(".cpp")]
    srcs += [os.path.join(HERE, "insns_lifted.cpp"), os.path.join(ROOT, "recomp", "runtime", "dispatch.cpp")]

    def cc(src):
        obj = path(os.path.basename(src) + ".o")
        subprocess.run([*cxx, *flags, "-c", src, "-o", obj], check=True)
        return obj

    with cf.ThreadPoolExecutor(args.build_jobs) as pool:
        objs = list(pool.map(cc, srcs))
    subprocess.run([*cxx, *objs, "-o", path("lifted.exe")], check=True)
    subprocess.run([*x86, "-O1", "-msse", os.path.join(HERE, "insns_native.cpp"), "-o", path("native.exe")], check=True)

    r = random.Random(args.seed)
    index, states = [], []
    for k, (c, _) in enumerate(funcs):
        for _ in range(args.vectors if c.depth or c.kind != "x87" else 4):
            index.append(k)
            states.append(state(r, c, addrs[k]))
    open(path("states"), "wb").write(b"".join(states))
    subprocess.run([path("native.exe"), path("states"), path("native.out"), path("cases.bin")], check=True)
    subprocess.run([path("lifted.exe"), path("states"), path("lifted.out")], check=True)
    size = REC_FMT.size
    native, lifted = open(path("native.out"), "rb").read(), open(path("lifted.out"), "rb").read()
    if len(native) != size * len(states) or len(lifted) != len(native):
        sys.exit("insns: a run ended early")

    bad, shown, tally, missing = Counter(), Counter(), Counter(), set()
    for j, (k, before) in enumerate(zip(index, states)):
        n, m = native[j * size:(j + 1) * size], lifted[j * size:(j + 1) * size]
        if struct.unpack_from("<I", m, 4)[0] == 2:
            missing.add(k)
            continue
        d = compare(funcs[k][0], before, n, m)
        if d == "range":
            tally["range"] += 1
        elif d:
            bad[k] += 1
            if shown[k] < args.show:
                shown[k] += 1
                b = REC_FMT.unpack(before)
                print(f"{'; '.join(funcs[k][1])}\n    from eax {b[2]:08X} ecx {b[3]:08X} edx {b[4]:08X} ebx {b[5]:08X} cw {b[10]:04X} "
                      f"xmm0 {b[46]:08X} xmm1 {b[50]:08X} st0 {b[22 + (b[12] & 7)]:016X} st1 {b[22 + (b[12] + 1 & 7)]:016X} "
                      f"[esi] {b[78][b[8] - BUF:b[8] - BUF + 8].hex()}\n    {d}")
        else:
            tally["alike"] += 1
    for k in sorted(missing):
        print("not lifted:", "; ".join(funcs[k][1]))
    print(f"insns: {len(funcs)} functions, {len(states)} trials: {tally['alike']} alike, {tally['range']} "
          f"outside a double's range (skipped), {sum(bad.values())} mismatches in {len(bad)} functions, {len(missing)} not lifted")
    sys.exit(1 if bad or missing else 0)


if __name__ == "__main__":
    main()
