# Calcule la frontière entre le runtime (opuc.exe, livré) et le code recompilé
# (game.dll, construit chez l'utilisateur) à partir des objets d'une
# construction monolithique, et écrit :
#   opuc_exports.def : ce que opuc.exe exporte pour game.dll
#   game.def         : ce que game.dll exporte pour opuc.exe
# Usage : python -I mkdefs.py <dossier objets gen> <dossier objets runtime> <sortie> <llvm-nm>
import os
import subprocess
import sys

gen_dir, rt_dir, out_dir, nm = sys.argv[1:5]


def objs(d):
    return [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.endswith(".obj")]


def symbols(files):
    defined, undefined = {}, set()
    for i in range(0, len(files), 50):
        out = subprocess.run([nm, *files[i:i + 50]], capture_output=True, text=True, check=True).stdout
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[0] == "U":
                undefined.add(parts[1])
            elif len(parts) == 3 and parts[1] in "TDBRtdbr":
                if parts[1].isupper():
                    defined[parts[2]] = parts[1]
    return defined, undefined


gen_def, gen_undef = symbols(objs(gen_dir))
rt_def, rt_undef = symbols(objs(rt_dir))

rt_exports = sorted(s for s in gen_undef if s in rt_def)
game_exports = sorted(s for s in rt_undef if s in gen_def)


def write_def(path, library, names, kinds):
    with open(path, "w", encoding="ascii") as f:
        f.write(f"LIBRARY {library}\nEXPORTS\n")
        for n in names:
            f.write(f"    {n}{' DATA' if kinds[n] in 'DBR' else ''}\n")


os.makedirs(out_dir, exist_ok=True)
write_def(os.path.join(out_dir, "opuc_exports.def"), "opuc.exe", rt_exports, rt_def)
write_def(os.path.join(out_dir, "game.def"), "game.dll", game_exports, gen_def)
print(f"opuc.exe -> game.dll : {len(rt_exports)} symboles ; game.dll -> opuc.exe : {len(game_exports)}")
