# Porte la configuration d'un épisode vers l'autre à partir des correspondances de
# tools/xmatch.py :
#   portcfg.py <cfg A> <cfg B> <match.tsv>
# - hle.txt / hooks.txt : adresse = même décalage dans la fonction appariée (instruction vérifiée)
# - game.txt (adresses de données utilisées par le runtime) : retrouvées dans le code apparié
#   (paires lis/addi, accès SDA r2/r13) ; vote sur toutes les références.
#   Lignes « nom 0xADDR [fonction] » : avec « fonction », l'adresse est celle d'une fonction.
import os
import re
import struct
import sys
from collections import Counter, defaultdict



def load_dol(path):
    d = open(path, 'rb').read()
    secs = []
    for i in range(18):
        off, addr, size = (struct.unpack_from('>I', d, o + i * 4)[0] for o in (0, 0x48, 0x90))
        if size: secs.append((addr, size, off))
    def r32(a):
        for addr, size, off in secs:
            if addr <= a < addr + size:
                return struct.unpack_from('>I', d, off + a - addr)[0]
        return None
    return r32


def load_syms(path):
    fns = []
    for l in open(path, encoding='utf-8'):
        m = re.match(r'(\S+) = \.(?:text|init):0x([0-9A-F]+); // type:function size:0x([0-9A-F]+)', l)
        if m: fns.append((int(m.group(2), 16), int(m.group(3), 16), m.group(1)))
    return sorted(fns)


def sda_bases(r32, syms):
    a = next(x for x in syms if x[2] == '__init_registers')[0]
    regs = {}
    for i in range(0, 0x90, 4):
        ins = r32(a + i)
        op, rd, ra, imm = ins >> 26, (ins >> 21) & 31, (ins >> 16) & 31, ins & 0xFFFF
        if op == 15 and ra == 0: regs[rd] = imm << 16
        elif op == 24 and rd in regs: regs[(ins >> 16) & 31] = regs[(ins >> 21) & 31] | imm  # ori rA,rS,imm
        elif op == 14 and ra == 0: regs[rd] = imm - (0x10000 if imm & 0x8000 else 0)
        elif op == 14 and ra in regs: regs[rd] = regs[ra] + imm - (0x10000 if imm & 0x8000 else 0)
    return regs[2] & 0xFFFFFFFF, regs[13] & 0xFFFFFFFF


def refs(r32, start, size, r2, r13):
    """(index d'instruction, adresse absolue) pour chaque référence reconstituée."""
    out, hi = [], {}
    for i in range(size // 4):
        ins = r32(start + i * 4)
        op, rd, ra, imm = ins >> 26, (ins >> 21) & 31, (ins >> 16) & 31, ins & 0xFFFF
        simm = imm - (0x10000 if imm & 0x8000 else 0)
        base = None
        if ra == 13: base = r13
        elif ra == 2: base = r2
        elif ra in hi: base = hi[ra]
        if op == 15 and ra == 0:  # lis
            hi[rd] = imm << 16
            continue
        if op in (14, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55) and ra != 0 and base is not None:
            out.append((i, (base + simm) & 0xFFFFFFFF))
        if op == 24 and ((ins >> 21) & 31) in hi:  # ori rA, rS, lo
            out.append((i, hi[(ins >> 21) & 31] | imm))
        # registre destination écrasé
        if op in (14, 15, 32, 33, 34, 35, 40, 41, 42, 43) or op == 31:
            hi.pop(rd, None)
    return out


def main():
    cfg_a, cfg_b, match_path = sys.argv[1:4]
    def cfg(d):
        y = open(os.path.join(d, 'config.yml'), encoding='utf-8').read()
        dol = re.search(r'object: (\S+)', y).group(1)
        return load_dol(dol), load_syms(os.path.join(d, 'symbols.txt'))
    (ra32, sa), (rb32, sb) = cfg(cfg_a), cfg(cfg_b)
    match = {}
    for l in open(match_path, encoding='utf-8'):
        a, b = l.split('\t')[:2]
        match[int(a, 16)] = int(b, 16)
    size_a = {a: n for a, n, _ in sa}
    size_b = {a: n for a, n, _ in sb}
    starts_a = sorted(size_a)

    def containing(a):
        import bisect
        i = bisect.bisect_right(starts_a, a) - 1
        return starts_a[i] if i >= 0 and a < starts_a[i] + size_a[starts_a[i]] else None

    def port_code(a):
        f = containing(a)
        if f is None or f not in match: return None
        b = match[f] + (a - f)
        if ra32(a) is None or rb32(b) is None: return None
        ia, ib = ra32(a), rb32(b)
        if ia >> 26 != ib >> 26: return None  # même opcode exigé
        return b

    bad = 0
    for name in ('hle.txt', 'hooks.txt'):
        src = os.path.join(cfg_a, name)
        if not os.path.exists(src): continue
        lines = []
        for l in open(src, encoding='utf-8'):
            m = re.match(r'0x([0-9A-Fa-f]{8})(\s.*)', l)
            if not m:
                lines.append(l.rstrip('\n')); continue
            b = port_code(int(m.group(1), 16))
            if b is None:
                print('⚠ %s : %s introuvable' % (name, l.strip())); bad += 1
                lines.append('# INTROUVABLE ' + l.rstrip('\n')); continue
            lines.append('0x%08X%s' % (b, m.group(2).rstrip('\n')))
        open(os.path.join(cfg_b, name), 'w', encoding='utf-8').write('\n'.join(lines) + '\n')

    # adresses de données
    src = os.path.join(cfg_a, 'game.txt')
    if os.path.exists(src):
        r2a, r13a = sda_bases(ra32, sa)
        r2b, r13b = sda_bases(rb32, sb)
        votes = defaultdict(Counter)
        want = {}
        lines = []
        entries = []
        for l in open(src, encoding='utf-8'):
            m = re.match(r'(\w+)\s+0x([0-9A-Fa-f]{8})(\s+fonction)?', l)
            entries.append((l, m))
            if m and not m.group(3): want[int(m.group(2), 16)] = m.group(1)
        # référence exacte, ou base + décalage si l'adresse est un champ d'un objet
        for fa, fb in match.items():
            if size_a.get(fa) != size_b.get(fb): continue
            ra_ = dict(refs(ra32, fa, size_a[fa], r2a, r13a))
            rb_ = dict(refs(rb32, fb, size_b[fb], r2b, r13b))
            for i, x in ra_.items():
                if i in rb_:
                    for w in want:
                        d = w - x
                        if 0 <= d < 0x400: votes[w][(rb_[i] + d) & 0xFFFFFFFF, d == 0] += 1
        for l, m in entries:
            if not m:
                lines.append(l.rstrip('\n')); continue
            a = int(m.group(2), 16)
            if m.group(3):
                b = match.get(a)
                note = ''
            else:
                exact = Counter({k[0]: v for k, v in votes[a].items() if k[1]})
                c = exact or Counter({k[0]: v for k, v in votes[a].items()})
                b, n = c.most_common(1)[0] if c else (None, 0)
                note = '  # %d réf.%s' % (n, '' if exact else ' (par base + décalage)')
                if c and len(c) > 1: note += ', autres : ' + ' '.join('%08X×%d' % kv for kv in c.most_common(4)[1:])
            if b is None:
                print('⚠ game.txt : %s introuvable' % m.group(1)); bad += 1
                lines.append('# INTROUVABLE ' + l.rstrip('\n')); continue
            lines.append('%s 0x%08X%s%s' % (m.group(1), b, m.group(3) or '', note))
        open(os.path.join(cfg_b, 'game.txt'), 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    print('%d éléments non portés' % bad)


main()
