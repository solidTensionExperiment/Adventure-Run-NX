#!/usr/bin/env python3
"""Makes the Switch port's HD textures (hd_textures.bin) from your own ROM.

  python scripts/make-hd-textures.py <rom.z64> <dump folder> <realesrgan folder> <work folder> <output file> [<older hd_textures.bin>]

<dump folder>  every texture of the ROM as GLideN64 decodes it, written by port/switch/hosttest (its README) with
               BAR_DUMP_TEX=<folder> BAR_HOSTTEST_ROM_TEXTURES=6; the pictures the port draws over (the Battle help
               page) with BAR_DUMP_PICTURES=<folder> while that page is shown; the "3" and "4" of the controller
               screens' titles with BAR_DUMP_TEX=<folder> while they are. Portuguese's letters and the pictures with its
               words come the same way, from a run with portuguese=1 and both variables.
<older ...>    its textures are taken as they are: only what it does not have is made.
<realesrgan>   realesrgan-ncnn-vulkan with its models folder (github.com/xinntao/Real-ESRGAN, release v0.2.5.0).
<work folder>  the pictures before and after, kept: a second run only does what is missing.

Fonts (UVFT) and full pictures (UVBT) are read from the ROM itself: a picture is enlarged whole and then cut the way
the game cuts it, so no seam shows; letters are made one by one from their outline, without the model; a font page is known
by its real rows (the texture memory after them changes all the time). Colour and alpha are enlarged 4x apart from each other. The file format is in
port/switch/platform/hd_pack.cpp. Everything made here comes from the ROM: never commit it.
Needs Python 3 with numpy and Pillow, and a GPU with Vulkan."""
import os, re, struct, subprocess, sys
from concurrent.futures import ProcessPoolExecutor
import numpy as np
from PIL import Image

SCALE, PAD = 4, 16
MUL, MASK = 0x9E3779B97F4A7C15, 2**64 - 1


def key(a):
    """hd_pack.cpp, key_of()."""
    h, w = a.shape[:2]
    t = np.ascontiguousarray(a).view('<u4').ravel()
    k = ((w << 32 | h) * MUL) & MASK
    for v in t[:len(t) // 2 * 2].view('<u8').tolist():
        k = ((k ^ v) * MUL) & MASK
        k ^= k >> 32
    if len(t) & 1:
        k = ((k ^ int(t[-1])) * MUL) & MASK
        k ^= k >> 32
    return k


# ---- The ROM ---------------------------------------------------------------------------------------------------

def mio0(b):
    size, copies, raw = struct.unpack('>III', b[4:16])
    out, flags, left, bits = bytearray(), 16, 0, 0
    while len(out) < size:
        if left == 0:
            bits, flags, left = b[flags], flags + 1, 8
        if bits & 0x80:
            out.append(b[raw])
            raw += 1
        else:
            v = b[copies] << 8 | b[copies + 1]
            copies += 2
            for _ in range((v >> 12) + 3):
                out.append(out[-(v & 0xFFF) - 1])
        bits, left = bits << 1, left - 1
    return bytes(out[:size])


def forms(rom, kind):
    i = rom.find(b'FORM')
    while i >= 0:
        size, = struct.unpack('>I', rom[i + 4:i + 8])
        if rom[i + 8:i + 12] == kind:
            p, blocks = i + 12, []
            while p + 8 <= i + 8 + size:
                tag, (n,) = rom[p:p + 4], struct.unpack('>I', rom[p + 4:p + 8])
                body = rom[p + 8:p + 8 + n]
                blocks.append((body[:4], mio0(body[8:])) if tag == b'GZIP' else (tag, body))
                p += 8 + n
            yield blocks
        i = rom.find(b'FORM', i + 4)


def widen(v, top):
    return np.floor(v.astype(float) * 255 / top + 0.5).astype(np.uint8)


def decode(raw, fmt, bits, w, h):
    """Texels in order to RGBA8, with GLideN64's rounding."""
    b = np.frombuffer(raw, np.uint8, w * h * bits // 8)
    if bits == 4:
        v = np.stack([b >> 4, b & 15], -1).reshape(h, w)
        i, a = (widen(v >> 1, 7), widen(v & 1, 1)) if fmt == 3 else (widen(v, 15),) * 2
        return np.stack([i, i, i, a], -1)
    if bits == 8:
        v = b.reshape(h, w)
        i, a = (widen(v >> 4, 15), widen(v & 15, 15)) if fmt == 3 else (v, v)
        return np.stack([i, i, i, a], -1)
    if bits == 16 and fmt == 3:
        v = b.reshape(h, w, 2)
        return np.stack([v[..., 0]] * 3 + [v[..., 1]], -1)
    if bits == 16:
        v = b.view('>u2').reshape(h, w).astype(int)
        return np.stack([widen(v >> 11 & 31, 31), widen(v >> 6 & 31, 31), widen(v >> 1 & 31, 31), widen(v & 1, 1)], -1)
    return b.reshape(h, w, 4)


def pictures(rom):
    """UVBT: s16 format, bits, width, row length, height, tile width, tile height; then the tiles, the 32-bit halves of
    their odd rows swapped (not in the 32-bit ones). Gives (whole picture, [(x, y, tile)])."""
    for blocks in forms(rom, b'UVBT'):
        b = [body for tag, body in blocks if tag != b'PAD '][0]
        fmt, bits, _, row, height, tw, th = struct.unpack('>7H', b[:14])
        b, whole, tiles = b[14:], np.zeros((height, row, 4), np.uint8), []
        bytes_per_row, across = tw * bits // 8, row // tw
        for y in range(0, height, th):
            rows = min(th, height - y)
            for x in range(across):
                at = y * row * bits // 8 + x * bytes_per_row * rows
                raw = np.frombuffer(b[at:at + bytes_per_row * rows], np.uint8)
                if len(raw) < bytes_per_row * rows:
                    continue
                raw = raw.reshape(rows, bytes_per_row).copy()
                if bits != 32:
                    raw[1::2] = raw[1::2].reshape(rows // 2, -1, 2, 4)[:, :, ::-1].reshape(rows // 2, -1)
                tile = decode(raw.tobytes(), fmt, bits, tw, rows)
                whole[y:y + rows, x * tw:x * tw + tw] = tile
                tiles.append((x * tw, y, tile))
        yield whole, tiles


def repainted(folder):
    """The pictures the port draws over in memory (BAR_DUMP_PICTURES), cut in tiles as the game does."""
    for name in sorted(os.listdir(folder)):
        m = re.fullmatch(r'repainted_\w+_(\d+)x(\d+)_(\d+)x(\d+)\.rgba16', name)
        if m is None or name.startswith('repainted_battlept') or int(m[3]) >= int(m[1]):       # one whole row at a time: those come with the other dumped textures
            continue
        w, h, tw, th = (int(v) for v in m.groups())
        with open(os.path.join(folder, name), 'rb') as f:
            whole = decode(np.frombuffer(f.read(), '<u2').astype('>u2').tobytes(), 0, 16, w, h)
        yield Battle(folder, w, h), [(x, y, whole[y:y + th, x:x + tw]) for y in range(0, h, th) for x in range(0, w, tw)]


def painted(folder):
    """The words that src/main/bar_portuguese.cpp paints into full pictures, cut in tiles as the game does."""
    for name in sorted(os.listdir(folder)):
        m = re.fullmatch(r'(?:painted|repainted)_(\w+)_(\d+)x(\d+)_(\d+)x(\d+)\.(ia8|ia16|rgba16)', name)
        if m is None or name.startswith('repainted_') and not m[1].startswith('battlept'):
            continue
        w, h, tw, th = (int(m[i]) for i in range(2, 6))
        with open(os.path.join(folder, name), 'rb') as f:
            raw = f.read()
        if name.startswith('repainted_'):       # bar_controller.cpp writes them little-endian
            raw = np.frombuffer(raw, '<u2').astype('>u2').tobytes()
        whole = decode(raw, 0 if m[6] == 'rgba16' else 3, 8 if m[6] == 'ia8' else 16, w, h)
        yield m[1], whole, [(x, y, whole[y:y + th, x:x + tw]) for y in range(0, h, th) for x in range(0, w, tw)]


# Fonts by the number of their characters: which one (UVFT files in order, from 1) the letters with accents belong to.
ACCENTED = {83: 1, 90: 2, 82: 3, 61: 6, 62: 7, 92: 12, 95: 13}


def accents(folder):
    """The pages of letters with accents that src/main/bar_portuguese.cpp adds to the fonts: {font: (glyphs, pages)}, as
    fonts() gives them."""
    out = {}
    for name in sorted(os.listdir(folder)):
        m = re.fullmatch(r'accents_(\d+)_(\d+)_(\d+)\.txt', name)
        if m is None:
            continue
        with open(os.path.join(folder, name)) as f:
            (row, rows), *lines = [[int(v) for v in line.split()] for line in f]
        glyphs, pages = [], {}
        for c, page, x, y, w, h in lines:
            k = 100 + page, row         # not the numbers of the font's own pages
            if k not in pages:
                with open(os.path.join(folder, f'{name[:-4]}_{page}.ia8'), 'rb') as f:
                    pages[k] = decode(f.read()[:row * rows], 3, 8, row, rows)
            glyphs.append((c, k, x, y, w, h))
        out[ACCENTED[int(m[1])]] = glyphs, pages
    return out


# The HUD's and the car page's Portuguese words, by their size: white with a black rim, as WORDS, or lines as in TYPESET.
PAINTED_WORDS = {(56, 17), (68, 15), (65, 14), (37, 39), (18, 19), (9, 10)}
PAINTED_LINES = {(60, 31): (1, (('Velocidade', 0, 10), ('Acelera\xe7\xe3o', 10, 20), ('Controle', 20, 31)))}


def read_pack(path):
    """{key: (key, width, height, levels, partial, edges, data)} of a pack."""
    with open(path, 'rb') as f:
        b = f.read()
    _, count, _ = struct.unpack('<8sII', b[:16])
    out = {}
    for i in range(count):
        k, at, size, w, h, n, partial, edges = struct.unpack('<QIIHHBBH', b[16 + 24 * i:40 + 24 * i])
        out[k] = k, w, h, n, partial, edges, b[at:at + size]
    return out


class Battle:
    """The Battle page's picture, which the port puts together from the game's (bar_pad_picture.cpp, draw_battle): its
    parts, dumped along with it. The model would make other signs of the moved words and of the buttons' letters, so it
    gets the picture without them, and they are put together again at the new size."""
    def __init__(self, folder, w, h):
        def picture(name):
            with open(os.path.join(folder, name), 'rb') as f:
                return decode(np.frombuffer(f.read(), '<u2').astype('>u2').tobytes(), 0, 16, w, h)
        self.base, self.background = picture('battle_base.rgba16'), picture('battle_background.rgba16')
        with open(os.path.join(folder, 'battle_parts.txt')) as f:
            parts = [line.split() for line in f]
        self.words = [[int(v) for v in p[1:]] for p in parts if p[0] == 'word']
        self.lines = [[float(v) for v in p[1:]] for p in parts if p[0] == 'line']
        self.letters = [(float(p[1]), float(p[2]), p[3]) for p in parts if p[0] == 'letter']
        self.original, self.glyphs = None, {}       # the Job of the game's picture; the letters' outlines

    def draw(self, hd, original):
        """On `hd`, the enlarged base; `original` is the game's picture enlarged."""
        s, out = SCALE, hd[..., :3].astype(np.float32) / 255
        h, w = out.shape[:2]
        for x, y, name in self.letters:
            g = self.glyphs[name]
            high, wide = round(5.4 * s), round(5.4 * s * g.shape[1] / g.shape[0])
            a = np.clip(plane(g, wide, high, Image.BOX), 0, 1)[..., None]
            top, left = round(y * s - high / 2), round(x * s - wide / 2)
            spot = out[top:top + high, left:left + wide]
            spot[:] = spot * (1 - a) + np.array([0.84, 0.86, 0.88]) * a
        py, px = (np.mgrid[:h, :w] + 0.5) / s
        for x0, y0, x1, y1 in self.lines:
            t = np.clip(((px - x0) * (x1 - x0) + (py - y0) * (y1 - y0)) / ((x1 - x0) ** 2 + (y1 - y0) ** 2), 0, 1)
            d = np.hypot(px - x0 - t * (x1 - x0), py - y0 - t * (y1 - y0)) - 0.42
            for to, a in ((0.05, 0.6 * np.clip(1.0 - d, 0, 1)), (0.95, np.clip(0.5 - d * s, 0, 1))):
                out[:] = out + (to - out) * a[..., None]
        below = plane(self.background[..., 0] / 255, w, h, Image.BICUBIC)
        white = np.zeros((h, w), np.float32)
        for x, y, ww, wh, to_x, to_y in self.words:
            box = np.s_[y * s:(y + wh) * s, x * s:(x + ww) * s]
            base = 0.8 if y == 71 else np.minimum(below[box], 0.72)
            white[to_y * s:(to_y + wh) * s, to_x * s:(to_x + ww) * s] = np.clip(
                ((original[box][..., 0] / 255 - base) / np.maximum(1 - base, 0.1) - 0.15) / 0.55, 0, 1)
        shade = np.minimum(1.78 * np.roll(blur(white, 0.75 * s), (s, s), (0, 1)), 0.85)[..., None]
        out = out * (1 - shade)
        out = out + (1 - out) * white[..., None]
        return np.concatenate([out * 255, np.full((h, w, 1), 255, np.float32)], 2)


def fonts(rom):
    """UVFT: per font the characters, [(character, page, x, y, w, h)] and the decoded pages. A page can come in two row
    lengths, by the glyphs that use it."""
    for blocks in forms(rom, b'UVFT'):
        d = dict(blocks)
        if b'BITM' not in d:
            continue
        fmt, size = struct.unpack('>II', d[b'FRMT'][:8])
        bits, images = 4 << size, [body for tag, body in blocks if tag == b'IMAG']
        glyphs, pages = [], {}
        for c, k in zip(d[b'STRG'], range(0, len(d[b'BITM']) // 16 * 16, 16)):
            w, row, x, y, n, h, _ = struct.unpack('>4hI2h', d[b'BITM'][k:k + 16])
            if (n, row) not in pages:
                rows = len(images[n]) * 8 // bits // row
                pages[n, row] = decode(images[n][:row * bits // 8 * rows], fmt, bits, row, rows)
            glyphs.append((c, (n, row), x, y, w, h))
        yield glyphs, pages


# ---- Enlarging -------------------------------------------------------------------------------------------------

# Skies, clouds and smoke, by their number in the ROM (UVTX files in order): the model draws hard brush strokes in them.
SOFT = {177, 190, *range(180, 190), *range(192, 219), *range(223, 238), *range(241, 255), *range(271, 284), 702, 703}
# Those and the hills far away are many panels side by side: each is enlarged with the edges of its neighbours around it.
PANELS = SOFT | set(range(255, 271))
# Drawn with their colour alone, whatever their alpha says (the G_SETCOMBINE in their files, or in the file they are the second
# texture of): the frames of the explosion, the wheels as they turn, a sign of the battles. Their unseen texels are on the screen.
OPAQUE = {*range(99, 112, 2), 359, 413, 979}
EDGES = {'R': 'wrap', 'M': 'symmetric', 'C': 'edge'}


def pad(a, wrap, n):
    a = np.pad(a, ((0, 0), (n, n)) + ((0, 0),) * (a.ndim - 2), EDGES[wrap[0]])
    return np.pad(a, ((n, n), (0, 0)) + ((0, 0),) * (a.ndim - 2), EDGES[wrap[1]])


def spread(a):
    """Colour of the seen texels into the unseen ones, which are black or worse and would darken every edge."""
    c, known = a[..., :3].astype(float), a[..., 3] > 0
    if known.all() or not known.any():
        return a[..., :3]
    for _ in range(max(a.shape[:2])):
        if known.all():
            break
        total, count = np.zeros_like(c), np.zeros(known.shape)
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0)):
            k = np.roll(known, (dy, dx), (0, 1))
            total += np.roll(c, (dy, dx), (0, 1)) * k[..., None]
            count += k
        new = ~known & (count > 0)
        c[new] = total[new] / count[new][:, None]
        known = known | new
    return c.astype(np.uint8)


def resize(a, w, h, how):
    planes = [np.asarray(Image.fromarray(a[..., i].astype(np.float32), 'F').resize((w, h), how)) for i in range(a.shape[2])]
    return np.stack(planes, -1)


class Job:
    """One picture to enlarge: `name` in the work folder, texels, edges, how much of its grain to give back."""
    def __init__(self, name, texels, wrap, grain, soft=False):
        self.name, self.a, self.wrap, self.grain, self.soft = name, texels, wrap, grain, soft
        self.beside, self.number, self.typeface, self.battle = {}, -1, None, None      # number: in the ROM
        self.opaque = False
        self.mono = (texels[..., :3] == texels[..., 3:]).all()
        self.flat_alpha = texels[..., 3].min() == texels[..., 3].max()

    def padded(self, part):
        """The colour ('c') or alpha ('a') with PAD more texels on each side."""
        def plane(job):
            if part == 'a':
                return np.stack([job.a[..., 3]] * 3, -1)
            return job.a[..., :3] if job.mono or job.opaque else spread(job.a)

        out = pad(plane(self), self.wrap, PAD)
        for side, other in self.beside.items():
            near, n = plane(other), min(PAD, *self.a.shape[:2])
            if side == 'left':
                out[PAD:-PAD, PAD - n:PAD] = near[:, -n:]
            elif side == 'right':
                out[PAD:-PAD, -PAD:][:, :n] = near[:, :n]
            elif side == 'above':
                out[PAD - n:PAD, PAD:-PAD] = near[-n:]
            else:
                out[-PAD:, PAD:-PAD][:n] = near[:n]
        return out

    def empty_edges(self):
        """Left, right, top, bottom: which texels of a clamped edge have no alpha; None where it repeats or all are seen."""
        alpha, out = self.a[..., 3] == 0, []
        for i, line in enumerate((alpha[:, 0], alpha[:, -1], alpha[0], alpha[-1])):
            out.append(line if self.wrap[i // 2] == 'C' and line.any() and not alpha.all() else None)
        return tuple(out)

    def write(self, folder):
        for part in ('c', 'a'):
            path = os.path.join(folder, f'{part}_{self.name}.png')
            if os.path.exists(path) or (part == 'a' and (self.mono or self.flat_alpha)):
                continue
            Image.fromarray(self.padded(part)).save(path)

    def read(self, folder):
        h, w = self.a.shape[:2]

        def part(name, grain):
            p = np.asarray(Image.open(os.path.join(folder, f'{name}_{self.name}.png')).convert('RGB')).astype(np.float32)
            # What the model lost, at the N64's own scale: all of the tone, and a share of the grain.
            around = self.padded(name).astype(np.float32)
            lost = around - resize(p, w + 2 * PAD, h + 2 * PAD, Image.BOX)
            tone = resize(resize(lost, max(1, (w + 2 * PAD) // 4), max(1, (h + 2 * PAD) // 4), Image.BOX), w + 2 * PAD, h + 2 * PAD,
                          Image.BICUBIC)
            p = p + resize(tone + (lost - tone) * grain, p.shape[1], p.shape[0], Image.BICUBIC)
            n = PAD * SCALE
            p = p[n:-n, n:-n]
            plain = resize(around, w * SCALE + 2 * n, h * SCALE + 2 * n, Image.BICUBIC)[n:-n, n:-n]
            if self.soft:
                return np.clip(plain * 0.7 + p * 0.3, 0, 255)
            if grain < 0.5:
                return np.clip(p, 0, 255)
            # Asphalt, grass, plaster: where the model took most of the grain for noise, what it drew instead (often a
            # fine grid) is not there. The original stays, with its own grain again at a quarter of the size.
            W, H = w + 2 * PAD, h + 2 * PAD
            local = lambda v, n: resize(resize(v.astype(np.float32), max(2, W // n), max(2, H // n), Image.BOX), W, H, Image.BICUBIC)
            grain_of = around - local(around, 4)
            size = np.sqrt(np.maximum(local((grain_of ** 2).mean(2, keepdims=True), 8), 0.01))
            gone = np.sqrt(np.maximum(local(((lost - tone) ** 2).mean(2, keepdims=True), 8), 0))
            noise = np.clip((gone / size - 0.5) / 0.25, 0, 1) * np.clip(size - 1, 0, 1) * min(1, w * h / 512)
            big = lambda v: resize(v.astype(np.float32), W * SCALE, H * SCALE, Image.BICUBIC)[n:-n, n:-n]
            fine = np.tile(np.clip(grain_of / size, -2, 2)[PAD:-PAD, PAD:-PAD], (SCALE, SCALE, 1)) * big(size) * 0.6
            noise = np.clip(big(noise), 0, 1)
            return np.clip(p * (1 - noise) + (plain + fine) * noise, 0, 255)

        colour = part('c', self.grain)
        if self.mono:
            grey = colour.mean(2, keepdims=True)
            return np.concatenate([grey] * 4, 2)
        if self.flat_alpha:
            alpha = np.full(colour.shape[:2] + (1,), self.a[0, 0, 3], np.float32)
        else:
            alpha = part('a', 0 if len(np.unique(self.a[..., 3])) < 4 else self.grain)
            alpha = alpha.mean(2, keepdims=True)
            alpha = np.clip((alpha - 4) * 255 / 247, 0, 255)       # what was empty or full stays so
        return np.concatenate([colour, alpha], 2)


def join(panels):
    """Finds the panels that continue each other: the best match both ways, among the ones next to it in the ROM."""
    def step(a, b):
        seen = (a[:, 3] > 0) & (b[:, 3] > 0)
        return np.abs(a[seen, :3].astype(int) - b[seen, :3]).mean() if seen.mean() > 0.2 else 999

    for first, second, last, start in (('right', 'left', lambda a: a[:, -1], lambda a: a[:, 0]),
                                       ('below', 'above', lambda a: a[-1], lambda a: a[0])):
        best, back = {}, {}
        for i, (n, a) in enumerate(panels):
            for j, (m, b) in enumerate(panels):
                if abs(n - m) > 16 or a.a.shape != b.a.shape or a.wrap != 'CC' or b.wrap != 'CC':
                    continue
                d = step(last(a.a), start(b.a))
                if d < best.get(i, (24, 0))[0]:
                    best[i] = (d, j)
                if d < back.get(j, (24, 0))[0]:
                    back[j] = (d, i)
        for i, (d, j) in best.items():
            if back[j][1] == i and (first == 'right' or i != j):
                panels[i][1].beside[first], panels[j][1].beside[second] = panels[j][1], panels[i][1]


# ---- Letters -----------------------------------------------------------------------------------------------------
# The model bends the strokes of letters 7 to 18 texels high and goes on beyond the edge of a page. They are drawings
# with smoothed edges: the grey of a texel says how much of it the letter covers. So each letter is made alone, as the
# smooth outline that covers its texels that much. The smaller fonts are the bigger ones again: there the outline of the
# big letter is moved and stretched until it covers the small one's texels, and taken where it fits.

FINE = 8                                                    # outlines are drawn this much bigger, then halved
SHADOWS = {3, 11}                                           # fonts that are the blurred shadow of the one before
# Words that are textures, by their number in the ROM: white with a black rim, and the pages' titles, yellow with a glow.
WORDS = {*range(42, 47), 974, 975, 994, 996, *range(1008, 1013), 1249, 1258, 1259, 1260, 1266, 1277, 1283, *range(1367, 1371),
         *range(1416, 1422), 1428, 1429}
# The car page's three words, five texels high: too little for an outline. They are set again in the big menu font.
TYPESET = {1420: (1, (('TopSpeed', 0, 10), ('Acceleration', 10, 20), ('Handling', 20, 31)))}        # font, (word, rows)
TITLES = {6, 19, 20, 23, 27, 48, 58, 59, 61, 63, 66, 72, 73, 1360, 1371, 1372, *range(1388, 1412)}
BIGGER = {2: 1, 5: 7, 6: 7, 12: 7, 13: 7}                   # font: the same typeface, bigger (UVFT files in order)


def plane(a, w, h, how):
    return np.asarray(Image.fromarray(a.astype(np.float32), 'F').resize((w, h), how))


def blur(a, sigma):
    r = int(3 * sigma + 1)
    k = np.exp(-np.arange(-r, r + 1) ** 2 / (2 * sigma * sigma))
    p, f = np.pad(a, r, 'edge'), k / k.sum()
    p = sum(f[i] * p[i:p.shape[0] - 2 * r + i] for i in range(2 * r + 1))
    return sum(f[i] * p[:, i:p.shape[1] - 2 * r + i] for i in range(2 * r + 1))


def outline(a):
    """A letter's coverage (0 to 1, with 3 empty texels around it) FINE times as big."""
    h, w = a.shape
    big = lambda v: plane(v, w * FINE, h * FINE, Image.BICUBIC)
    u, steps = big(a), 30
    for i in range(steps):
        u = blur(u, 0.42 * FINE * (1 - 0.4 * i / steps))
        k = 2 + 6 * i / steps
        low, high = 1 / (1 + np.exp(k)), 1 / (1 + np.exp(-k))
        u = np.clip((1 / (1 + np.exp(k - 2 * k * u)) - low) / (high - low), 0, 1)
        u = np.clip(u + big(a - plane(u, w, h, Image.BOX)) * (0.9 if i < steps - 4 else 0.5), 0, 1)
    return np.clip((blur(u, 0.18 * FINE) - 0.5) * 2.2 + 0.5, 0, 1)


def fitted(big, a, own):
    """The outline `big` moved and stretched onto the letter `a`, whose own outline is `own`; None where it does not fit."""
    h, w = a.shape

    def box(v):
        y, x = np.where(v.max(1) > 0.5)[0], np.where(v.max(0) > 0.5)[0]
        return x[0], x[-1] + 1, y[0], y[-1] + 1

    if own.max() <= 0.5 or big.max() <= 0.5:
        return None
    b, r = box(own), box(big)
    kx, ky = (r[1] - r[0]) / (b[1] - b[0]), (r[3] - r[2]) / (b[3] - b[2])
    place = np.array([r[0] - b[0] * kx, r[1] + (w * FINE - b[1]) * kx, r[2] - b[2] * ky, r[3] + (h * FINE - b[3]) * ky])

    def warp(q):
        x0, x1, y0, y1 = q
        return np.asarray(Image.fromarray(big.astype(np.float32), 'F').transform(
            (w * FINE, h * FINE), Image.AFFINE, ((x1 - x0) / (w * FINE), 0, x0, 0, (y1 - y0) / (h * FINE), y0), Image.BILINEAR))

    miss = lambda q: np.sqrt(((plane(warp(q), w, h, Image.BOX) - a)[2:-2, 2:-2] ** 2).mean())
    best, step = miss(place), np.array([kx, kx, ky, ky]) * FINE / 2
    for _ in range(9):
        moved = False
        for way in ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1), (1, 1, 0, 0), (0, 0, 1, 1)):
            for sign in (1, -1):
                q = place + np.array(way) * step * sign
                m = miss(q)
                if m < best - 1e-5:
                    best, place, moved = m, q, True
        if not moved:
            step = step / 2
    return warp(place) if best < 0.085 else None


def words(a):
    """A texture of WORDS."""
    h, w = a.shape[:2]
    planes = []
    for v in (a[..., 0], a[..., 3]):
        top = max(int(v.max()), 1)
        if v.min() == top:
            planes.append(np.full((h * SCALE, w * SCALE), top, np.float32))
        else:
            u = outline(np.pad(v.astype(np.float32) / top, 3))[3 * FINE:-3 * FINE, 3 * FINE:-3 * FINE]
            planes.append(plane(u, w * SCALE, h * SCALE, Image.BOX) * top)
    grey, alpha = planes
    return np.stack([grey, grey, grey, alpha], -1)


def typeset(a, glyphs, pages, lines):
    """A texture of TYPESET (upside down, as the game keeps it): each letter of each line where it covers the texels best."""
    big = {}
    for c, k, x, y, w, h in glyphs:
        if any(chr(c) in line[0] for line in lines):
            o = outline(np.pad(pages[k][y:y + h, x:x + w, 3].astype(np.float32) / 255, 3))
            seen = np.where(o.max(0) > 0.5)[0]
            big[chr(c)] = o[:, seen[0]:seen[-1] + 1]
    a = a[::-1]
    text = np.where(a[..., 3] > 0, a[..., 0], 0).astype(np.float32) / 255
    out = np.zeros((a.shape[0] * FINE, a.shape[1] * FINE), np.float32)
    wide = out.shape[1]
    for word, first, last in lines:
        rows = np.pad(text[first:last], ((2, 2), (0, 0)))
        high, columns = rows.shape[0], np.where(rows.max(0) > 0.5)[0]
        natural, best = sum(big[c].shape[1] for c in word), (9, None)
        for across in (0.86, 0.93, 1.0):
            sx = (columns[-1] + 1 - columns[0]) * FINE / natural * across
            for sy in (0.42, 0.47):
                set_ = {c: np.clip(plane(o, max(2, round(o.shape[1] * sx)), round(o.shape[0] * sy), Image.BICUBIC), 0, 1) for c, o in big.items()}
                for top in range(-8, 13, 4):
                    line, x = np.zeros((high * FINE, wide), np.float32), columns[0] * FINE
                    for i, c in enumerate(word):
                        g, found = set_[c], None
                        y0, y1 = max(0, top), min(high * FINE, top + g.shape[0])
                        for at in range(max(0, x - (6 if i else 8)), min(wide - g.shape[1], x + (12 if i else 8)) + 1):
                            c0, c1 = max(0, at // FINE - 1), min(wide // FINE, (at + g.shape[1] + FINE - 1) // FINE)
                            t = line[:, c0 * FINE:c1 * FINE].copy()
                            spot = t[y0:y1, at - c0 * FINE:at - c0 * FINE + g.shape[1]]
                            np.maximum(spot, g[y0 - top:y1 - top], out=spot)
                            miss = ((plane(t, c1 - c0, high, Image.BOX) - rows[:, c0:c1]) ** 2).sum() / (c1 - c0)
                            if found is None or miss < found[0]:
                                found = (miss, at, c0, c1, t)
                        if found is None:
                            break
                        _, at, c0, c1, t = found
                        line[:, c0 * FINE:c1 * FINE] = t
                        x = at + g.shape[1]
                    else:
                        miss = ((plane(line, wide // FINE, high, Image.BOX) - rows) ** 2).mean()
                        if miss < best[0]:
                            best = (miss, line)
        y0, y1 = max(0, (first - 2) * FINE), min(out.shape[0], (last + 2) * FINE)
        np.maximum(out[y0:y1], best[1][y0 - (first - 2) * FINE:y1 - (first - 2) * FINE], out=out[y0:y1])
    # The black rim: the original's, and at least most of a texel around the new letters.
    rim = np.clip(blur(out, 0.45 * FINE) * 6, 0, 1)
    alpha = np.maximum(rim, outline(np.pad(a[..., 3].astype(np.float32) / 255, 3))[3 * FINE:-3 * FINE, 3 * FINE:-3 * FINE])
    grey, alpha = (plane(v, a.shape[1] * SCALE, a.shape[0] * SCALE, Image.BOX)[::-1] * 255 for v in (out, alpha))
    return np.stack([grey, grey, grey, alpha], -1)


def title(a):
    """A texture of TITLES: its colours are one scale from black to yellow, so the brightness is enlarged and coloured
    again: letters by their outline, the glow around them smoothly."""
    h, w = a.shape[:2]
    colour = a[..., :3].astype(np.float32)
    light = colour.sum(2)
    order = np.argsort(light.ravel(), kind='stable')
    scale, shades = light.ravel()[order], colour.reshape(-1, 3)[order]
    steps = np.linspace(0, scale[-1], 24)
    known = [(s, shades[np.abs(scale - s) <= scale[-1] / 24].mean(0)) for s in steps if (np.abs(scale - s) <= scale[-1] / 24).any()]
    full = np.percentile(light[light > light.max() * 0.7], 60)
    edge = np.pad(light, 3)
    core = outline(np.clip((edge / full - 0.3) / 0.6, 0, 1))
    glow = np.clip(plane(edge, edge.shape[1] * FINE, edge.shape[0] * FINE, Image.BICUBIC), 0, None)
    inside = np.maximum(glow, full * 0.92)
    out = (np.minimum(glow, full * 0.5) * (1 - core) + inside * core)[3 * FINE:-3 * FINE, 3 * FINE:-3 * FINE]
    out = plane(out, w * SCALE, h * SCALE, Image.BOX)
    x, y = np.array([k[0] for k in known]), np.array([k[1] for k in known])
    return np.stack([np.interp(out, x, y[:, i]) for i in range(3)] + [np.full(out.shape, a[0, 0, 3], np.float32)], -1).astype(np.float32)


def letters(work):
    """A font's pages, 4 times as big."""
    number, glyphs, pages, bigger = work
    out = {k: np.zeros((p.shape[0] * SCALE, p.shape[1] * SCALE, 2), np.float32) for k, p in pages.items()}
    cell = lambda page, x, y, w, h: np.pad(page[y:y + h, x:x + w].astype(np.float32) / 255, 3)
    crop = lambda u, w, h: plane(u[3 * FINE:-3 * FINE, 3 * FINE:-3 * FINE], w * SCALE, h * SCALE, Image.BOX)
    same = all((p[..., 0] == p[..., 3]).all() for p in pages.values())
    for part in (3,) if same else (0, 3):
        soft = number in SHADOWS or (number == 10 and part == 0)        # shadows and shaded letters have no outline
        for c, k, x, y, w, h in glyphs:
            a = cell(pages[k][..., part], x, y, w, h)
            if a.shape != (h + 6, w + 6) or w < 1 or h < 1:
                continue
            if soft:
                u = plane(np.clip(plane(a, a.shape[1] * FINE, a.shape[0] * FINE, Image.BICUBIC), 0, 1), a.shape[1] * FINE, a.shape[0] * FINE, Image.BOX)
            else:
                u = outline(a)
                if c in bigger:
                    _, page, bx, by, bw, bh = bigger[c]
                    f = fitted(outline(cell(page[..., 3], bx, by, bw, bh)), a, u)
                    u = u if f is None else f
            spot = out[k][y * SCALE:(y + h) * SCALE, x * SCALE:(x + w) * SCALE, part // 3]
            np.maximum(spot, crop(u, w, h) * 255, out=spot)
    made = []
    for k, p in pages.items():
        i, alpha = out[k][..., 1 if same else 0], out[k][..., 1]
        data = levels(np.stack([i, i, i, alpha], -1))
        made.append((key(p), p.shape[1] * SCALE, p.shape[0] * SCALE, len(data), 1, 5, b''.join(data)))        # 5: clamped both ways
    return made


# ---- BC7, mode 6 (one line of 16 colours with alpha per 4x4 block) ----------------------------------------------

WEIGHTS = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64])


def bc7(a):
    h, w = a.shape[:2]
    a = np.pad(a, ((0, -h % 4), (0, -w % 4), (0, 0)), 'edge')
    h, w = a.shape[:2]
    x = a.reshape(h // 4, 4, w // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4).astype(np.float32)
    n = len(x)
    mean = x.mean(1, keepdims=True)
    d = x - mean
    cov = np.einsum('bij,bik->bjk', d, d)
    axis = np.einsum('bij,bj->bi', cov, np.ones((n, 4), np.float32)) + d[np.arange(n), np.abs(d).sum(2).argmax(1)]
    for _ in range(6):
        axis = np.einsum('bij,bj->bi', cov, axis)
        axis /= np.maximum(np.linalg.norm(axis, axis=1, keepdims=True), 1e-6)
    t = np.einsum('bij,bj->bi', d, axis)
    lo, hi = mean[:, 0] + axis * t.min(1, keepdims=True), mean[:, 0] + axis * t.max(1, keepdims=True)
    lut = np.abs(np.arange(65)[:, None] - WEIGHTS[None]).argmin(1)
    best = None
    for step in range(3):
        ends = []
        for e in (lo, hi):
            tries = []
            for p in (0, 1):
                q = np.clip(np.round((e - p) / 2), 0, 127)
                v = q * 2 + p
                miss = ((v - np.clip(e, 0, 255)) ** 2)
                miss[:, 3] *= 4
                tries.append((q, v, miss.sum(1)))
            p = (tries[1][2] < tries[0][2]).astype(int)
            ends.append((np.where(p[:, None], tries[1][0], tries[0][0]).astype(np.uint64),
                         np.where(p[:, None], tries[1][1], tries[0][1]), p.astype(np.uint64)))
        (q0, v0, p0), (q1, v1, p1) = ends
        line = v1 - v0
        s = np.einsum('bij,bj->bi', x - v0[:, None], line) / np.maximum((line ** 2).sum(1, keepdims=True), 1e-6)
        index = lut[np.clip(np.round(s * 64), 0, 64).astype(int)]
        f = WEIGHTS[index] / 64
        error = ((v0[:, None] + line[:, None] * f[..., None] - x) ** 2).sum((1, 2))
        if best is None:
            best = [error, q0, q1, p0, p1, index]
        else:
            better = error < best[0]
            for i, new in enumerate((error, q0, q1, p0, p1, index)):
                best[i] = np.where(better.reshape((-1,) + (1,) * (new.ndim - 1)), new, best[i])
        # The ends that fit these indices best.
        aa, bb, ab = ((1 - f) ** 2).sum(1), (f ** 2).sum(1), ((1 - f) * f).sum(1)
        det = aa * bb - ab * ab
        ax, bx = np.einsum('bi,bij->bj', 1 - f, x), np.einsum('bi,bij->bj', f, x)
        ok = det > 1e-4
        det = np.where(ok, det, 1)[:, None]
        lo = np.where(ok[:, None], (ax * bb[:, None] - bx * ab[:, None]) / det, lo).astype(np.float32)
        hi = np.where(ok[:, None], (bx * aa[:, None] - ax * ab[:, None]) / det, hi).astype(np.float32)
    _, q0, q1, p0, p1, index = best
    flip = index[:, 0] >= 8                 # the first index has no top bit
    q0, q1 = np.where(flip[:, None], q1, q0), np.where(flip[:, None], q0, q1)
    p0, p1 = np.where(flip, p1, p0), np.where(flip, p0, p1)
    index = np.where(flip[:, None], 15 - index, index).astype(np.uint64)
    low, high = np.full(n, 64, np.uint64), np.zeros(n, np.uint64)
    at = 7
    for i in range(4):
        for q in (q0, q1):
            q = q[:, i].astype(np.uint64)
            low |= q << np.uint64(at)
            if at + 7 > 64:
                high |= q >> np.uint64(64 - at)
            at += 7
    low |= p0.astype(np.uint64) << np.uint64(63)        # at == 63
    high |= p1.astype(np.uint64)
    high |= index[:, 0] << np.uint64(1)
    for i in range(1, 16):
        high |= index[:, i] << np.uint64(4 * i)
    return np.stack([low, high], 1).astype('<u8').tobytes()


def clear_edges(a, empty):
    """Clamped edges are stretched over whatever the triangle has beyond the texture (the car's badge: a cross behind it).
    Where the original's edge is empty this one's outermost texels must be too, in every size."""
    for side, at in enumerate(((slice(None), 0), (slice(None), -1), (0, slice(None)), (-1, slice(None)))):
        if empty[side] is not None:
            line = a[at]
            n = len(line)
            line[empty[side][(np.arange(n) * len(empty[side]) // n)], 3] = 0
    # A block of BC7 has one line of colours with alpha: with one colour only, its alpha comes out right.
    for side, blocks in enumerate(((slice(None), slice(0, 4)), (slice(None), slice((a.shape[1] - 1) // 4 * 4, None)),
                                   (slice(0, 4), slice(None)), (slice((a.shape[0] - 1) // 4 * 4, None), slice(None)))):
        if empty[side] is not None:
            strip = a[blocks]
            for i in range(0, max(strip.shape[:2]), 4):
                block = strip[i:i + 4] if side < 2 else strip[:, i:i + 4]
                if (block[..., 3] == 0).any():
                    weight = block[..., 3:] + 0.01
                    block[..., :3] = (block[..., :3] * weight).sum((0, 1)) / weight.sum()
    return a


CUT_LEVELS = 4      # four times the original, twice, the same, half


def levels(hd, empty=(None,) * 4, opaque=False):
    """The texture and its smaller versions down to about 4 texels, colour weighted by alpha unless it is OPAQUE, encoded."""
    out, a = [], hd.astype(np.float32)
    cut = len(np.unique(hd[..., 3].round())) > 1 and np.mean((hd[..., 3] < 16) | (hd[..., 3] > 239)) > 0.85
    share = np.mean(a[..., 3] > 127)
    while True:
        out.append(bc7(np.clip(np.round(clear_edges(a.copy(), empty)), 0, 255).astype(np.uint8)))
        h, w = a.shape[:2]
        if min(w, h) <= 4 or max(w, h) <= 8:
            return out
        # Poles, wire and leaves smaller than half the original turn into haze or go; the N64 has no smaller ones at all.
        if cut and len(out) >= CUT_LEVELS:
            return out
        w, h = max(1, w // 2), max(1, h // 2)
        weight = np.ones_like(a[..., 3:]) if opaque else a[..., 3:] + 1
        colour = resize(a[..., :3] * weight, w, h, Image.BOX) / resize(weight, w, h, Image.BOX)
        alpha = resize(a[..., 3:], w, h, Image.BOX)
        if cut and 0 < share < 1:           # leaves and fences keep as much of them as near by
            low, high = 1.0, 4.0            # never less: what is solid near by must not become glass further away
            for _ in range(10):
                middle = (low + high) / 2
                low, high = (middle, high) if np.mean(alpha * middle > 127) < share else (low, middle)
            alpha = np.clip(alpha * min(high, 2.0), 0, 255)
        a = np.concatenate([colour, alpha], 2)


def finish(work):
    job, cuts, folder = work
    hd = typeset(job.a, *job.typeface) if job.typeface else words(job.a) if job.number in WORDS else title(job.a) if job.number in TITLES and job.flat_alpha else job.read(folder)
    if job.battle:
        hd = job.battle.draw(hd, job.battle.original.read(folder))
    made = []
    for k, x, y, w, h, partial in cuts:
        s = SCALE
        data = levels(hd[y * s:(y + h) * s, x * s:(x + w) * s], job.empty_edges() if not job.name.startswith(('picture', 'battle')) and not job.opaque else (None,) * 4, job.opaque)
        made.append((k, w * s, h * s, len(data), partial, 1 + 'RCM'.index(job.wrap[0]) + 3 * 'RCM'.index(job.wrap[1]), b''.join(data)))
    return made


def main():
    if len(sys.argv) not in (6, 7):
        sys.exit(__doc__)
    rom, dumps, tool, work, output = sys.argv[1:6]
    old = read_pack(sys.argv[6]) if len(sys.argv) == 7 else {}
    rom = open(rom, 'rb').read()
    before, after = os.path.join(work, 'in'), os.path.join(work, 'out')
    os.makedirs(before, exist_ok=True)
    os.makedirs(after, exist_ok=True)
    jobs, taken, panels = [], set(), []

    def add(job, cuts):
        cuts = [c for c in {c[0]: c for c in cuts}.values() if c[0] not in taken]      # black tiles come many times
        taken.update(c[0] for c in cuts)
        if cuts:
            jobs.append((job, cuts, after))

    sets = {n: f for n, f in enumerate(fonts(rom), 1)}
    texts = [(n, glyphs, pages, {c: (c, sets[BIGGER[n]][1][k], x, y, w, h) for c, k, x, y, w, h in sets[BIGGER[n]][0]}
              if n in BIGGER else {}) for n, (glyphs, pages) in sets.items()]
    more = accents(dumps)
    texts += [(n, glyphs, pages, {}) for n, (glyphs, pages) in more.items()]
    taken.update(key(p) for _, _, pages, _ in texts for p in pages.values())
    for n, (glyphs, pages) in more.items():
        sets[n] = sets[n][0] + glyphs, {**sets[n][1], **pages}
    whole_pictures = []
    for n, (whole, tiles) in enumerate(list(pictures(rom)) + list(repainted(dumps))):
        full, battle = max(t.shape[0] for _, _, t in tiles), None
        if isinstance(whole, Battle):
            battle, whole = whole, whole.base
            # The game's picture is the one it differs least from.
            battle.original = min((j for j in whole_pictures if j.a.shape == whole.shape),
                                  key=lambda j: np.abs(j.a.astype(int) - whole).mean())
            glyphs, pages = sets[1]
            for c, k, x, y, w, h in glyphs:
                if chr(c) in 'ABXY':
                    o = outline(np.pad(pages[k][y:y + h, x:x + w, 3].astype(np.float32) / 255, 3))
                    seen = [np.where(o.max(i) > 0.5)[0] for i in (1, 0)]
                    battle.glyphs[chr(c)] = o[seen[0][0]:seen[0][-1] + 1, seen[1][0]:seen[1][-1] + 1]
        job = Job(f'picture{n:03}' if battle is None else f'battle{key(whole):016X}', whole, 'CC', 0.15)
        job.battle = battle
        whole_pictures.append(job)
        add(job,
            [(key(t), x, y, t.shape[1], t.shape[0], int(t.shape[0] < full)) for x, y, t in tiles])
    for name, whole, tiles in painted(dumps):
        add(Job(f'picture_{name}', whole, 'CC', 0.15),
            [(key(t), x, y, t.shape[1], t.shape[0], int(t.shape[0] < tiles[0][2].shape[0])) for x, y, t in tiles])
    for name in sorted(os.listdir(dumps)):
        m = re.fullmatch(r'([0-9A-F]{16})_(\d+)x(\d+)_([RCM]{2})_(-?\d+)\.rgba', name)
        if m is None or m[2] + m[3] == '5656' and name.endswith('_-1.rgba'):       # the minimap, redrawn all the time
            continue
        w, h = int(m[2]), int(m[3])
        texels = np.fromfile(os.path.join(dumps, name), np.uint8).reshape(h, w, 4)
        job = Job(m[1], texels, m[4], 0.6, int(m[5]) in SOFT)
        job.number = int(m[5])
        if job.number in OPAQUE:
            job.opaque, job.name = True, f'opaque{m[1]}'       # not the enlarged pictures of a run before OPAQUE
        if job.number < 0 and (w, h) in PAINTED_WORDS:
            job.number = min(WORDS)
        if job.number < 0 and (w, h) in PAINTED_LINES:
            n, lines = PAINTED_LINES[w, h]
            job.typeface = sets[n] + (lines,)
        if job.number in TYPESET:
            job.typeface = sets[TYPESET[job.number][0]] + (TYPESET[job.number][1],)
        if job.number in PANELS:
            panels.append((int(m[5]), job))
        add(job, [(int(m[1], 16), 0, 0, w, h, 0)])

    join(panels)
    if old:
        jobs = [j for j in jobs if any(c[0] not in old for c in j[1])]
        texts = [t for t in texts if any(key(p) not in old for p in t[2].values())]
    for job, _, _ in jobs:
        job.write(before)
    missing = [f for f in os.listdir(before) if not os.path.exists(os.path.join(after, f))]
    print(f'{len(texts)} fonts, {len(jobs)} pictures, {sum(len(c) for _, c, _ in jobs)} textures; {len(missing)} images to enlarge', flush=True)
    if missing:
        exe = os.path.join(tool, 'realesrgan-ncnn-vulkan')
        log = subprocess.run([exe, '-i', before, '-o', after, '-n', 'realesrgan-x4plus', '-s', '4', '-m', os.path.join(tool, 'models')],
                             stderr=subprocess.PIPE, text=True)
        if log.returncode != 0:
            sys.exit(log.stderr[-2000:])
    with ProcessPoolExecutor(max(1, (os.cpu_count() or 4) // 2)) as pool:
        text = pool.map(letters, texts)
        made = [t for part in pool.map(finish, jobs, chunksize=8) for t in part] + [t for part in text for t in part]
        made = sorted({**{t[0]: t for t in made}, **old}.values(), key=lambda t: t[0])
    at = 16 + 24 * len(made)
    with open(output, 'wb') as f:
        f.write(struct.pack('<8sII', b'BARHD01\0', len(made), 0))
        for k, w, h, n, partial, edges, data in made:
            f.write(struct.pack('<QIIHHBBH', k, at, len(data), w, h, n, partial, edges))
            at += len(data)
        for *_, data in made:
            f.write(data)
    print(f'{len(made)} textures, {at / 2**20:.1f} MB: {output}')


if __name__ == '__main__':
    main()
