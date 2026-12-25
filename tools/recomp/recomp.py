"""Recompilateur statique PowerPC (Gekko/Broadway) -> C++.

Entrées : main.dol, symbols.txt de dtk (limites de fonctions, tables de saut),
          hle.txt (fonctions remplacées par du code hôte).
Sortie  : gen/ppc_funcs.h, gen/ppc_funcs_NNN.cpp, gen/ppc_func_table.cpp

Usage : python -I tools/recomp/recomp.py config/ROUPAF out_gen
"""
import os
import re
import struct
import sys
from collections import Counter, defaultdict

cfg_dir, out_dir = sys.argv[1], sys.argv[2]
os.makedirs(out_dir, exist_ok=True)

# --------------------------------------------------------------------------
# DOL
# --------------------------------------------------------------------------
def load_dol(path):
    data = open(path, "rb").read()
    offs = struct.unpack(">18I", data[0:0x48])
    addrs = struct.unpack(">18I", data[0x48:0x90])
    sizes = struct.unpack(">18I", data[0x90:0xD8])
    secs = []
    for i in range(18):
        if sizes[i]:
            secs.append((addrs[i], sizes[i], offs[i], i < 7))
    return data, secs

cfg_text = open(os.path.join(cfg_dir, "config.yml"), encoding="utf-8").read()
dol_path = re.search(r"^object:\s*(\S+)", cfg_text, re.M).group(1)
if len(sys.argv) > 3:  # chemin du main.dol fourni par le launcher
    dol_path = sys.argv[3]
dol, sections = load_dol(dol_path)

def read32(addr):
    for a, s, o, _ in sections:
        if a <= addr < a + s:
            return struct.unpack_from(">I", dol, o + addr - a)[0]
    raise KeyError(hex(addr))

def in_text(addr):
    return any(a <= addr < a + s for a, s, o, t in sections if t)

# --------------------------------------------------------------------------
# Symboles
# --------------------------------------------------------------------------
RE_SYM = re.compile(r"^(\S+) = (\S+):0x([0-9A-Fa-f]+); // (.*)$")
funcs = {}       # addr -> (name, size)
jumptables = {}  # addr -> size
for line in open(os.path.join(cfg_dir, "symbols.txt"), encoding="utf-8"):
    m = RE_SYM.match(line.strip())
    if not m:
        continue
    name, sec, addr, attrs = m.group(1), m.group(2), int(m.group(3), 16), m.group(4)
    size = re.search(r"size:0x([0-9A-Fa-f]+)", attrs)
    size = int(size.group(1), 16) if size else 0
    if "type:function" in attrs and size:
        funcs[addr] = (name, size)
    elif name.startswith("jumptable_"):
        jumptables[addr] = size

# Points d'entrée secondaires (ex. _savegpr_N/_restgpr_N de CodeWarrior) :
# toute cible de bl/b qui tombe au milieu d'une fonction devient une
# fonction synthétique allant de la cible jusqu'à la fin de la fonction hôte.
def _scan_mid_entries():
    import bisect
    starts = sorted(funcs)
    extra = {}
    for s in starts:
        size = funcs[s][1]
        for pc in range(s, s + size, 4):
            w = read32(pc)
            if (w >> 26) != 18:
                continue
            li = w & 0x03FFFFFC
            if li & 0x02000000:
                li -= 0x04000000
            t = (li if w & 2 else pc + li) & 0xFFFFFFFF
            if t in funcs or t in extra:
                continue
            if s <= t < s + size and not (w & 1):
                continue  # saut interne
            i = bisect.bisect_right(starts, t) - 1
            if i >= 0 and starts[i] <= t < starts[i] + funcs[starts[i]][1]:
                host = starts[i]
                extra[t] = (f"entry_{t:08X}", host + funcs[host][1] - t)
    return extra

funcs.update(_scan_mid_entries())

hle = {}
hle_path = os.path.join(cfg_dir, "hle.txt")
if os.path.exists(hle_path):
    for line in open(hle_path, encoding="utf-8"):
        line = line.split("#")[0].strip()
        if line:
            a, n = line.split()[:2]
            hle[int(a, 16)] = n

# Crochets : appel d'une fonction hôte avant l'instruction à une adresse donnée
# (boucles d'attente active sur le matériel, boucle d'inactivité…)
hooks = {}
hooks_path = os.path.join(cfg_dir, "hooks.txt")
if os.path.exists(hooks_path):
    for line in open(hooks_path, encoding="utf-8"):
        line = line.split("#")[0].strip()
        if line:
            a, n = line.split()[:2]
            hooks[int(a, 16)] = n

def cident(name, addr):
    s = re.sub(r"[^0-9A-Za-z_]", "_", name)
    if not s or s[0].isdigit():
        s = f"fn_{addr:08X}"
    return s

ident = {}
used = Counter()
for addr in sorted(funcs):
    n = hle.get(addr) or cident(funcs[addr][0], addr)
    used[n] += 1
    if used[n] > 1:
        n = f"{n}_{addr:08X}"
    ident[addr] = "ppc_" + n
func_addrs = sorted(funcs)

# --------------------------------------------------------------------------
# Décodage
# --------------------------------------------------------------------------
def sext16(v):
    return v - 0x10000 if v & 0x8000 else v

def sext12(v):
    return v - 0x1000 if v & 0x800 else v

def mask32(mb, me):
    if mb <= me:
        m = ((0xFFFFFFFF >> mb) & (0xFFFFFFFF << (31 - me))) & 0xFFFFFFFF
    else:
        m = ((0xFFFFFFFF >> mb) | (0xFFFFFFFF << (31 - me))) & 0xFFFFFFFF
    return m

def branch_target(w, pc):
    op = w >> 26
    if op == 18:
        li = w & 0x03FFFFFC
        if li & 0x02000000:
            li -= 0x04000000
        return (li if w & 2 else pc + li) & 0xFFFFFFFF
    if op == 16:
        bd = sext16(w & 0xFFFC)
        return (bd if w & 2 else pc + bd) & 0xFFFFFFFF
    return None

class Unsupported(Exception):
    pass

R = lambda n: f"ctx.r[{n}]"
F = lambda n: f"ctx.f[{n}].f"
P1 = lambda n: f"ctx.ps1[{n}]"
def RA0(a):
    return "0u" if a == 0 else R(a)

def cr0(expr="(int32_t)" ):
    return ""

def set_cr0(var):
    return (f"ctx.crb[0]=(int32_t){var}<0; ctx.crb[1]=(int32_t){var}>0; "
            f"ctx.crb[2]={var}==0; ctx.crb[3]=ctx.xer_so;")

def bc_cond(bo, bi, use_ctr=True):
    conds, pre = [], ""
    if not (bo & 4) and use_ctr:
        pre = "ctx.ctr--; "
        conds.append("ctx.ctr==0" if bo & 2 else "ctx.ctr!=0")
    if not (bo & 16):
        conds.append(f"ctx.crb[{bi}]" if bo & 8 else f"!ctx.crb[{bi}]")
    return pre, (" && ".join(conds) if conds else None)

SPR_NAMES = {1: "XER", 8: "LR", 9: "CTR"}

stats = Counter()
unsupported = Counter()

def emit(w, pc, fn):
    """Retourne une liste de lignes C++ pour l'instruction w à l'adresse pc."""
    op = w >> 26
    rD = (w >> 21) & 31
    rA = (w >> 16) & 31
    rB = (w >> 11) & 31
    rC = (w >> 6) & 31
    uimm = w & 0xFFFF
    simm = sext16(uimm)
    rc = w & 1
    xo10 = (w >> 1) & 0x3FF
    xo9 = (w >> 1) & 0x1FF
    xo5 = (w >> 1) & 0x1F
    ea_d = f"({RA0(rA)} + {simm}u)" if simm >= 0 else f"({RA0(rA)} - {-simm}u)"
    ea_du = f"({R(rA)} + {simm}u)" if simm >= 0 else f"({R(rA)} - {-simm}u)"
    ea_x = f"({RA0(rA)} + {R(rB)})"
    ea_xu = f"({R(rA)} + {R(rB)})"
    out = []
    O = out.append

    def rec(var):
        if rc:
            O(set_cr0(var))

    # ---- branches -----------------------------------------------------
    if op == 18:
        tgt = branch_target(w, pc)
        if w & 1:
            O(f"ctx.lr = 0x{pc+4:08X}u;")
            O(fn.call(tgt))
        else:
            O(fn.jump(tgt))
        return out
    if op == 16:
        bo, bi = rD, rA
        tgt = branch_target(w, pc)
        pre, cond = bc_cond(bo, bi)
        if pre:
            O(pre)
        body = []
        if w & 1:
            body = [f"ctx.lr = 0x{pc+4:08X}u;", fn.call(tgt)]
        else:
            body = [fn.jump(tgt)]
        if cond:
            O(f"if ({cond}) {{ " + " ".join(body) + " }")
        else:
            out.extend(body)
        return out
    if op == 19:
        if xo10 == 16:   # bclr
            bo, bi = rD, rA
            pre, cond = bc_cond(bo, bi)
            if pre:
                O(pre)
            if w & 1:
                body = f"{{ uint32_t t = ctx.lr; ctx.lr = 0x{pc+4:08X}u; PPC_CALL_INDIRECT(t); }}"
            else:
                body = "return;"
            O(f"if ({cond}) {body}" if cond else body)
            return out
        if xo10 == 528:  # bcctr
            bo, bi = rD, rA
            _, cond = bc_cond(bo | 4, bi, use_ctr=False)
            if w & 1:
                body = f"{{ ctx.lr = 0x{pc+4:08X}u; PPC_CALL_INDIRECT(ctx.ctr); }}"
            else:
                body = fn.switch_ctr(pc)
            O(f"if ({cond}) {{ {body} }}" if cond else body)
            return out
        crops = {257: "{a} & {b}", 129: "{a} & !{b}", 289: "{a} == {b}", 225: "!({a} & {b})",
                 33: "!({a} | {b})", 449: "{a} | {b}", 417: "{a} | !{b}", 193: "{a} ^ {b}"}
        if xo10 in crops:
            e = crops[xo10].format(a=f"ctx.crb[{rA}]", b=f"ctx.crb[{rB}]")
            O(f"ctx.crb[{rD}] = ({e}) & 1;")
            return out
        if xo10 == 0:   # mcrf
            d, s = rD >> 2, rA >> 2
            O(f"memcpy(&ctx.crb[{d*4}], &ctx.crb[{s*4}], 4);")
            return out
        if xo10 == 150:  # isync
            return out
        if xo10 == 50:   # rfi
            O(f"ppc_unimplemented(ctx, 0x{pc:08X}u, \"rfi\"); return;")
            return out
        raise Unsupported(f"op19 xo{xo10}")

    # ---- entiers, immédiats --------------------------------------------
    if op == 14:
        O(f"{R(rD)} = {RA0(rA)} + {simm & 0xFFFFFFFF:#x}u;")
        return out
    if op == 15:
        O(f"{R(rD)} = {RA0(rA)} + {(simm << 16) & 0xFFFFFFFF:#x}u;")
        return out
    if op in (12, 13):  # addic / addic.
        O(f"{{ uint64_t t = (uint64_t){R(rA)} + {simm & 0xFFFFFFFF:#x}u; ctx.xer_ca = (uint8_t)(t >> 32); {R(rD)} = (uint32_t)t; }}")
        if op == 13:
            O(set_cr0(R(rD)))
        return out
    if op == 8:  # subfic
        O(f"{{ uint64_t t = (uint64_t)(uint32_t)~{R(rA)} + {simm & 0xFFFFFFFF:#x}u + 1; ctx.xer_ca = (uint8_t)(t >> 32); {R(rD)} = (uint32_t)t; }}")
        return out
    if op == 7:
        O(f"{R(rD)} = (uint32_t)((int32_t){R(rA)} * {simm});")
        return out
    if op == 11:  # cmpi
        f = rD >> 2
        O(f"PPC_CMP_S({f}, (int32_t){R(rA)}, (int32_t){simm});")
        return out
    if op == 10:  # cmpli
        f = rD >> 2
        O(f"PPC_CMP_U({f}, {R(rA)}, {uimm:#x}u);")
        return out
    if op == 24:
        if w == 0x60000000:
            return out
        O(f"{R(rA)} = {R(rD)} | {uimm:#x}u;")
        return out
    if op == 25:
        O(f"{R(rA)} = {R(rD)} | {uimm << 16:#x}u;")
        return out
    if op == 26:
        O(f"{R(rA)} = {R(rD)} ^ {uimm:#x}u;")
        return out
    if op == 27:
        O(f"{R(rA)} = {R(rD)} ^ {uimm << 16:#x}u;")
        return out
    if op == 28:
        O(f"{R(rA)} = {R(rD)} & {uimm:#x}u;")
        O(set_cr0(R(rA)))
        return out
    if op == 29:
        O(f"{R(rA)} = {R(rD)} & {uimm << 16:#x}u;")
        O(set_cr0(R(rA)))
        return out
    if op in (20, 21, 23):
        sh, mb, me = rB, (w >> 6) & 31, (w >> 1) & 31
        m = mask32(mb, me)
        rot = f"PPC_ROTL({R(rD)}, {sh})" if op != 23 else f"PPC_ROTL({R(rD)}, {R(rB)} & 31)"
        if op == 21 or op == 23:
            if op == 21 and sh == 0:
                O(f"{R(rA)} = {R(rD)} & {m:#x}u;")
            else:
                O(f"{R(rA)} = {rot} & {m:#x}u;")
        else:
            O(f"{R(rA)} = ({rot} & {m:#x}u) | ({R(rA)} & {(~m) & 0xFFFFFFFF:#x}u);")
        rec(R(rA))
        return out
    if op == 17:  # sc
        O(f"ppc_syscall(ctx, base, 0x{pc:08X}u);")
        return out
    if op == 3:   # twi
        O(f"ppc_trap(ctx, 0x{pc:08X}u);")
        return out

    # ---- loads / stores D-form ------------------------------------------
    LD = {32: ("U32", "", False), 33: ("U32", "", True), 34: ("U8", "", False),
          35: ("U8", "", True), 40: ("U16", "", False), 41: ("U16", "", True),
          42: ("U16", "(uint32_t)(int32_t)(int16_t)", False),
          43: ("U16", "(uint32_t)(int32_t)(int16_t)", True)}
    if op in LD:
        t, cast, upd = LD[op]
        ea = ea_du if upd else ea_d
        if upd:
            O(f"{{ uint32_t ea = {ea}; {R(rD)} = {cast}PPC_LOAD_{t}(ea); {R(rA)} = ea; }}")
        else:
            O(f"{R(rD)} = {cast}PPC_LOAD_{t}({ea});")
        return out
    ST = {36: ("U32", False), 37: ("U32", True), 38: ("U8", False), 39: ("U8", True),
          44: ("U16", False), 45: ("U16", True)}
    # Écritures vers le write-gather pipe GX (lis rX, 0xCC01 ; stX -0x8000(rX)) :
    # adresse vérifiée à l'exécution, redirigées vers la FIFO émulée.
    wgp = ((w & 0xFFFF) == 0x8000 or rA in fn.wgp_regs) and rA not in (0, 2, 13) and op in (36, 37, 38, 39, 44, 45, 52, 53, 54, 55)
    if wgp:
        WT = {36: ("U32", 4), 37: ("U32", 4), 38: ("U8", 1), 39: ("U8", 1), 44: ("U16", 2), 45: ("U16", 2)}
        if op in WT:
            t, n = WT[op]
            v, sv = R(rD), f"PPC_STORE_{t}(ea, {R(rD)})"
        elif op in (52, 53):
            n, v, sv = 4, f"ppc_f32_bits((float){F(rD)})", f"PPC_STORE_F32(ea, (float){F(rD)})"
        else:
            n, v, sv = 8, f"ctx.f[{rD}].u", f"PPC_STORE_U64(ea, ctx.f[{rD}].u)"
        upd = op in (37, 39, 45, 53, 55)
        ea = ea_du if upd else ea_d
        O(f"{{ uint32_t ea = {ea}; if ((ea & 0xFFFFF000u) == 0xCC008000u) wgp_put({v}, {n}); else {sv};" + (f" {R(rA)} = ea;" if upd else "") + " }")
        return out
    if op in ST:
        t, upd = ST[op]
        if upd:
            O(f"{{ uint32_t ea = {ea_du}; PPC_STORE_{t}(ea, {R(rD)}); {R(rA)} = ea; }}")
        else:
            O(f"PPC_STORE_{t}({ea_d}, {R(rD)});")
        return out
    if op == 46:  # lmw
        O(f"{{ uint32_t ea = {ea_d}; for (int i = {rD}; i < 32; i++, ea += 4) ctx.r[i] = PPC_LOAD_U32(ea); }}")
        return out
    if op == 47:  # stmw
        O(f"{{ uint32_t ea = {ea_d}; for (int i = {rD}; i < 32; i++, ea += 4) PPC_STORE_U32(ea, ctx.r[i]); }}")
        return out
    if op in (48, 49):
        ea = ea_du if op == 49 else ea_d
        O(f"{{ uint32_t ea = {ea}; {F(rD)} = {P1(rD)} = (double)PPC_LOAD_F32(ea);" + (f" {R(rA)} = ea;" if op == 49 else "") + " }")
        return out
    if op in (50, 51):
        ea = ea_du if op == 51 else ea_d
        O(f"{{ uint32_t ea = {ea}; ctx.f[{rD}].u = PPC_LOAD_U64(ea);" + (f" {R(rA)} = ea;" if op == 51 else "") + " }")
        return out
    if op in (52, 53):
        ea = ea_du if op == 53 else ea_d
        O(f"{{ uint32_t ea = {ea}; PPC_STORE_F32(ea, (float){F(rD)});" + (f" {R(rA)} = ea;" if op == 53 else "") + " }")
        return out
    if op in (54, 55):
        ea = ea_du if op == 55 else ea_d
        O(f"{{ uint32_t ea = {ea}; PPC_STORE_U64(ea, ctx.f[{rD}].u);" + (f" {R(rA)} = ea;" if op == 55 else "") + " }")
        return out

    # ---- paired singles quantifiés D-form --------------------------------
    if op in (56, 57, 60, 61):
        d = sext12(w & 0xFFF)
        i = (w >> 12) & 7
        W = (w >> 15) & 1
        base_ea = (R(rA) if op in (57, 61) else RA0(rA))
        ea = f"({base_ea} + {d & 0xFFFFFFFF:#x}u)"
        upd = f" {R(rA)} = ea;" if op in (57, 61) else ""
        if op in (56, 57):
            O(f"{{ uint32_t ea = {ea}; ppc_psq_load(ctx, base, ea, {rD}, {W}, ctx.gqr[{i}]);{upd} }}")
        else:
            O(f"{{ uint32_t ea = {ea}; ppc_psq_store(ctx, base, ea, {rD}, {W}, ctx.gqr[{i}]);{upd} }}")
        return out

    # ---- op 4 : paired singles ------------------------------------------
    if op == 4:
        return emit_ps(w, pc, rD, rA, rB, rC, rc, xo10, xo5)

    # ---- op 59 : flottants simple précision -----------------------------
    if op == 59:
        a, b, c, d = F(rA), F(rB), F(rC), F(rD)
        ops = {18: f"{a} / {b}", 20: f"{a} - {b}", 21: f"{a} + {b}",
               24: f"1.0 / {b}", 25: f"{a} * {c}",
               28: f"{a} * {c} - {b}", 29: f"{a} * {c} + {b}",
               30: f"-({a} * {c} - {b})", 31: f"-({a} * {c} + {b})"}
        if xo5 in ops:
            O(f"{d} = {P1(rD)} = PPC_ROUND_SINGLE({ops[xo5]});")
            if rc:
                O("/* Rc flottant ignoré */")
            return out
        raise Unsupported(f"op59 xo{xo5}")

    # ---- op 63 : flottants double / divers ------------------------------
    if op == 63:
        a, b, c, d = F(rA), F(rB), F(rC), F(rD)
        aops = {18: f"{a} / {b}", 20: f"{a} - {b}", 21: f"{a} + {b}",
                25: f"{a} * {c}", 26: f"1.0 / sqrt({b})",
                28: f"{a} * {c} - {b}", 29: f"{a} * {c} + {b}",
                30: f"-({a} * {c} - {b})", 31: f"-({a} * {c} + {b})"}
        if xo5 in aops:
            O(f"{d} = {aops[xo5]};")
            return out
        if xo5 == 23:  # fsel
            O(f"{d} = ({a} >= 0.0) ? {c} : {b};")
            return out
        if xo10 in (0, 32):
            f = rD >> 2
            O(f"PPC_FCMP({f}, {a}, {b});")
            return out
        if xo10 == 12:
            O(f"{d} = {P1(rD)} = PPC_ROUND_SINGLE({b});")
            return out
        if xo10 in (14, 15):
            O(f"ctx.f[{rD}].u = 0xFFF8000000000000ull | (uint32_t)ppc_fctiw({b}, {1 if xo10 == 15 else 0});")
            return out
        if xo10 == 40:
            O(f"{d} = -{b};"); return out
        if xo10 == 72:
            O(f"ctx.f[{rD}].u = ctx.f[{rB}].u;"); return out
        if xo10 == 136:
            O(f"{d} = -fabs({b});"); return out
        if xo10 == 264:
            O(f"{d} = fabs({b});"); return out
        if xo10 == 583:
            O(f"ctx.f[{rD}].u = ctx.fpscr;"); return out
        if xo10 == 711:
            O(f"ctx.fpscr = (uint32_t)ctx.f[{rB}].u; ppc_update_fpscr(ctx);"); return out
        if xo10 in (38, 70):
            bit = 31 - rD
            if xo10 == 38:
                O(f"ctx.fpscr |= {1 << bit:#x}u; ppc_update_fpscr(ctx);")
            else:
                O(f"ctx.fpscr &= ~{1 << bit:#x}u; ppc_update_fpscr(ctx);")
            return out
        if xo10 == 134:  # mtfsfi
            f = rD >> 2
            imm = (w >> 12) & 15
            sh = 28 - 4 * f
            O(f"ctx.fpscr = (ctx.fpscr & ~{0xF << sh:#x}u) | {imm << sh:#x}u; ppc_update_fpscr(ctx);")
            return out
        if xo10 == 64:  # mcrfs
            O(f"/* mcrfs */ for (int i = 0; i < 4; i++) ctx.crb[{(rD>>2)*4}+i] = (ctx.fpscr >> (31 - ({(rA>>2)*4}+i))) & 1;")
            return out
        raise Unsupported(f"op63 xo{xo10}")

    # ---- op 31 ----------------------------------------------------------
    if op == 31:
        return emit_31(w, pc, rD, rA, rB, rc, xo10, xo9, ea_x, ea_xu, fn)

    raise Unsupported(f"op{op}")


ARITH = {8, 10, 11, 40, 75, 104, 136, 138, 200, 202, 232, 234, 235, 266, 459, 491}

def emit_31(w, pc, rD, rA, rB, rc, xo10, xo9, ea_x, ea_xu, fn):
    out = []
    O = out.append
    a, b, d = R(rA), R(rB), R(rD)

    def rec(var):
        if rc:
            O(set_cr0(var))

    if xo9 in ARITH and xo10 not in (535, 523):
        if (w >> 10) & 1:
            O("/* OE ignoré */")
        x = xo9
        if x == 266: O(f"{d} = {a} + {b};")
        elif x == 40: O(f"{d} = {b} - {a};")
        elif x == 104: O(f"{d} = (uint32_t)(-(int32_t){a});")
        elif x == 235: O(f"{d} = (uint32_t)((int32_t){a} * (int32_t){b});")
        elif x == 75: O(f"{d} = (uint32_t)(((int64_t)(int32_t){a} * (int64_t)(int32_t){b}) >> 32);")
        elif x == 11: O(f"{d} = (uint32_t)(((uint64_t){a} * (uint64_t){b}) >> 32);")
        elif x == 491: O(f"{d} = ppc_divw({a}, {b});")
        elif x == 459: O(f"{d} = {b} ? {a} / {b} : 0u;")
        elif x == 10: O(f"{{ uint64_t t = (uint64_t){a} + {b}; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        elif x == 138: O(f"{{ uint64_t t = (uint64_t){a} + {b} + ctx.xer_ca; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        elif x == 8: O(f"{{ uint64_t t = (uint64_t)(uint32_t)~{a} + {b} + 1; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        elif x == 136: O(f"{{ uint64_t t = (uint64_t)(uint32_t)~{a} + {b} + ctx.xer_ca; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        elif x == 202: O(f"{{ uint64_t t = (uint64_t){a} + ctx.xer_ca; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        elif x == 200: O(f"{{ uint64_t t = (uint64_t)(uint32_t)~{a} + ctx.xer_ca; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        elif x == 234: O(f"{{ uint64_t t = (uint64_t){a} + ctx.xer_ca + 0xFFFFFFFFull; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        elif x == 232: O(f"{{ uint64_t t = (uint64_t)(uint32_t)~{a} + ctx.xer_ca + 0xFFFFFFFFull; ctx.xer_ca = (uint8_t)(t >> 32); {d} = (uint32_t)t; }}")
        rec(d)
        return out

    s, ra = d, a  # forme logique : rS = champ rD, résultat dans rA
    x = xo10
    if x == 0 or x == 32:
        f = rD >> 2
        if x == 0:
            O(f"PPC_CMP_S({f}, (int32_t){a}, (int32_t){b});")
        else:
            O(f"PPC_CMP_U({f}, {a}, {b});")
        return out
    logic = {28: f"{s} & {b}", 60: f"{s} & ~{b}", 444: f"{s} | {b}", 412: f"{s} | ~{b}",
             316: f"{s} ^ {b}", 124: f"~({s} | {b})", 476: f"~({s} & {b})", 284: f"~({s} ^ {b})"}
    if x in logic:
        O(f"{ra} = {logic[x]};"); rec(ra); return out
    if x == 24:
        O(f"{ra} = ({b} & 0x20) ? 0u : ({s} << ({b} & 31));"); rec(ra); return out
    if x == 536:
        O(f"{ra} = ({b} & 0x20) ? 0u : ({s} >> ({b} & 31));"); rec(ra); return out
    if x == 792:
        O(f"{{ uint32_t n = {b} & 0x3F; int32_t v = (int32_t){s}; if (n > 31) {{ {ra} = (uint32_t)(v >> 31); ctx.xer_ca = v < 0; }} else {{ {ra} = (uint32_t)(v >> n); ctx.xer_ca = (v < 0) && n && (((uint32_t)v << (32 - n)) != 0); }} }}")
        rec(ra); return out
    if x == 824:
        n = rB
        if n == 0:
            O(f"{ra} = {s}; ctx.xer_ca = 0;")
        else:
            O(f"{{ int32_t v = (int32_t){s}; ctx.xer_ca = (v < 0) && (((uint32_t)v << {32 - n}) != 0); {ra} = (uint32_t)(v >> {n}); }}")
        rec(ra); return out
    if x == 26:
        O(f"{ra} = {s} ? (uint32_t)__builtin_clz({s}) : 32u;"); rec(ra); return out
    if x == 922:
        O(f"{ra} = (uint32_t)(int32_t)(int16_t){s};"); rec(ra); return out
    if x == 954:
        O(f"{ra} = (uint32_t)(int32_t)(int8_t){s};"); rec(ra); return out

    # loads/stores indexés
    LX = {23: ("U32", "", False), 55: ("U32", "", True), 87: ("U8", "", False), 119: ("U8", "", True),
          279: ("U16", "", False), 311: ("U16", "", True),
          343: ("U16", "(uint32_t)(int32_t)(int16_t)", False), 375: ("U16", "(uint32_t)(int32_t)(int16_t)", True)}
    if x in LX:
        t, cast, upd = LX[x]
        if upd:
            O(f"{{ uint32_t ea = {ea_xu}; {d} = {cast}PPC_LOAD_{t}(ea); {a} = ea; }}")
        else:
            O(f"{d} = {cast}PPC_LOAD_{t}({ea_x});")
        return out
    SX = {151: ("U32", False), 183: ("U32", True), 215: ("U8", False), 247: ("U8", True),
          407: ("U16", False), 439: ("U16", True)}
    if x in SX:
        t, upd = SX[x]
        if upd:
            O(f"{{ uint32_t ea = {ea_xu}; PPC_STORE_{t}(ea, {d}); {a} = ea; }}")
        else:
            O(f"PPC_STORE_{t}({ea_x}, {d});")
        return out
    if x == 534: O(f"{d} = __builtin_bswap32(PPC_LOAD_U32({ea_x}));"); return out
    if x == 790: O(f"{d} = __builtin_bswap16(PPC_LOAD_U16({ea_x}));"); return out
    if x == 662: O(f"PPC_STORE_U32({ea_x}, __builtin_bswap32({d}));"); return out
    if x == 918: O(f"PPC_STORE_U16({ea_x}, __builtin_bswap16((uint16_t){d}));"); return out
    if x in (535, 567):
        ea = ea_xu if x == 567 else ea_x
        O(f"{{ uint32_t ea = {ea}; {F(rD)} = {P1(rD)} = (double)PPC_LOAD_F32(ea);" + (f" {a} = ea;" if x == 567 else "") + " }")
        return out
    if x in (599, 631):
        ea = ea_xu if x == 631 else ea_x
        O(f"{{ uint32_t ea = {ea}; ctx.f[{rD}].u = PPC_LOAD_U64(ea);" + (f" {a} = ea;" if x == 631 else "") + " }")
        return out
    if x in (663, 695):
        ea = ea_xu if x == 695 else ea_x
        O(f"{{ uint32_t ea = {ea}; PPC_STORE_F32(ea, (float){F(rD)});" + (f" {a} = ea;" if x == 695 else "") + " }")
        return out
    if x in (727, 759):
        ea = ea_xu if x == 759 else ea_x
        O(f"{{ uint32_t ea = {ea}; PPC_STORE_U64(ea, ctx.f[{rD}].u);" + (f" {a} = ea;" if x == 759 else "") + " }")
        return out
    if x == 983:
        O(f"PPC_STORE_U32({ea_x}, (uint32_t)ctx.f[{rD}].u);"); return out

    # registres spéciaux
    if x == 339 or x == 467 or x == 371:
        spr = ((w >> 16) & 0x1F) | (((w >> 11) & 0x1F) << 5)
        if x == 371:
            O(f"{d} = ppc_mftb(ctx, {spr});"); return out
        get = {1: "ppc_get_xer(ctx)", 8: "ctx.lr", 9: "ctx.ctr"}
        if x == 339:
            if spr in get:
                O(f"{d} = {get[spr]};")
            elif 912 <= spr <= 919:
                O(f"{d} = ctx.gqr[{spr - 912}];")
            else:
                O(f"{d} = ppc_mfspr(ctx, {spr});")
        else:
            if spr == 1:
                O(f"ppc_set_xer(ctx, {d});")
            elif spr == 8:
                O(f"ctx.lr = {d};")
            elif spr == 9:
                O(f"ctx.ctr = {d};")
            elif 912 <= spr <= 919:
                O(f"ctx.gqr[{spr - 912}] = {d};")
            else:
                O(f"ppc_mtspr(ctx, base, {spr}, {d});")
        return out
    if x == 19:
        O(f"{d} = ppc_get_cr(ctx);"); return out
    if x == 144:
        crm = (w >> 12) & 0xFF
        O(f"ppc_set_cr(ctx, {d}, {crm:#x}u);"); return out
    if x == 512:
        f = rD >> 2
        O(f"ctx.crb[{f*4}] = ctx.xer_so; ctx.crb[{f*4+1}] = ctx.xer_ov; ctx.crb[{f*4+2}] = ctx.xer_ca; ctx.crb[{f*4+3}] = 0; ctx.xer_so = ctx.xer_ov = ctx.xer_ca = 0;")
        return out
    if x == 83:
        O(f"{d} = ctx.msr;"); return out
    if x == 146:
        O(f"ctx.msr = {d};"); return out
    if x == 210:
        O(f"ctx.sr[{rA & 15}] = {d};"); return out
    if x == 595:
        O(f"{d} = ctx.sr[{rA & 15}];"); return out
    if x == 242:
        O(f"ctx.sr[{b} >> 28] = {d};"); return out
    if x == 659:
        O(f"{d} = ctx.sr[{b} >> 28];"); return out
    if x == 1014:
        O(f"memset(PPC_MEM(({ea_x}) & ~31u), 0, 32);"); return out
    if x in (54, 86, 246, 278, 470, 982, 598, 854, 306, 566):
        return out  # cache / sync : sans effet
    if x == 4:
        O(f"ppc_trap(ctx, 0x{pc:08X}u);"); return out
    if x == 20:
        O(f"{d} = PPC_LOAD_U32({ea_x}); ctx.reserve = {ea_x};"); return out
    if x == 150:
        O(f"PPC_STORE_U32({ea_x}, {d}); ctx.crb[0] = 0; ctx.crb[1] = 0; ctx.crb[2] = 1; ctx.crb[3] = ctx.xer_so;"); return out
    raise Unsupported(f"op31 xo{x}")


def emit_ps(w, pc, rD, rA, rB, rC, rc, xo10, xo5):
    out = []
    O = out.append
    a0, b0, c0 = F(rA), F(rB), F(rC)
    a1, b1, c1 = P1(rA), P1(rB), P1(rC)
    d0, d1 = F(rD), P1(rD)

    def two(e0, e1):
        O(f"{{ double t0 = {e0}, t1 = {e1}; {d0} = PPC_ROUND_SINGLE(t0); {d1} = PPC_ROUND_SINGLE(t1); }}")

    def raw(e0, e1):
        O(f"{{ double t0 = {e0}, t1 = {e1}; {d0} = t0; {d1} = t1; }}")

    x = xo10
    if x == 0 or x == 32:
        O(f"PPC_FCMP({rD >> 2}, {a0}, {b0});"); return out
    if x == 64 or x == 96:
        O(f"PPC_FCMP({rD >> 2}, {a1}, {b1});"); return out
    if x == 40: raw(f"-{b0}", f"-{b1}"); return out
    if x == 72: raw(b0, b1); return out
    if x == 136: raw(f"-fabs({b0})", f"-fabs({b1})"); return out
    if x == 264: raw(f"fabs({b0})", f"fabs({b1})"); return out
    if x == 528: raw(a0, b0); return out
    if x == 560: raw(a0, b1); return out
    if x == 592: raw(a1, b0); return out
    if x == 624: raw(a1, b1); return out
    if x == 1014:
        O(f"memset(PPC_MEM(({RA0(rA)} + {R(rB)}) & ~31u), 0, 32);"); return out

    x5 = xo5
    if x5 == 10: two(f"{a0} + {b1}", c1); return out
    if x5 == 11: two(c0, f"{a0} + {b1}"); return out
    if x5 == 12: two(f"{a0} * {c0}", f"{a1} * {c0}"); return out
    if x5 == 13: two(f"{a0} * {c1}", f"{a1} * {c1}"); return out
    if x5 == 14: two(f"{a0} * {c0} + {b0}", f"{a1} * {c0} + {b1}"); return out
    if x5 == 15: two(f"{a0} * {c1} + {b0}", f"{a1} * {c1} + {b1}"); return out
    if x5 == 18: two(f"{a0} / {b0}", f"{a1} / {b1}"); return out
    if x5 == 20: two(f"{a0} - {b0}", f"{a1} - {b1}"); return out
    if x5 == 21: two(f"{a0} + {b0}", f"{a1} + {b1}"); return out
    if x5 == 23: raw(f"({a0} >= 0.0) ? {c0} : {b0}", f"({a1} >= 0.0) ? {c1} : {b1}"); return out
    if x5 == 24: two(f"1.0 / {b0}", f"1.0 / {b1}"); return out
    if x5 == 25: two(f"{a0} * {c0}", f"{a1} * {c1}"); return out
    if x5 == 26: two(f"1.0 / sqrt({b0})", f"1.0 / sqrt({b1})"); return out
    if x5 == 28: two(f"{a0} * {c0} - {b0}", f"{a1} * {c1} - {b1}"); return out
    if x5 == 29: two(f"{a0} * {c0} + {b0}", f"{a1} * {c1} + {b1}"); return out
    if x5 == 30: two(f"-({a0} * {c0} - {b0})", f"-({a1} * {c1} - {b1})"); return out
    if x5 == 31: two(f"-({a0} * {c0} + {b0})", f"-({a1} * {c1} + {b1})"); return out

    x6 = (w >> 1) & 0x3F
    if x6 in (6, 7, 38, 39):
        i = (w >> 7) & 7
        W = (w >> 10) & 1
        upd = x6 in (38, 39)
        ea = f"({R(rA) if upd else RA0(rA)} + {R(rB)})"
        u = f" {R(rA)} = ea;" if upd else ""
        fnc = "ppc_psq_load" if x6 in (6, 38) else "ppc_psq_store"
        O(f"{{ uint32_t ea = {ea}; {fnc}(ctx, base, ea, {rD}, {W}, ctx.gqr[{i}]);{u} }}")
        return out
    raise Unsupported(f"op4 xo{x}")


# --------------------------------------------------------------------------
# Génération par fonction
# --------------------------------------------------------------------------
def func_containing(addr):
    import bisect
    i = bisect.bisect_right(func_addrs, addr) - 1
    if i >= 0:
        s = func_addrs[i]
        if s <= addr < s + funcs[s][1]:
            return s
    return None

class FnGen:
    def __init__(self, start, size):
        self.start, self.end = start, start + size
        self.labels = set()
        self.jt_targets = []
        self.problems = []

    def call(self, tgt):
        if tgt in funcs:
            return f"{ident[tgt]}(ctx, base);"
        self.problems.append(f"call to non-function 0x{tgt:08X}")
        return f"PPC_CALL_INDIRECT(0x{tgt:08X}u);"

    def jump(self, tgt):
        if self.start <= tgt < self.end and tgt != self.start:
            self.labels.add(tgt)
            return f"goto loc_{tgt:08X};"
        if tgt in funcs:
            return f"{{ {ident[tgt]}(ctx, base); return; }}"
        self.problems.append(f"jump to non-function 0x{tgt:08X}")
        return f"{{ PPC_CALL_INDIRECT(0x{tgt:08X}u); return; }}"

    def switch_ctr(self, pc):
        if not self.jt_targets:
            return "{ PPC_CALL_INDIRECT(ctx.ctr); return; }"
        cases = " ".join(f"case 0x{t:08X}u: goto loc_{t:08X};" for t in sorted(set(self.jt_targets)))
        return f"switch (ctx.ctr) {{ {cases} default: PPC_CALL_INDIRECT(ctx.ctr); return; }}"


import bisect as _bisect
_data_ptrs = sorted({struct.unpack_from(">I", dol, o + i)[0]
                     for a, s, o, is_text in sections if not is_text
                     for i in range(0, s - 3, 4)
                     if 0x80004000 <= struct.unpack_from(">I", dol, o + i)[0] < 0x80500000})

def data_code_ptrs_in(lo, hi):
    i = _bisect.bisect_left(_data_ptrs, lo)
    out = []
    while i < len(_data_ptrs) and _data_ptrs[i] < hi:
        if _data_ptrs[i] % 4 == 0:
            out.append(_data_ptrs[i])
        i += 1
    return out


def gen_function(start):
    name, size = funcs[start]
    fn = FnGen(start, size)
    words = [(pc, read32(pc)) for pc in range(start, start + size, 4)]

    # tables de saut : lis rX, hi / addi rY, rX, lo -> adresse d'une jumptable
    his = {}
    for pc, w in words:
        op = w >> 26
        if op == 15 and ((w >> 16) & 31) == 0:
            his[(w >> 21) & 31] = (w & 0xFFFF) << 16
        elif op == 14 and ((w >> 16) & 31) in his:
            addr = (his[(w >> 16) & 31] + sext16(w & 0xFFFF)) & 0xFFFFFFFF
            if addr in jumptables:
                for k in range(jumptables[addr] // 4):
                    t = read32(addr + 4 * k)
                    if start <= t < fn.end:
                        fn.jt_targets.append(t)
                        fn.labels.add(t)

    # bctr sans table identifiée : toute valeur des sections de données qui
    # pointe dans la fonction est une cible possible (tables de saut non
    # détectées, adressées via r13/r2…)
    if any((w >> 26) == 19 and ((w >> 1) & 0x3FF) == 528 and not (w & 1) for _, w in words):
        for t in data_code_ptrs_in(start, fn.end):
            if t != start:
                fn.jt_targets.append(t)
                fn.labels.add(t)

    # registres chargés avec 0xCC01xxxx (lis rX, 0xCC01) : leurs écritures
    # peuvent viser le write-gather pipe GX
    fn.wgp_regs = {(w >> 21) & 31 for _, w in words
                   if (w >> 26) == 15 and ((w >> 16) & 31) == 0 and (w & 0xFFFF) == 0xCC01}

    body = []
    for pc, w in words:
        try:
            lines = emit(w, pc, fn)
            stats["ok"] += 1
        except Unsupported as e:
            unsupported[str(e)] += 1
            lines = [f"ppc_unimplemented(ctx, 0x{pc:08X}u, \"{e} {w:08X}\");"]
        body.append((pc, w, lines))

    hle_name = hle.get(start)
    fname = ident[start] if not hle_name else f"__orig_{ident[start]}"
    out = [f"// 0x{start:08X} size 0x{size:X} {name}", f"PPC_FUNC({fname}) {{",
           f"\tPPC_ENTER(0x{start:08X}u);"]
    for pc, w, lines in body:
        if pc in fn.labels:
            out.append(f"loc_{pc:08X}:")
        out.append(f"\t// {pc:08X}: {w:08X}")
        if pc in hooks:
            out.append(f"\tppc_hook_{hooks[pc]}(ctx, base);")
        for l in lines:
            out.append("\t" + l)
    out.append("}")
    if fn.problems:
        for p in fn.problems:
            unsupported["problem: " + p.split(" 0x")[0]] += 1
    return "\n".join(out) + "\n"


# --------------------------------------------------------------------------
HEADER = '#include "ppc_context.h"\n#include "ppc_funcs.h"\n\n'
with open(os.path.join(out_dir, "ppc_funcs.h"), "w", encoding="utf-8") as h:
    h.write("#pragma once\n#include \"ppc_context.h\"\n\n")
    for a in func_addrs:
        h.write(f"PPC_FUNC({ident[a]});\n")
        if a in hle:
            h.write(f"PPC_FUNC(__orig_{ident[a]});\n")
    for n in sorted(set(hooks.values())):
        h.write(f"PPC_FUNC(ppc_hook_{n});\n")

PER_FILE = 1500 * 4  # ~instructions par fichier
file_idx, acc, buf = 0, 0, []
def flush():
    global file_idx, acc, buf
    if buf:
        with open(os.path.join(out_dir, f"ppc_funcs_{file_idx:03d}.cpp"), "w", encoding="utf-8") as f:
            f.write(HEADER + "".join(buf))
        file_idx += 1
    acc, buf = 0, []

for a in func_addrs:
    buf.append(gen_function(a) + "\n")
    acc += funcs[a][1] // 4
    if acc >= 6000:
        flush()
flush()

with open(os.path.join(out_dir, "ppc_func_table.cpp"), "w", encoding="utf-8") as f:
    f.write(HEADER + "const PPCFuncMapping g_ppc_funcs[] = {\n")
    for a in func_addrs:
        f.write(f"\t{{ 0x{a:08X}u, {ident[a]}, \"{ident[a][4:]}\" }},\n")
    f.write("\t{ 0, nullptr, nullptr }\n};\n")
    # identité et adresses propres à l'épisode (config/<ID>/game.txt)
    f.write(f"const char g_game_id[] = \"{os.path.basename(os.path.normpath(cfg_dir))}\";\n")
    f.write("const PPCGameAddr g_game_addrs[] = {\n")
    gpath = os.path.join(cfg_dir, "game.txt")
    if os.path.exists(gpath):
        for line in open(gpath, encoding="utf-8"):
            line = line.split("#")[0].strip()
            if line:
                n, a = line.split()[:2]
                f.write(f"\t{{ \"{n}\", 0x{int(a, 16):08X}u }},\n")
    f.write("\t{ nullptr, 0 }\n};\n")

print(f"fonctions: {len(func_addrs)}  fichiers: {file_idx}  instructions: {stats['ok']}")
print("non gérés / problèmes :")
for k, v in unsupported.most_common(40):
    print(f"  {v:6d}  {k}")
