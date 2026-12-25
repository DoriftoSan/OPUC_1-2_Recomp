# Porte le manifeste des pastilles Wii d'un épisode vers un autre (outil de développement).
#
#   python -I port_manifest.py <files UC1> <manifest UC1> <files UC2> <sortie manifest UC2> [rapport]
#
# 1. textures identiques (même clé Aurora) : entrée recopiée, archives mises à jour ;
# 2. textures de même archive (même chemin) et même taille, mais contenu différent (texte modifié) :
#    chaque pastille est recherchée par comparaison de motif autour de sa position d'origine ;
#    décalage appliqué à la pastille et aux zones associées si la correspondance est bonne ;
# 3. autres textures UC2 : recherche des motifs de pastilles UC1 (bibliothèque) partout, pour les
#    tailles de texture déjà rencontrées dans UC1 (rapport seulement, à revoir à la main).
import json, os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xbox_icons import iter_alig, key_name, decode  # noqa: E402


def scan(files, only=None):
    """{clé: (fmt, l, h, données, [archives])} pour toutes les textures ALIG des .aar"""
    out = {}
    for dp, _, fs in os.walk(files):
        for f in fs:
            if not f.endswith('.aar'):
                continue
            p = os.path.join(dp, f)
            arc = os.path.relpath(p, files).replace(os.sep, '/')
            if only is not None and arc not in only:
                continue
            b = open(p, 'rb').read()
            for fmt, w, h, data in iter_alig(b):
                k = key_name(fmt, w, h, data)
                if k in out:
                    if arc not in out[k][4]:
                        out[k][4].append(arc)
                else:
                    out[k] = (fmt, w, h, data, [arc])
    return out


def patch(px, w, x, y, bw, bh):
    return [px[((y + j) * w + x + i) * 4:((y + j) * w + x + i) * 4 + 4] for j in range(bh) for i in range(bw)]


def diff(px, w, h, x, y, ref, bw, bh, limit):
    # écart moyen (RGBA) du motif ref placé en (x, y) ; arrêt anticipé au-delà de limit
    if x < 0 or y < 0 or x + bw > w or y + bh > h:
        return 1e9
    tot = 0
    n = bw * bh
    cap = limit * n * 4
    k = 0
    for j in range(bh):
        o = ((y + j) * w + x) * 4
        row = px[o:o + bw * 4]
        for i in range(bw):
            r = ref[k]
            k += 1
            q = i * 4
            tot += abs(row[q] - r[0]) + abs(row[q + 1] - r[1]) + abs(row[q + 2] - r[2]) + abs(row[q + 3] - r[3])
        if tot > cap:
            return 1e9
    return tot / (n * 4)


def best(px, w, h, ref, bw, bh, cx, cy, radius, limit):
    found = (1e9, 0, 0)
    for y in range(max(0, cy - radius), min(h - bh, cy + radius) + 1):
        for x in range(max(0, cx - radius), min(w - bw, cx + radius) + 1):
            d = diff(px, w, h, x, y, ref, bw, bh, min(limit, found[0]))
            if d < found[0]:
                found = (d, x, y)
    return found


def main():
    args = [a for a in sys.argv[1:] if a != '--search']
    search = '--search' in sys.argv  # étape 3 (lente, Python pur)
    files1, man1, files2, out, *rest = args
    report = rest[0] if rest else None
    m1 = json.load(open(man1, encoding='utf-8'))
    want = m1['textures']
    arcs1 = sorted({a for t in want.values() for a in t['archives']})
    t1 = scan(files1, set(arcs1))
    t2 = scan(files2)
    print('UC1 : %d textures du manifeste retrouvées / %d ; UC2 : %d textures' %
          (sum(k in t1 for k in want), len(want), len(t2)))

    res = {}
    log = []
    # 1. identiques
    for k, e in want.items():
        if k in t2:
            ne = dict(e)
            ne['archives'] = sorted(t2[k][4])
            res[k] = ne
    print('1. identiques : %d' % len(res))

    # 2. même archive + même taille
    by_arc2 = {}
    for k, (fmt, w, h, data, arcs) in t2.items():
        for a in arcs:
            by_arc2.setdefault((a, w, h, fmt), []).append(k)
    n2 = 0
    for k, e in want.items():
        if k in t2 or k not in t1:
            continue
        fmt, w, h, data, _ = t1[k]
        px1 = decode(fmt, w, h, data)
        cands = set()
        for a in e['archives']:
            cands.update(by_arc2.get((a, w, h, fmt), []))
        cands -= set(res)
        for k2 in sorted(cands):
            f2, w2, h2, d2, arcs2 = t2[k2]
            px2 = decode(f2, w2, h2, d2)
            glyphs = []
            ok = True
            for g in e['glyphs']:
                btn, x, y, bw, bh = g[:5]
                ref = patch(px1, w, x, y, bw, bh)
                d, nx, ny = best(px2, w2, h2, ref, bw, bh, x, y, 24, 40)
                if d > 12:
                    ok = False
                    log.append('2. %s -> %s : %s introuvable (écart %.1f)' % (k, k2, btn, d))
                    break
                dx, dy = nx - x, ny - y
                ng = [btn, nx, ny, bw, bh]
                if len(g) > 5:
                    ng += [g[5] + dx, g[6] + dy, g[7], g[8]]
                glyphs.append(ng)
            if ok:
                ne = {'archives': sorted(arcs2), 'glyphs': glyphs}
                if 'clean' in e:
                    # zones de nettoyage : même décalage que la première pastille
                    dx = glyphs[0][1] - e['glyphs'][0][1]
                    dy = glyphs[0][2] - e['glyphs'][0][2]
                    ne['clean'] = [[c[0] + dx, c[1] + dy, c[2], c[3]] for c in e['clean']]
                res[k2] = ne
                n2 += 1
                log.append('2. %s -> %s (%s)' % (k, k2, arcs2[0]))
    print('2. décalées (même archive, même taille) : %d' % n2)

    # 3. recherche des pastilles UC1 (partie centrale, sans le fond) dans les textures d'interface
    #    UC2 non couvertes (Menu/, resource/) ; trouvées -> ajoutées, à revoir sur les images
    lib = {}
    for k, e in (want.items() if search else ()):
        if k not in t1:
            continue
        fmt, w, h, data, _ = t1[k]
        px1 = decode(fmt, w, h, data)
        for g in e['glyphs']:
            btn, x, y, bw, bh = g[:5]
            if len(g) > 5 or btn not in ('A', 'B', 'C', 'Z', '1', 'MINUS', 'PLUS', 'A_MENU'):
                continue  # pictogrammes spéciaux : pas de recherche générique
            mx, my = max(2, bw // 5), max(2, bh // 5)
            iw, ih = bw - 2 * mx, bh - 2 * my
            ref = patch(px1, w, x + mx, y + my, iw, ih)
            sig = (btn, iw, ih, tuple(ref[len(ref) // 2]))
            if sig not in lib:
                lib[sig] = (btn, ref, iw, ih, mx, my, bw, bh)
    print('3. bibliothèque : %d motifs' % len(lib))
    n3 = 0
    for k, (fmt, w, h, data, arcs) in sorted(t2.items()):
        if not search or k in res or not any(a.startswith(('Menu/', 'resource/')) for a in arcs):
            continue
        if w * h > 256 * 256:
            continue
        px = decode(fmt, w, h, data)
        hits = []
        for btn, ref, iw, ih, mx, my, bw, bh in lib.values():
            c = ref[(ih // 2) * iw + iw // 2]
            for y in range(0, h - ih + 1):
                for x in range(0, w - iw + 1):
                    o = ((y + ih // 2) * w + x + iw // 2) * 4
                    if abs(px[o] - c[0]) + abs(px[o + 1] - c[1]) + abs(px[o + 2] - c[2]) + abs(px[o + 3] - c[3]) > 40:
                        continue
                    if any(abs(hx - (x - mx)) < bw // 2 and abs(hy - (y - my)) < bh // 2 for _, hx, hy, _, _, _ in hits):
                        continue
                    d = diff(px, w, h, x, y, ref, iw, ih, 10)
                    if d <= 10:
                        hits.append((btn, x - mx, y - my, bw, bh, d))
        if hits:
            gl = [[b, x, y, bw, bh] for b, x, y, bw, bh, _ in hits]
            res[k] = {'archives': sorted(arcs), 'glyphs': gl, 'auto': True}
            n3 += 1
            log.append('3. %s %s : %s' % (k, arcs[0], ', '.join('%s@%d,%d (%.1f)' % (b, x, y, d) for b, x, y, _, _, d in hits)))
    print('3. trouvées par recherche : %d' % n3)

    m2 = {'icons': m1['icons'], 'sizes': sorted({tuple(map(int, k.split('_')[1].split('x'))) for k in res}),
          'textures': dict(sorted(res.items()))}
    m2['sizes'] = [list(s) for s in m2['sizes']]
    open(out, 'w', encoding='utf-8').write(json.dumps(m2, ensure_ascii=False, indent=1) + '\n')

    # 3. pistes : textures UC2 non traitées dans les archives d'interface, même taille qu'une texture UC1
    sizes1 = {(t1[k][1], t1[k][2]) for k in want if k in t1}
    rest3 = [k for k, v in t2.items() if k not in res and (v[1], v[2]) in sizes1]
    log.append('3. %d textures UC2 non traitées de taille déjà vue' % len(rest3))
    for k in sorted(rest3):
        log.append('   %s %s' % (k, ' '.join(t2[k][4][:3])))
    if report:
        open(report, 'w', encoding='utf-8').write('\n'.join(log) + '\n')
    print('manifeste UC2 : %d textures, %d pastilles' % (len(res), sum(len(e['glyphs']) for e in res.values())))


if __name__ == '__main__':
    main()
