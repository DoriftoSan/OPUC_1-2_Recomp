# Fait correspondre les fonctions de deux DOL proches (même moteur, autre épisode) :
#   xmatch.py <dol A> <symbols A> <dol B> <symbols B> <sortie.tsv>
# Signature d'une fonction = instructions dont les champs dépendants de l'édition des liens
# sont masqués (cibles de b/bl, immédiats des formes D liés aux adresses). Les signatures
# uniques des deux côtés donnent des ancres, puis les appels (bl) des paires identiques
# propagent la correspondance aux fonctions appelées. Sortie : adresseA adresseB nomA méthode
import re
import struct
import sys
from collections import defaultdict


def load_dol(path):
    d = open(path, 'rb').read()
    secs = []
    for i in range(18):
        off, addr, size = (struct.unpack_from('>I', d, o + i * 4)[0] for o in (0, 0x48, 0x90))
        if size: secs.append((addr, size, off))
    def read(a, n):
        for addr, size, off in secs:
            if addr <= a and a + n <= addr + size:
                return d[off + a - addr: off + a - addr + n]
        return None
    return read


def load_syms(path):
    fns = []
    for l in open(path, encoding='utf-8'):
        m = re.match(r'(\S+) = \.(?:text|init):0x([0-9A-F]+); // type:function size:0x([0-9A-F]+)', l)
        if m: fns.append((int(m.group(2), 16), int(m.group(3), 16), m.group(1)))
    return fns


DFORM_ADDR = {14, 15, 24, 25, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55}


def masked(ins):
    op = ins >> 26
    if op == 18: return ins & 0xFC000003           # b/bl : cible masquée
    if op in DFORM_ADDR:
        ra = (ins >> 16) & 31
        if op in (15, 24, 25) or ra in (0, 2, 13): return ins & 0xFFFF0000  # lis/ori/SDA
        if op == 14 and ra != 1: return ins & 0xFFFF0000                    # addi rX, rY, lo()
        if ra != 1 and op >= 32: return ins & 0xFFFF0000                    # charge/range via lo()
    return ins


def funcs(dol, syms):
    out = {}
    for a, n, name in syms:
        b = dol(a, n)
        if not b: continue
        ins = struct.unpack('>%dI' % (n // 4), b)
        calls = [(a + i * 4 + ((x & 0x3FFFFFC) - (0x4000000 if x & 0x2000000 else 0)))
                 for i, x in enumerate(ins) if x >> 26 == 18 and x & 1]
        out[a] = dict(name=name, sig=hash(tuple(masked(x) for x in ins)), raw=b, calls=calls, n=n)
    return out


def main():
    A = funcs(load_dol(sys.argv[1]), load_syms(sys.argv[2]))
    B = funcs(load_dol(sys.argv[3]), load_syms(sys.argv[4]))
    sa, sb = defaultdict(list), defaultdict(list)
    for a, f in A.items(): sa[f['sig']].append(a)
    for b, f in B.items(): sb[f['sig']].append(b)
    match, how = {}, {}
    for s, la in sa.items():
        lb = sb.get(s, [])
        if len(la) == 1 and len(lb) == 1:
            match[la[0]] = lb[0]; how[la[0]] = 'sig'
    used = set(match.values())
    # propagation par les appels, jusqu'au point fixe
    changed = True
    while changed:
        changed = False
        for a, b in list(match.items()):
            fa, fb = A[a], B[b]
            if fa['sig'] != fb['sig'] or len(fa['calls']) != len(fb['calls']): continue
            for ca, cb in zip(fa['calls'], fb['calls']):
                if ca in A and cb in B and ca not in match and cb not in used and A[ca]['sig'] == B[cb]['sig']:
                    match[ca] = cb; used.add(cb); how[ca] = 'call'; changed = True
    # dernier recours : même signature, même rang parmi les homonymes (ordre de link conservé)
    for s, la in sa.items():
        lb = [b for b in sb.get(s, []) if b not in used]
        la2 = [a for a in la if a not in match]
        if la2 and len(la2) == len(lb):
            for a, b in zip(sorted(la2), sorted(lb)):
                match[a] = b; used.add(b); how[a] = 'rank'
    with open(sys.argv[5], 'w', encoding='utf-8') as f:
        for a in sorted(match):
            f.write('%08X\t%08X\t%s\t%s\n' % (a, match[a], A[a]['name'], how[a]))
    na = sum(A[a]['n'] for a in match)
    print('%d/%d fonctions (%.0f %% du code) appariées : %d signature, %d appels, %d rang' % (
        len(match), len(A), 100 * na / sum(f['n'] for f in A.values()),
        sum(1 for h in how.values() if h == 'sig'), sum(1 for h in how.values() if h == 'call'),
        sum(1 for h in how.values() if h == 'rank')))


main()
