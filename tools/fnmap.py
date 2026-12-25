"""Cartographie des fonctions du main.dol à partir de l'asm produit par dtk.

Pour chaque fonction : taille, appels sortants, chaînes référencées,
usage des paired singles / GQR / registres spéciaux, et attribution d'un
fichier source quand une chaîne "*.cpp/*.c/*.h" est référencée.

Usage : python -I tools/fnmap.py build/ROUPAF/asm out_dir
"""
import csv
import glob
import json
import os
import re
import sys
from bisect import bisect_right
from collections import Counter, defaultdict

asm_dir, out_dir = sys.argv[1], sys.argv[2]
os.makedirs(out_dir, exist_ok=True)

RE_OBJ = re.compile(r"^# \.\w+:0x[0-9A-F]+ \| (0x[0-9A-F]+) \| size: (0x[0-9A-F]+)")
RE_FN = re.compile(r"^\.fn (\S+),")
RE_ENDFN = re.compile(r"^\.endfn")
RE_INS = re.compile(r"^/\* ([0-9A-F]{8}) [0-9A-F]{8}  (?:[0-9A-F]{2} ){4}\*/\t(\S+)\s*(.*)$")
RE_REF = re.compile(r"\b((?:lbl|fn|jumptable|@stringBase)_?([0-9A-F]{8})?[\w@]*?)(\+0x[0-9A-F]+)?@(?:ha|l|h|sda21|sda2)")
RE_BL = re.compile(r"^(\S+)")
SIZES = {".byte": 1, ".2byte": 2, ".4byte": 4, ".float": 4, ".double": 8}

strings = {}  # addr -> str
fns = []      # dict par fonction
sym_addr = {}

for path in sorted(glob.glob(os.path.join(asm_dir, "*.s"))):
    cur_addr = None
    fn = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = RE_OBJ.match(line)
            if m:
                cur_addr = int(m.group(1), 16)
                cur_size = int(m.group(2), 16)
                continue
            if line.startswith(".obj ") or line.startswith(".fn "):
                name = line.split()[1].rstrip(",")
                if cur_addr is not None:
                    sym_addr[name] = cur_addr
            m = RE_FN.match(line)
            if m:
                fn = {"name": m.group(1), "addr": cur_addr, "size": cur_size,
                      "file": os.path.basename(path), "calls": set(), "refs": [],
                      "ops": Counter()}
                continue
            if fn is not None:
                if RE_ENDFN.match(line):
                    fns.append(fn)
                    fn = None
                    continue
                m = RE_INS.match(line)
                if m:
                    op, args = m.group(2), m.group(3)
                    fn["ops"][op] += 1
                    if op in ("bl", "b") and not args.startswith(".L"):
                        fn["calls"].add(RE_BL.match(args).group(1))
                    for r in RE_REF.finditer(args):
                        fn["refs"].append((r.group(1), r.group(3)))
                continue
            # données : suivre l'adresse courante pour situer les chaînes
            s = line.strip()
            if cur_addr is None:
                continue
            if s.startswith(".string "):
                txt = s[len(".string "):]
                try:
                    val = json.loads(txt)
                except Exception:
                    val = txt.strip('"')
                strings[cur_addr] = val
                cur_addr += len(val.encode("latin-1", "replace")) + 1
            else:
                d = s.split(" ", 1)[0]
                if d in SIZES:
                    n = len(s.split(" ", 1)[1].split(",")) if " " in s else 1
                    cur_addr += SIZES[d] * n
                elif d == ".skip":
                    cur_addr += int(s.split()[1], 0)

str_addrs = sorted(strings)

def string_at(addr):
    i = bisect_right(str_addrs, addr) - 1
    if i < 0:
        return None
    a = str_addrs[i]
    v = strings[a]
    if a <= addr <= a + len(v):
        return v[addr - a:]
    return None

SRC = re.compile(r"([\w@\-]+\.(?:cpp|c|h|hpp))$")
PS_OPS = ("ps_", "psq_")
rows = []
for fn in fns:
    strs = []
    for name, off in fn["refs"]:
        a = sym_addr.get(name)
        if a is None:
            m = re.search(r"([0-9A-F]{8})", name)
            if not m:
                continue
            a = int(m.group(1), 16)
        if off:
            a += int(off[1:], 16)
        v = string_at(a)
        if v is not None:
            strs.append(v)
    srcs = sorted({SRC.search(s).group(1) for s in strs if SRC.search(s)})
    ops = fn["ops"]
    rows.append({
        "addr": f"0x{fn['addr']:08X}", "name": fn["name"], "size": fn["size"],
        "src": ";".join(srcs),
        "ps": sum(v for k, v in ops.items() if k.startswith(PS_OPS)),
        "gqr": sum(v for k, v in ops.items() if k in ("mtspr", "mfspr")),
        "msr": ops.get("mtmsr", 0) + ops.get("mfmsr", 0),
        "ncalls": len(fn["calls"]),
        "strings": " | ".join(sorted(set(strs)))[:300],
    })

rows.sort(key=lambda r: int(r["addr"], 16))
with open(os.path.join(out_dir, "functions.csv"), "w", newline="", encoding="utf-8") as f:
    w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
    w.writeheader()
    w.writerows(rows)

# Regions : propager le fichier source attribué aux voisins non attribués
regions = []
last = None
for r in rows:
    src = r["src"].split(";")[0] if r["src"] else None
    # ignorer les .h (inlines) pour délimiter les objets
    if src and src.endswith((".h", ".hpp")) and last:
        src = None
    if src and src != (regions[-1]["src"] if regions else None):
        regions.append({"src": src, "start": r["addr"], "end": r["addr"], "nfn": 0})
        last = src
    if regions:
        regions[-1]["end"] = r["addr"]
        regions[-1]["nfn"] += 1

with open(os.path.join(out_dir, "regions.txt"), "w", encoding="utf-8") as f:
    for g in regions:
        f.write(f"{g['start']}..{g['end']}  {g['nfn']:5d}  {g['src']}\n")

tot = Counter()
for r in rows:
    tot["fn"] += 1
    tot["bytes"] += r["size"]
    tot["ps_fn"] += r["ps"] > 0
    tot["ps_ins"] += r["ps"]
    tot["spr_fn"] += r["gqr"] > 0
    tot["attributed"] += bool(r["src"])
print(dict(tot))
print("strings:", len(strings), "regions:", len(regions))
