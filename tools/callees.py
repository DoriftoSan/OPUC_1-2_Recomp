"""Affiche l'arbre d'appels d'une fonction à partir du code généré.

Usage : python -I tools/callees.py gen <nom|0xADDR> [profondeur]
"""
import glob
import os
import re
import sys

gen, root = sys.argv[1], sys.argv[2]
depth = int(sys.argv[3]) if len(sys.argv) > 3 else 1

RE_HDR = re.compile(r"^// 0x([0-9A-F]{8}) size 0x[0-9A-F]+ (\S+)")
RE_CALL = re.compile(r"\b(ppc_\w+)\(ctx, base\)")
RE_IND = re.compile(r"PPC_CALL_INDIRECT\((ctx\.\w+|0x[0-9A-F]+u|t)\)")
calls, by_name, addr_of = {}, {}, {}
cur = None
for path in sorted(glob.glob(os.path.join(gen, "ppc_funcs_*.cpp"))):
    for line in open(path, encoding="utf-8"):
        m = RE_HDR.match(line)
        if m:
            cur = m.group(2)
            addr_of[cur] = m.group(1)
            calls[cur] = []
            continue
        if cur:
            for c in RE_CALL.findall(line):
                c = c[4:]
                if c not in calls[cur]:
                    calls[cur].append(c)
            if RE_IND.search(line) and "<indirect>" not in calls[cur]:
                calls[cur].append("<indirect>")

if root.startswith("0x"):
    root = next(n for n, a in addr_of.items() if a == root[2:].upper().zfill(8))

seen = set()
def walk(n, d, ind):
    print(f"{'  ' * ind}{n} {('@' + addr_of[n]) if n in addr_of else ''}")
    if d == 0 or n in seen or n not in calls:
        return
    seen.add(n)
    for c in calls[n]:
        walk(c, d - 1, ind + 1)

walk(root, depth, 0)
