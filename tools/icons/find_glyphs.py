# Recherche des pastilles Wii dans les textures d'interface d'un épisode absentes du manifeste
# (outil de développement, rapide : pas de recherche exhaustive de motifs).
#
#   python -I find_glyphs.py <files> <manifest de référence> <files de référence> <manifest à compléter> <dossier planches>
#
# 1. candidats : composantes de pixels clairs (pastilles blanches des boutons Wii) de 14 à 40 px,
#    bien remplies ;
# 2. classement : comparaison avec les pastilles du manifeste de référence (même taille à ±3 px,
#    décalage ±2 px) ; retenu si l'écart moyen est faible ;
# 3. planche PNG par texture trouvée (rectangles) pour vérification, liste dans <dossier>/trouvees.txt.
# Les entrées ajoutées portent "auto": true ; le manifeste n'est écrit qu'avec --write.
import json, os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xbox_icons import decode, write_png  # noqa: E402
from port_manifest import scan, patch, diff  # noqa: E402

SIMPLE = ('A', 'B', 'C', 'Z', '1', '2', 'MINUS', 'PLUS', 'A_MENU')


def components(w, h, px):
    lit = bytearray(w * h)
    for i in range(w * h):
        o = i * 4
        if px[o + 3] > 200 and px[o] > 200 and px[o + 1] > 200 and px[o + 2] > 200:
            lit[i] = 1
    seen = bytearray(w * h)
    out = []
    for i in range(w * h):
        if not lit[i] or seen[i]:
            continue
        seen[i] = 1
        st = [i]
        n = 0
        x0 = x1 = i % w
        y0 = y1 = i // w
        while st:
            j = st.pop()
            n += 1
            x, y = j % w, j // w
            x0 = min(x0, x); x1 = max(x1, x); y0 = min(y0, y); y1 = max(y1, y)
            for k in ((j - 1) if x > 0 else -1, (j + 1) if x < w - 1 else -1, j - w if y > 0 else -1, j + w if y < h - 1 else -1):
                if k >= 0 and lit[k] and not seen[k]:
                    seen[k] = 1
                    st.append(k)
        bw, bh = x1 - x0 + 1, y1 - y0 + 1
        if 14 <= bw <= 40 and 14 <= bh <= 40 and n >= 0.4 * bw * bh and 0.5 <= bw / bh <= 1.6:
            out.append((x0, y0, bw, bh))
    return out


def main():
    args = [a for a in sys.argv[1:] if a != '--write']
    files, refman, reffiles, man, outdir = args
    write = '--write' in sys.argv
    ref = json.load(open(refman, encoding='utf-8'))
    m = json.load(open(man, encoding='utf-8'))
    tref = scan(reffiles, {a for t in ref['textures'].values() for a in t['archives']})
    lib = []
    seen = set()
    for k, e in ref['textures'].items():
        if k not in tref:
            continue
        fmt, w, h, data, _ = tref[k]
        px = decode(fmt, w, h, data)
        for g in e['glyphs']:
            btn, x, y, bw, bh = g[:5]
            if len(g) > 5 or btn not in SIMPLE:
                continue
            p = patch(px, w, x, y, bw, bh)
            sig = (btn, bw, bh, tuple(p[len(p) // 2]), tuple(p[0]))
            if sig not in seen:
                seen.add(sig)
                lib.append((btn, bw, bh, p))
    print('bibliothèque : %d pastilles' % len(lib))
    t = scan(files)
    tall = scan(reffiles)
    os.makedirs(outdir, exist_ok=True)
    found = []
    todo = [k for k, v in sorted(t.items()) if k not in m['textures'] and k not in tall
            and any(a.startswith(('Menu/', 'resource/')) for a in v[4])]
    print('textures à examiner : %d' % len(todo))
    for n, k in enumerate(todo):
        fmt, w, h, data, arcs = t[k]
        px = decode(fmt, w, h, data)
        glyphs = []
        for cx, cy, cw, ch in components(w, h, px):
            best = (1e9, None)
            for btn, bw, bh, p in lib:
                if abs(bw - cw) > 4 or abs(bh - ch) > 4:
                    continue
                bx0, by0 = cx + (cw - bw) // 2, cy + (ch - bh) // 2
                for dy in range(-2, 3):
                    for dx in range(-2, 3):
                        d = diff(px, w, h, bx0 + dx, by0 + dy, p, bw, bh, min(best[0], 30))
                        if d < best[0]:
                            best = (d, [btn, bx0 + dx, by0 + dy, bw, bh])
            if best[1] and best[0] <= 22:
                glyphs.append(best[1] + [round(best[0], 1)])
        if glyphs:
            found.append((k, arcs, glyphs))
            # planche : texture ×3 avec cadre rouge autour de chaque pastille
            s = 3
            W, H = w * s, h * s
            o = bytearray(W * H * 4)
            for Y in range(H):
                for X in range(W):
                    q = ((Y // s) * w + X // s) * 4
                    a = px[q + 3] / 255
                    o[(Y * W + X) * 4:(Y * W + X) * 4 + 4] = bytes(int(px[q + c] * a + 90 * (1 - a)) for c in range(3)) + b'\xff'
            for btn, x, y, bw, bh, _ in glyphs:
                for X in range(x * s, (x + bw) * s):
                    for Y in (y * s, (y + bh) * s - 1):
                        if 0 <= X < W and 0 <= Y < H: o[(Y * W + X) * 4:(Y * W + X) * 4 + 4] = b'\xff\x00\x00\xff'
                for Y in range(y * s, (y + bh) * s):
                    for X in (x * s, (x + bw) * s - 1):
                        if 0 <= X < W and 0 <= Y < H: o[(Y * W + X) * 4:(Y * W + X) * 4 + 4] = b'\xff\x00\x00\xff'
            write_png(os.path.join(outdir, k + '.png'), W, H, o)
    with open(os.path.join(outdir, 'trouvees.txt'), 'w', encoding='utf-8') as f:
        for k, arcs, gl in found:
            f.write('%s %s %s\n' % (k, arcs[0], json.dumps(gl)))
    print('textures avec pastilles : %d' % len(found))
    if write:
        for k, arcs, gl in found:
            m['textures'][k] = {'archives': sorted(arcs), 'glyphs': [g[:5] for g in gl], 'auto': True}
        m['textures'] = dict(sorted(m['textures'].items()))
        m['sizes'] = sorted({tuple(map(int, k.split('_')[1].split('x'))) for k in m['textures']})
        m['sizes'] = [list(s) for s in m['sizes']]
        open(man, 'w', encoding='utf-8').write(json.dumps(m, ensure_ascii=False, indent=1) + '\n')
        print('manifeste écrit')


if __name__ == '__main__':
    main()
