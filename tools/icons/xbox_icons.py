# Icônes de manette Xbox, PlayStation et Switch à la place des pastilles de boutons Wii.
#
#   python -I xbox_icons.py <files du disque> <icônes Kenney> <manifest.json> <sortie textures> [styles]
#
# Sortie : <sortie>/xbox, <sortie>/playstation, <sortie>/switch (styles : liste séparée par des virgules).
#
# Les pastilles Wii (Ⓐ, Ⓑ, Ⓒ, Ⓩ, ①, ⊖, ⊕) sont incrustées dans les textures d'interface du jeu
# (textures ALIG des archives .aar). manifest.json liste, pour chaque texture concernée, sa clé
# Aurora (tex1_<l>x<h>_<xxh64>_<fmt>), les archives qui la contiennent et la position de chaque
# pastille. Le script relit ces textures sur le disque de l'utilisateur, efface les pastilles, y
# dessine l'icône Xbox correspondante (Kenney « Input Prompts », CC0) et écrit
# <sortie>/tex1_….png, que le portage charge à la place de la texture d'origine (Aurora,
# texture_replacement). Aucune donnée du jeu n'est livrée : tout est produit depuis le disque.
# Python 3 seul (zlib, struct, json), pour tourner avec le Python minimal du launcher.
import json, os, struct, sys, zlib

# ---- XXH64 (clé de texture d'Aurora : XXH64 du niveau 0, graine 0) ------------------------------
M64 = (1 << 64) - 1
P1, P2, P3, P4, P5 = (11400714785074694791, 14029467366897019727, 1609587929392839161,
                      9650029242287828579, 2870177450012600261)

def _rotl(x, r): return ((x << r) | (x >> (64 - r))) & M64
def _round(acc, v): return (_rotl((acc + v * P2) & M64, 31) * P1) & M64
def _merge(acc, v): return ((acc ^ _round(0, v)) * P1 + P4) & M64

def xxh64(b, seed=0):
    n = len(b); i = 0
    if n >= 32:
        v1 = (seed + P1 + P2) & M64; v2 = (seed + P2) & M64; v3 = seed; v4 = (seed - P1) & M64
        while i <= n - 32:
            a, bb, c, d = struct.unpack_from('<4Q', b, i)
            v1 = _round(v1, a); v2 = _round(v2, bb); v3 = _round(v3, c); v4 = _round(v4, d)
            i += 32
        h = (_rotl(v1, 1) + _rotl(v2, 7) + _rotl(v3, 12) + _rotl(v4, 18)) & M64
        for v in (v1, v2, v3, v4): h = _merge(h, v)
    else:
        h = (seed + P5) & M64
    h = (h + n) & M64
    while i + 8 <= n:
        k = _round(0, struct.unpack_from('<Q', b, i)[0])
        h = ((_rotl(h ^ k, 27) * P1) + P4) & M64; i += 8
    if i + 4 <= n:
        h = ((_rotl(h ^ ((struct.unpack_from('<I', b, i)[0] * P1) & M64), 23) * P2) + P3) & M64; i += 4
    while i < n:
        h = (_rotl(h ^ ((b[i] * P5) & M64), 11) * P1) & M64; i += 1
    h ^= h >> 33; h = (h * P2) & M64; h ^= h >> 29; h = (h * P3) & M64; h ^= h >> 32
    return h

# ---- textures ALIG ------------------------------------------------------------------------------
GX_FMT = {b'GACC': 14, b'GCCP': 14, b'GC32': 6}  # CMPR, RGBA8

def iter_alig_planes(b):
    # GACC : deux images CMPR à la suite, la couleur puis la transparence (niveaux de gris, que le jeu
    # lit comme alpha dans un second étage de texture) ; les autres formats n'ont qu'une image
    i = b.find(b'ALIG')
    while i >= 0:
        code = b[i + 8:i + 12]
        if code in GX_FMT:
            w, h = struct.unpack_from('<HH', b, i + 0x10)
            off = struct.unpack_from('<I', b, i + 0x1C)[0]
            size = struct.unpack_from('>I', b, i + 0x20)[0]
            alpha = b[i + off + size:i + off + 2 * size] if code == b'GACC' else None
            yield GX_FMT[code], w, h, b[i + off:i + off + size], alpha
        i = b.find(b'ALIG', i + 4)

def iter_alig(b):
    for fmt, w, h, data, _ in iter_alig_planes(b):
        yield fmt, w, h, data

def base_size(fmt, w, h):
    if fmt == 14: return ((w + 7) // 8) * ((h + 7) // 8) * 32
    return ((w + 3) // 4) * ((h + 3) // 4) * 64

def key_name(fmt, w, h, data):
    return 'tex1_%dx%d_%016x_%d' % (w, h, xxh64(data[:base_size(fmt, w, h)]), fmt)

def _565(c):
    return ((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31

def decode(fmt, w, h, d):
    out = bytearray(w * h * 4)
    o = 0
    if fmt == 14:
        for ty in range(0, h, 8):
            for tx in range(0, w, 8):
                for sb in range(4):
                    bx, by = tx + (sb & 1) * 4, ty + (sb >> 1) * 4
                    c0, c1, idx = struct.unpack_from('>HHI', d, o); o += 8
                    r0, g0, b0 = _565(c0); r1, g1, b1 = _565(c1)
                    if c0 > c1:
                        pal = [(r0, g0, b0, 255), (r1, g1, b1, 255),
                               ((2 * r0 + r1) // 3, (2 * g0 + g1) // 3, (2 * b0 + b1) // 3, 255),
                               ((r0 + 2 * r1) // 3, (g0 + 2 * g1) // 3, (b0 + 2 * b1) // 3, 255)]
                    else:
                        pal = [(r0, g0, b0, 255), (r1, g1, b1, 255),
                               ((r0 + r1) // 2, (g0 + g1) // 2, (b0 + b1) // 2, 255), (0, 0, 0, 0)]
                    for py in range(4):
                        y = by + py
                        if y >= h: continue
                        for px in range(4):
                            x = bx + px
                            if x < w:
                                sel = (idx >> (30 - 2 * (py * 4 + px))) & 3
                                out[(y * w + x) * 4:(y * w + x) * 4 + 4] = bytes(pal[sel])
    else:
        for ty in range(0, h, 4):
            for tx in range(0, w, 4):
                for p in range(16):
                    x, y = tx + p % 4, ty + p // 4
                    if x < w and y < h:
                        out[(y * w + x) * 4:(y * w + x) * 4 + 4] = bytes(
                            (d[o + 2 * p + 1], d[o + 32 + 2 * p], d[o + 32 + 2 * p + 1], d[o + 2 * p]))
                o += 64
    return out

# ---- PNG ----------------------------------------------------------------------------------------
def read_png(path):
    b = open(path, 'rb').read()
    assert b[:8] == b'\x89PNG\r\n\x1a\n', path
    i = 8; idat = b''; plte = trns = None
    while i < len(b):
        n, t = struct.unpack_from('>I4s', b, i)
        c = b[i + 8:i + 8 + n]; i += 12 + n
        if t == b'IHDR': w, h, depth, ctype = struct.unpack_from('>IIBB', c)
        elif t == b'PLTE': plte = c
        elif t == b'tRNS': trns = c
        elif t == b'IDAT': idat += c
    assert depth == 8 and ctype in (2, 3, 6), (path, depth, ctype)
    bpp = {2: 3, 3: 1, 6: 4}[ctype]
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows = []; prev = bytearray(stride); o = 0
    for y in range(h):
        f = raw[o]; line = bytearray(raw[o + 1:o + 1 + stride]); o += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            up = prev[x]; c = prev[x - bpp] if x >= bpp else 0
            if f == 1: line[x] = (line[x] + a) & 255
            elif f == 2: line[x] = (line[x] + up) & 255
            elif f == 3: line[x] = (line[x] + (a + up) // 2) & 255
            elif f == 4:
                p = a + up - c; pa, pb, pc = abs(p - a), abs(p - up), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else up if pb <= pc else c)) & 255
        rows.append(line); prev = line
    out = bytearray(w * h * 4)
    for y, line in enumerate(rows):
        for x in range(w):
            if ctype == 6: px = line[x * 4:x * 4 + 4]
            elif ctype == 2: px = bytes(line[x * 3:x * 3 + 3]) + b'\xff'
            else:
                k = line[x]
                px = bytes(plte[k * 3:k * 3 + 3]) + bytes((trns[k] if trns and k < len(trns) else 255,))
            out[(y * w + x) * 4:(y * w + x) * 4 + 4] = px
    return w, h, out

def write_png(path, w, h, rgba):
    raw = b''.join(b'\x00' + bytes(rgba[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))

# ---- dessin -------------------------------------------------------------------------------------
def upscale(w, h, px, s):
    # bilinéaire, alpha prémultiplié (pas de franges sombres autour des zones transparentes)
    W, H = w * s, h * s
    out = bytearray(W * H * 4)
    for Y in range(H):
        fy = (Y + 0.5) / s - 0.5; y0 = max(0, min(h - 1, int(fy // 1))); y1 = min(h - 1, y0 + 1)
        ty = min(1.0, max(0.0, fy - y0))
        for X in range(W):
            fx = (X + 0.5) / s - 0.5; x0 = max(0, min(w - 1, int(fx // 1))); x1 = min(w - 1, x0 + 1)
            tx = min(1.0, max(0.0, fx - x0))
            acc = [0.0, 0.0, 0.0, 0.0]
            for (xx, yy, wt) in ((x0, y0, (1 - tx) * (1 - ty)), (x1, y0, tx * (1 - ty)),
                                 (x0, y1, (1 - tx) * ty), (x1, y1, tx * ty)):
                p = (yy * w + xx) * 4; a = px[p + 3] * wt
                acc[0] += px[p] * a; acc[1] += px[p + 1] * a; acc[2] += px[p + 2] * a; acc[3] += a
            o = (Y * W + X) * 4
            if acc[3] > 0:
                out[o:o + 4] = bytes((min(255, int(acc[0] / acc[3] + 0.5)), min(255, int(acc[1] / acc[3] + 0.5)),
                                      min(255, int(acc[2] / acc[3] + 0.5)), min(255, int(acc[3] + 0.5))))
    return W, H, out

def fill_holes(w, h, px, color):
    # les symboles des icônes Kenney sont découpés (transparents) : on les remplit d'une couleur
    # pleine, sinon le fond de la texture du jeu apparaîtrait à travers la lettre
    outside = bytearray(w * h)
    stack = [i for i in range(w * h) if (i % w in (0, w - 1) or i // w in (0, h - 1)) and px[i * 4 + 3] < 128]
    for i in stack: outside[i] = 1
    while stack:
        i = stack.pop(); x, y = i % w, i // w
        for n in ((i - 1) if x > 0 else -1, (i + 1) if x < w - 1 else -1, i - w if y > 0 else -1, i + w if y < h - 1 else -1):
            if n >= 0 and not outside[n] and px[n * 4 + 3] < 128:
                outside[n] = 1; stack.append(n)
    for i in range(w * h):
        if outside[i]: continue
        a = px[i * 4 + 3] / 255
        for c in range(3):
            px[i * 4 + c] = int(px[i * 4 + c] * a + color[c] * (1 - a) + 0.5)
        px[i * 4 + 3] = 255

def content_box(w, h, px):
    xs = [i % w for i in range(w * h) if px[i * 4 + 3] > 8]
    ys = [i // w for i in range(w * h) if px[i * 4 + 3] > 8]
    return min(xs), min(ys), max(xs) - min(xs) + 1, max(ys) - min(ys) + 1

def draw_icon(W, H, dst, icon, rx, ry, rw, rh):
    # icône (contenu recadré) réduite par moyenne de zone dans le rectangle (rx, ry, rw, rh), « over »
    iw, ih, ipx, (cx, cy, cw, ch) = icon
    for Y in range(max(0, int(ry)), min(H, int(ry + rh + 1))):
        for X in range(max(0, int(rx)), min(W, int(rx + rw + 1))):
            # couverture du pixel de sortie dans l'icône
            u0 = (X - rx) / rw * cw; u1 = (X + 1 - rx) / rw * cw
            v0 = (Y - ry) / rh * ch; v1 = (Y + 1 - ry) / rh * ch
            u0, u1 = max(0.0, u0), min(float(cw), u1); v0, v1 = max(0.0, v0), min(float(ch), v1)
            if u1 <= u0 or v1 <= v0: continue
            acc = [0.0, 0.0, 0.0, 0.0]; area = 0.0
            for v in range(int(v0), int(min(ch - 1, v1 - 1e-6)) + 1):
                wy = min(v1, v + 1) - max(v0, v)
                for u in range(int(u0), int(min(cw - 1, u1 - 1e-6)) + 1):
                    wt = (min(u1, u + 1) - max(u0, u)) * wy
                    p = ((cy + v) * iw + cx + u) * 4; a = ipx[p + 3] * wt
                    acc[0] += ipx[p] * a; acc[1] += ipx[p + 1] * a; acc[2] += ipx[p + 2] * a; acc[3] += a
                    area += wt
            # bord partiellement couvert : la couverture compte dans l'alpha
            cover = (u1 - u0) * (v1 - v0) / ((cw / rw) * (ch / rh))
            sa = acc[3] / area / 255 * min(1.0, cover) if area else 0
            if sa <= 0: continue
            sr, sg, sb = acc[0] / acc[3], acc[1] / acc[3], acc[2] / acc[3]
            o = (Y * W + X) * 4
            da = dst[o + 3] / 255; oa = sa + da * (1 - sa)
            for c, s in enumerate((sr, sg, sb)):
                dst[o + c] = min(255, int((s * sa + dst[o + c] * da * (1 - sa)) / oa + 0.5))
            dst[o + 3] = min(255, int(oa * 255 + 0.5))

def erase(w, h, px, x, y, bw, bh):
    # efface la pastille et son contour sombre (boîte + 3 px) avec la couleur médiane du fond,
    # prise 4 px autour de la boîte (au-delà du contour)
    ring = []
    for d in (4, 5):
        for xx in range(x - d, x + bw + d):
            for yy in (y - d, y + bh - 1 + d):
                if 0 <= xx < w and 0 <= yy < h: ring.append((yy * w + xx) * 4)
        for yy in range(y - d + 1, y + bh - 1 + d):
            for xx in (x - d, x + bw - 1 + d):
                if 0 <= xx < w and 0 <= yy < h: ring.append((yy * w + xx) * 4)
    # pastille occupant toute la texture : pas de fond autour, on la rend transparente
    col = bytes(sorted(px[p + c] for p in ring)[len(ring) // 2] for c in range(4)) if ring else bytes(4)
    for yy in range(max(0, y - 3), min(h, y + bh + 3)):
        for xx in range(max(0, x - 3), min(w, x + bw + 3)):
            px[(yy * w + xx) * 4:(yy * w + xx) * 4 + 4] = col

def clean(w, h, px, x, y, bw, bh, col):
    # zone autour d'un ancien pictogramme : tout ce qui n'est pas du texte (pixels clairs et leur
    # contour sombre, à 2 px près) prend la couleur du fond
    def light(xx, yy):
        p = (yy * w + xx) * 4
        return px[p + 3] > 100 and px[p] > 190 and px[p + 1] > 190 and px[p + 2] > 190
    lit = {(xx, yy) for yy in range(max(0, y - 2), min(h, y + bh + 2)) for xx in range(max(0, x - 2), min(w, x + bw + 2))
           if light(xx, yy)}
    # garde seulement le texte : composantes claires qui débordent sous la zone
    keep = set()
    for (xx, yy) in lit:
        if yy >= y + bh - 1: keep.add((xx, yy))
    grow = list(keep)
    while grow:
        xx, yy = grow.pop()
        for n in ((xx - 1, yy), (xx + 1, yy), (xx, yy - 1), (xx, yy + 1)):
            if n in lit and n not in keep: keep.add(n); grow.append(n)
    for yy in range(max(0, y), min(h, y + bh)):
        for xx in range(max(0, x), min(w, x + bw)):
            if any((xx + dx, yy + dy) in keep for dx in (-2, -1, 0, 1, 2) for dy in (-2, -1, 0, 1, 2)):
                continue
            px[(yy * w + xx) * 4:(yy * w + xx) * 4 + 4] = col

def bg_color(w, h, px, x, y, bw, bh):
    # couleur de fond du panneau : médiane des pixels opaques de la zone et de son voisinage qui ne
    # sont ni clairs (texte, icône) ni sombres (contours)
    pts = []
    for yy in range(max(0, y - 8), min(h, y + bh + 8)):
        for xx in range(max(0, x - 8), min(w, x + bw + 8)):
            p = (yy * w + xx) * 4
            r, g, b, a = px[p:p + 4]
            if a > 200 and 60 < max(r, g, b) < 190 and max(r, g, b) - min(r, g, b) > 60:
                pts.append(p)
    if not pts: return bytes(4)
    return bytes(sorted(px[p + c] for p in pts)[len(pts) // 2] for c in range(4))

def render(w, h, px, glyphs, icons, scale, cleans=()):
    for x, y, bw, bh in cleans:
        clean(w, h, px, x, y, bw, bh, bg_color(w, h, px, x, y, bw, bh))
    # glyphe : [bouton, x, y, l, h] (zone effacée) [+ x, y, l, h de l'icône, sinon la même zone]
    for btn, x, y, bw, bh, *_ in glyphs:
        erase(w, h, px, x, y, bw, bh)
    W, H, out = upscale(w, h, px, scale)
    for btn, x, y, bw, bh, *draw in glyphs:
        icon = icons[btn]
        cw, ch = icon[3][2], icon[3][3]
        # garde les proportions de l'icône, dans la boîte de la pastille élargie de 8 %
        bx, by = bw * 1.08, bh * 1.08
        if draw:
            x, y, bw, bh = draw
            bx, by = bw, bh
        k = min(bx / cw, by / ch)
        rw, rh = cw * k * scale, ch * k * scale
        cx, cy = (x + bw / 2) * scale, (y + bh / 2) * scale
        draw_icon(W, H, out, icon, cx - rw / 2, cy - rh / 2, rw, rh)
    return W, H, out

# Styles d'icônes : manifeste en noms Xbox, équivalents PlayStation / Switch d'après les boutons
# réels (pads.cpp : Croix/Rond/Carré = A/B/X Xbox ; Switch d'après le nom imprimé, A = A Xbox).
STYLES = {
    'xbox': {},
    'playstation': {
        'xbox_button_color_a': 'playstation_button_color_cross', 'xbox_button_color_b': 'playstation_button_color_circle',
        'xbox_button_color_x': 'playstation_button_color_square', 'xbox_button_color_y': 'playstation_button_color_triangle',
        'xbox_lb': 'playstation_trigger_l1', 'xbox_rb': 'playstation_trigger_r1', 'xbox_lt': 'playstation_trigger_l2',
        'xbox_rt': 'playstation_trigger_r2', 'xbox_stick_l': 'playstation_button_l3', 'xbox_stick_r': 'playstation_stick_r',
        'xbox_button_view': 'playstation4_button_share', 'xbox_button_menu': 'playstation4_button_options',
    },
    'switch': {
        'xbox_button_color_a': 'switch_button_a', 'xbox_button_color_b': 'switch_button_b', 'xbox_button_color_x': 'switch_button_x',
        'xbox_button_color_y': 'switch_button_y', 'xbox_lb': 'switch_button_l', 'xbox_rb': 'switch_button_r',
        'xbox_lt': 'switch_button_zl', 'xbox_rt': 'switch_button_zr', 'xbox_stick_l': 'switch_stick_l',
        'xbox_stick_r': 'switch_stick_r', 'xbox_button_view': 'switch_button_minus', 'xbox_button_menu': 'switch_button_plus',
    },
}

def load_icons(icon_dir, man, style):
    icons = {}
    for btn, name in man['icons'].items():
        name = STYLES[style].get(name, name)
        iw, ih, ipx = read_png(os.path.join(icon_dir, name + '.png'))
        # lettre blanche sur les boutons colorés (A, B, X, Y), sombre sur les icônes blanches ;
        # Share / Options PS4 : libellé en lettres, rien à remplir
        if '4_button' not in name:
            fill_holes(iw, ih, ipx, (255, 255, 255) if '_color_' in name else (24, 24, 28))
        icons[btn] = (iw, ih, ipx, content_box(iw, ih, ipx))
    return icons

def run_style(files, icon_dir, manifest, out_dir, style):
    man = json.load(open(manifest, encoding='utf-8'))
    # résolution de sortie : ×2 (icônes nettes, dossier textures léger)
    def scale_for(w, h): return 2
    icons = load_icons(icon_dir, man, style)
    want = man['textures']
    sizes = {tuple(s) for s in man['sizes']}
    archives = sorted({a for t in want.values() for a in t['archives']})
    os.makedirs(out_dir, exist_ok=True)
    done = set()
    for n, arc in enumerate(archives):
        p = os.path.join(files, *arc.split('/'))
        if not os.path.exists(p): continue
        b = open(p, 'rb').read()
        for fmt, w, h, data, alpha in iter_alig_planes(b):
            if (w, h) not in sizes: continue
            k = key_name(fmt, w, h, data)
            if k not in want or k in done: continue
            done.add(k)
            px = decode(fmt, w, h, data)
            if alpha and len(alpha) >= base_size(fmt, w, h):
                # transparence réelle = plan alpha (sinon l'ancienne forme de la pastille découpe l'icône)
                m = decode(fmt, w, h, alpha)
                for i in range(w * h):
                    px[i * 4 + 3] = m[i * 4 + 1]
            W, H, out = render(w, h, px, want[k]['glyphs'], icons, scale_for(w, h), want[k].get('clean', ()))
            write_png(os.path.join(out_dir, k + '.png'), W, H, out)
            if alpha and len(alpha) >= base_size(fmt, w, h):
                # plan alpha de remplacement : forme exacte des nouvelles icônes
                mask = bytearray(W * H * 4)
                for i in range(W * H):
                    a = out[i * 4 + 3]
                    mask[i * 4:i * 4 + 4] = bytes((a, a, a, 255))
                write_png(os.path.join(out_dir, key_name(fmt, w, h, alpha) + '.png'), W, H, mask)
    return style, len(done), len(want)

def main():
    # <sortie>/xbox, <sortie>/playstation, <sortie>/switch : le jeu charge celui choisi dans F10
    files, icon_dir, manifest, out_dir = sys.argv[1:5]
    styles = sys.argv[5].split(',') if len(sys.argv) > 5 else list(STYLES)
    if len(styles) == 1:
        results = [run_style(files, icon_dir, manifest, os.path.join(out_dir, styles[0]), styles[0])]
    else:
        # un processus par style (le Python minimal du launcher n'a pas multiprocessing)
        import subprocess
        procs = [subprocess.Popen([sys.executable, '-I', '-X', 'utf8', os.path.abspath(__file__), files, icon_dir, manifest,
                                   out_dir, st]) for st in styles]
        if any([p.wait() for p in procs]): sys.exit(1)
        return
    for style, done, want in results:
        print('%s : %d textures avec icônes' % (style, done))
        if want - done: print('%s : %d textures introuvables (disque différent ?)' % (style, want - done))

if __name__ == '__main__':
    main()
