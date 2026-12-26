#!/usr/bin/env python3
"""Draws all of Galaxy-Box's own art: logo, icons and button prompts.

    python3 tools/make_art.py            write the files into assets/
    python3 tools/make_art.py --check    fail if the files there don't match this script

    logo.png         1024x256, clear background, for loading art, the prep tool page and the README
    title_image.png  128x128, no alpha, the picture the dashboard shows for the game
    save_image.png   64x64, no alpha, the picture the dashboard shows for a save
    prompts.png      256x64, clear background, every button prompt; at most 256 colours, so it can be stored as P8
    prompts.h        where each prompt is in prompts.png
    game_prompts.png the controls that the game's own texts and layouts show, for looking at (card U07)
    game_prompts.h   the same for src/port/prompts.cpp, packed

Nothing here is traced or copied: every shape is a few numbers in this file.

The pixels must be the same on every system. Python's + - * / and math.sqrt are exact IEEE operations
everywhere, but math.sin, exp, ** and friends come from the system's C library and differ in the last bit,
so this file never calls them. Use the table functions below. No `random` either: use Noise.
"""

import argparse
import math
import struct
import sys
import zlib
from pathlib import Path

ASSETS = Path(__file__).resolve().parent.parent / "assets"
sqrt = math.sqrt

# ---------------------------------------------------------------- portable maths

PI = 3.141592653589793


def sincos(a):
    a -= int(a / (2 * PI)) * 2 * PI
    a /= 8.0
    a2 = a * a
    s = a * (1 - a2 / 6 * (1 - a2 / 20 * (1 - a2 / 42 * (1 - a2 / 72 * (1 - a2 / 110)))))
    c = 1 - a2 / 2 * (1 - a2 / 12 * (1 - a2 / 30 * (1 - a2 / 56 * (1 - a2 / 90 * (1 - a2 / 132)))))
    for _ in range(3):
        s, c = 2 * s * c, c * c - s * s
    return s, c


def ln(x):
    n = 0
    while x > 1.5:
        x /= 2
        n += 1
    while x < 0.75:
        x *= 2
        n -= 1
    y = (x - 1) / (x + 1)
    y2, term, total = y * y, y, 0.0
    for k in range(1, 30, 2):
        total += term / k
        term *= y2
    return 2 * total + n * 0.6931471805599453


class Noise:
    """A small integer generator, so stars land in the same place everywhere."""

    def __init__(self, seed):
        self.s = seed

    def __call__(self):
        self.s = (self.s * 1103515245 + 12345) & 0x7FFFFFFF
        return (self.s >> 8) / 8388608.0


def clamp(v):
    return 0.0 if v < 0.0 else 1.0 if v > 1.0 else v


def smooth(a, b, v):
    t = clamp((v - a) / (b - a))
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def rgb(h):
    return (h >> 16) / 255.0, (h >> 8 & 255) / 255.0, (h & 255) / 255.0


# ---------------------------------------------------------------- shapes, as signed distances (inside is negative)


class Poly:
    """Even-odd polygon made of one or more closed contours."""

    def __init__(self, *contours):
        self.edges = []
        for c in contours:
            for (ax, ay), (bx, by) in zip(c, c[1:] + c[:1]):
                ex, ey = bx - ax, by - ay
                if ex or ey:
                    self.edges.append((ax, ay, ex, ey, 1.0 / (ex * ex + ey * ey), by))
        xs = [p[0] for c in contours for p in c]
        ys = [p[1] for c in contours for p in c]
        self.box = min(xs), min(ys), max(xs), max(ys)

    def __call__(self, x, y):
        best, inside = 1e18, False
        for ax, ay, ex, ey, inv, by in self.edges:
            px, py = x - ax, y - ay
            t = (px * ex + py * ey) * inv
            t = 0.0 if t < 0.0 else 1.0 if t > 1.0 else t
            dx, dy = px - ex * t, py - ey * t
            d = dx * dx + dy * dy
            if d < best:
                best = d
            if (ay > y) != (by > y) and px < ex * py / ey:
                inside = not inside
        return -sqrt(best) if inside else sqrt(best)


class Round:
    """Rectangle with round corners. A circle is one whose radius is half its size."""

    def __init__(self, x0, y0, x1, y1, r):
        self.box = x0, y0, x1, y1
        self.r = r
        self.cx, self.cy = (x0 + x1) / 2, (y0 + y1) / 2
        self.hx, self.hy = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r

    def __call__(self, x, y):
        qx, qy = abs(x - self.cx) - self.hx, abs(y - self.cy) - self.hy
        ox, oy = max(qx, 0.0), max(qy, 0.0)
        return sqrt(ox * ox + oy * oy) + min(max(qx, qy), 0.0) - self.r


def circle(cx, cy, r):
    return Round(cx - r, cy - r, cx + r, cy + r, r)


class Union:
    def __init__(self, *shapes):
        self.shapes = shapes
        b = [s.box for s in shapes]
        self.box = min(v[0] for v in b), min(v[1] for v in b), max(v[2] for v in b), max(v[3] for v in b)

    def __call__(self, x, y):
        return min(s(x, y) for s in self.shapes)


def stroke(pts, w, closed=False):
    """A line of width w with sharp corners. Open ends are cut level: flat for steep lines, upright for shallow ones."""
    h, n = w / 2, len(pts)
    dirs = []
    for i in range(n if closed else n - 1):
        (ax, ay), (bx, by) = pts[i], pts[(i + 1) % n]
        dx, dy = bx - ax, by - ay
        k = sqrt(dx * dx + dy * dy)
        dirs.append((dx / k, dy / k))
    left, right = [], []
    for i, (x, y) in enumerate(pts):
        if closed or 0 < i < n - 1:
            (ax, ay), (bx, by) = dirs[i - 1], dirs[i]
            mx, my = -ay - by, ax + bx
            k = h / ((mx * -ay + my * ax) or 1e-9)
            ox, oy = mx * k, my * k
        else:
            dx, dy = dirs[0 if i == 0 else -1]
            ox, oy = (-h / dy, 0.0) if abs(dy) > abs(dx) * 0.6 else (0.0, h / dx)
        left.append((x + ox, y + oy))
        right.append((x - ox, y - oy))
    return Poly(left, right) if closed else Poly(left + right[::-1])


def glyph(ch, x, y, w, h, t):
    """Our own capital letters: straight strokes and 45 degree corners. Returns a shape."""
    l, r, a, b = x + t / 2, x + w - t / 2, y + t / 2, y + h - t / 2
    m, mid, y1, x1 = x + w / 2, y + h / 2, y + h, x + w
    c = min(w, h) * 0.24
    if ch == "A":
        i = t * 0.62  # keeps the feet inside the box
        q = y + h * 0.68
        k = (x + i - m) / h
        return Union(stroke([(m - t * 0.12, y), (x + i, y1)], t * 1.06), stroke([(m + t * 0.12, y), (x1 - i, y1)], t * 1.06),
                     stroke([(m + k * h * 0.6, q), (m - k * h * 0.6, q)], t * 0.9))
    if ch == "B":
        mid -= h * 0.02
        d = c * 0.8
        return Union(stroke([(l, a), (r - d - t * .15, a), (r - t * .15, a + d), (r - t * .15, mid - d), (r - d - t * .15, mid), (l, mid)], t, True),
                     stroke([(l, mid), (r - d, mid), (r, mid + d), (r, b - d), (r - d, b), (l, b)], t, True))
    if ch == "C":
        return stroke([(r, a + c * 1.5), (r, a + c), (r - c, a), (l + c, a), (l, a + c), (l, b - c), (l + c, b), (r - c, b), (r, b - c),
                       (r, b - c * 1.5)], t)
    if ch == "K":
        i = t * 0.7
        return Union(stroke([(l, y), (l, y1)], t), stroke([(x1 - i, y), (l + t * .3, mid + t * .4)], t * 1.1),
                     stroke([(l + t * .9, mid - t * .3), (x1 - i, y1)], t * 1.1))
    if ch == "L":
        return stroke([(l, y), (l, b), (x1, b)], t)
    if ch == "R":
        q = y + int(h * 0.65 + 0.5) - t / 2
        c = min(c, (q - a) * 0.42)
        return Union(stroke([(l, y1), (l, a), (r - c, a), (r, a + c), (r, q - c), (r - c, q), (l, q)], t),
                     stroke([(x + w * 0.52, q), (x1 - t * .55, y1)], t * 1.1))
    if ch == "S":
        return stroke([(x1 - t * .2, a), (l + c, a), (l, a + c), (l, mid - c), (l + c, mid), (r - c, mid), (r, mid + c), (r, b - c),
                       (r - c, b), (x + t * .2, b)], t)
    if ch == "T":
        return Union(stroke([(x, a), (x1, a)], t), stroke([(m, a), (m, y1)], t))
    if ch == "X":
        i = t * 0.65
        return Union(stroke([(x + i, y), (x1 - i, y1)], t * 1.05), stroke([(x1 - i, y), (x + i, y1)], t * 1.05))
    if ch == "Y":
        i, q = t * 0.65, y + h * 0.55
        return Union(stroke([(x + i, y), (m, q)], t * 1.05), stroke([(x1 - i, y), (m, q)], t * 1.05), stroke([(m, q - t * .4), (m, y1)], t))
    if ch == "-":
        return stroke([(x, mid), (x1, mid)], t)
    raise KeyError(ch)


def word_glyph(ch, x, y, w, h, t):
    """The wordmark's letters. Round letters become the outline of the cube seen corner-on."""
    l, r, a, b = x + t / 2, x + w - t / 2, y + t * 0.58, y + h - t * 0.58
    m, mid, k = x + w / 2, y + h / 2, (w - t) / 2 * 0.57735
    if ch == "O":
        return stroke([(m, a), (r, a + k), (r, b - k), (m, b), (l, b - k), (l, a + k)], t, True)
    if ch == "G":
        return stroke([(r, a + k + t * .55), (r, a + k), (m, a), (l, a + k), (l, b - k), (m, b), (r, b - k), (r, mid + t * .1), (m, mid + t * .1)], t)
    if ch == "A":
        q = y + h * 0.66
        return Union(stroke([(l, y + h), (l, a + k), (m, a), (r, a + k), (r, y + h)], t), stroke([(l, q), (r, q)], t * 0.9))
    return glyph(ch, x, y, w, h, t)


# ---------------------------------------------------------------- canvas and PNG


class Canvas:
    """Float pixels, colour multiplied by alpha."""

    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = [[0.0, 0.0, 0.0, 0.0] for _ in range(w * h)]

    def fill(self, shape, colour, grow=0.0, alpha=1.0):
        """colour is (r, g, b) or a function of x, y. grow moves the edge outward."""
        x0, y0, x1, y1 = shape.box
        g, fn = grow + 1, callable(colour)
        for y in range(max(0, int(y0 - g)), min(self.h, int(y1 + g) + 1)):
            for x in range(max(0, int(x0 - g)), min(self.w, int(x1 + g) + 1)):
                cov = 0.5 + grow - shape(x + 0.5, y + 0.5)
                if cov > 0.0:
                    c = colour(x + 0.5, y + 0.5) if fn else colour
                    self.over(x, y, c, (cov if cov < 1.0 else 1.0) * alpha)

    def over(self, x, y, c, a):
        p = self.px[y * self.w + x]
        k = 1.0 - a
        p[0], p[1], p[2], p[3] = c[0] * a + p[0] * k, c[1] * a + p[1] * k, c[2] * a + p[2] * k, a + p[3] * k

    def add(self, x, y, c, k):
        """Light: brightens what is there, and shows up where nothing is."""
        p = self.px[y * self.w + x]
        r, g, b = c[0] * k, c[1] * k, c[2] * k
        p[0], p[1], p[2] = p[0] + r, p[1] + g, p[2] + b
        p[3] += clamp(max(r, g, b)) * (1 - p[3])

    def glint(self, cx, cy, r, c, k):
        for y in range(max(0, int(cy - r - 1)), min(self.h, int(cy + r + 2))):
            for x in range(max(0, int(cx - r - 1)), min(self.w, int(cx + r + 2))):
                dx, dy = x + 0.5 - cx, y + 0.5 - cy
                f = 1 - (dx * dx + dy * dy) / (r * r)
                if f > 0:
                    self.add(x, y, c, k * f * f)

    def rgba(self, palette=False):
        """palette: round to steps coarse enough that the button atlas fits in 256 colours."""
        out = bytearray()
        for r, g, b, a in self.px:
            a = clamp(a)
            q = int(a * 255 + 0.5)
            if not q:
                out += b"\0\0\0\0"
                continue
            if palette:
                q = int(a * 15 + 0.5) * 17
                out += bytes(int(clamp(v / a) * 25 + 0.5) * 51 // 5 for v in (r, g, b)) + bytes((q,)) if q else b"\0\0\0\0"
                continue
            out += bytes((int(clamp(r / a) * 255 + 0.5), int(clamp(g / a) * 255 + 0.5), int(clamp(b / a) * 255 + 0.5), q))
        return bytes(out)


def png_encode(w, h, rgba):
    rows = bytearray()
    for y in range(h):
        row = rgba[y * w * 4:(y + 1) * w * 4]
        rows.append(1)  # filter: difference from the pixel to the left
        rows += bytes((v - p) & 255 for v, p in zip(row, b"\0\0\0\0" + row))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def png_decode(data):
    """Reads back only what png_encode writes. Returns (w, h, rgba)."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, w, h, idat = 8, 0, 0, b""
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, *fmt = struct.unpack(">IIBBBBB", body)
            if fmt != [8, 6, 0, 0, 0]:
                raise ValueError("not a PNG this script wrote")
        elif kind == b"IDAT":
            idat += body
        pos += n + 12
    raw, out = zlib.decompress(idat), bytearray()
    if len(raw) != h * (w * 4 + 1):
        raise ValueError("wrong size")
    for y in range(h):
        row = bytearray(raw[y * (w * 4 + 1):(y + 1) * (w * 4 + 1)])
        if row[0] != 1:
            raise ValueError("not a PNG this script wrote")
        del row[0]
        for i in range(4, len(row)):
            row[i] = (row[i] + row[i - 4]) & 255
        out += row
    return w, h, bytes(out)


# ---------------------------------------------------------------- the mark: a dark cube cracking open into a galaxy

GREEN = (0.16, 1.0, 0.38)
LIME = (0.62, 1.0, 0.42)
GOLD = (1.0, 0.86, 0.48)
WHITE = (1.0, 0.98, 0.90)
S60 = 0.8660254037844386


class Mark:
    """Units: the closed cube is a hexagon of radius 1 around 0,0. `line` thickens the light for small sizes."""

    GAP = 0.085

    def __init__(self, line=1.0, stars=150):
        self.line, self.count = line, stars
        g = self.GAP
        # one face, pointing up, with its near corner broken off; the other two are the same turned by 120 degrees,
        # each with its own break so it doesn't look like a flower
        breaks = ([(0.38, -0.2194), (0.27, -0.27), (0.21, -0.40), (0.06, -0.36), (-0.05, -0.46), (-0.16, -0.33), (-0.34, -0.1963)],
                  [(0.35, -0.2021), (0.24, -0.35), (0.12, -0.36), (-0.02, -0.45), (-0.13, -0.35), (-0.25, -0.34), (-0.37, -0.2136)],
                  [(0.37, -0.2136), (0.26, -0.31), (0.16, -0.44), (0.03, -0.37), (-0.11, -0.42), (-0.21, -0.30), (-0.35, -0.2021)])
        self.faces = []
        for k, (brk, base) in enumerate(zip(breaks, (rgb(0x1D3329), rgb(0x0C1713), rgb(0x12211B)))):
            s, c = sincos(2 * PI * k / 3)
            pts = [(-S60, -0.5), (0.0, -1.0), (S60, -0.5)] + brk
            self.faces.append((Poly([(x * c - (y - g) * s, x * s + (y - g) * c) for x, y in pts]), base))
        e = 1 + g * 0.55
        self.hull = Poly([(0, -e), (S60 * e, -e / 2), (S60 * e, e / 2), (0, e), (-S60 * e, e / 2), (-S60 * e, -e / 2)])
        # the angle each arm has turned through, by radius
        self.turn = [sincos(3 * (1.02 * ln(max(i, 3) / 256.0 / 0.30))) for i in range(400)]

    def galaxy(self, x, y, r):
        """Light of the spiral at a point: strength and colour."""
        if r > 1.0:
            return 0.0, GREEN
        c, s = (x / r, y / r) if r > 1e-9 else (1.0, 0.0)
        c3, s3 = 4 * c * c * c - 3 * c, 3 * s - 4 * s * s * s
        ts, tc = self.turn[int(r * 256)]
        # +s3 at the bottom of the picture is -1, which puts the arms' roots in the three gaps
        wave = 0.5 - 0.5 * (s3 * tc - c3 * ts)
        w2 = wave * wave
        arm = w2 * (0.4 + 0.6 * wave) * smooth(1.02, 0.5, r) * smooth(0.0, 0.16, r)
        core = 1 / (1 + (r / 0.15) * (r / 0.15))
        core = core * core * 1.9
        disc = 0.22 * smooth(0.6, 0.1, r)
        t = r / 0.95
        col = mix(WHITE, GOLD, smooth(0.0, 0.22, t)) if t < 0.22 else mix(GOLD, LIME, smooth(0.22, 0.5, t)) if t < 0.5 else mix(LIME, GREEN, smooth(0.5, 0.95, t))
        return arm * 1.15 + core + disc, col

    def shade(self, x, y, px):
        """Colour (times alpha) and alpha at a point, for pixels px wide."""
        r = sqrt(x * x + y * y)
        near, which = 1e9, None
        for f, base in self.faces:
            d = f(x, y)
            if d < near:
                near, which = d, base
        heat = clamp(1.25 - r)
        glow = mix(GREEN, LIME, smooth(0.6, 0.1, r))
        # inside of the cube, seen through the gaps
        a = clamp(0.5 - self.hull(x, y) / px)
        # brightest along the middle of each gap
        t = min(abs(x) if y > 0 else 9.0, abs(x * 0.5 + y * S60) if x > 0 else 9.0, abs(-x * 0.5 + y * S60) if x < 0 else 9.0)
        t /= 0.075 * self.line
        lit = (0.16 * smooth(0.7, 0.2, r) + (0.25 + 0.75 * heat) / (1 + t * t) * smooth(0.12, 0.42, r)) * a
        col = [glow[0] * lit, glow[1] * lit, glow[2] * lit]
        # light spilling out around the cube
        if near > 0 and a < 1:
            sp = clamp(1 - near / 0.24)
            sp = sp * sp * 0.34
            col = [v + g * sp * (1 - a) for v, g in zip(col, GREEN)]
            a += sp * (1 - a)
        cov = clamp(0.5 - near / px)
        if cov:
            inn = max(-near, 0.0)
            w = 0.020 * self.line
            rim = clamp(0.5 - (inn - w) / px) * (0.50 + 0.6 * heat) * (0.45 + 0.55 * smooth(0.40, 0.62, r))
            q = inn / (0.055 * self.line)
            rim += 0.30 * heat / (1 + q * q)
            shine = 0.10 * heat * heat
            for i in range(3):
                col[i] = col[i] * (1 - cov) + cov * (which[i] * (0.75 + 0.5 * heat) + GREEN[i] * shine + glow[i] * rim)
            a = a * (1 - cov) + cov
        k, gc = self.galaxy(x, y, r)
        k *= 0.96
        # screen, not add, so the arms stay coloured where they cross bright edges
        for i in range(3):
            v = gc[i] * k
            col[i] = 1 - (1 - clamp(col[i])) * (1 - clamp(v)) if a >= 1 else col[i] + v
        a += clamp(k) * (1 - a)
        return col, a

    def draw(self, cv, cx, cy, size):
        """size: pixels per unit."""
        reach = int(size * 1.34) + 1
        px = 1.0 / size
        for y in range(max(0, int(cy) - reach), min(cv.h, int(cy) + reach)):
            for x in range(max(0, int(cx) - reach), min(cv.w, int(cx) + reach)):
                c, a = self.shade((x + 0.5 - cx) * px, (y + 0.5 - cy) * px, px)
                if a > 0.002:
                    p = cv.px[y * cv.w + x]
                    k = 1 - a
                    p[0], p[1], p[2], p[3] = c[0] + p[0] * k, c[1] + p[1] * k, c[2] + p[2] * k, a + p[3] * k
        self.stars(cv, cx, cy, size)

    def stars(self, cv, cx, cy, size):
        """Loose stars along the arms."""
        rnd = Noise(77)
        for i in range(self.count):
            r = 0.16 + 0.80 * rnd()
            ts, tc = self.turn[int(r * 256)]
            # the arm's angle at r, from the table's 3x angle, found by walking: cheap and exact enough
            best, ang = -9.0, 0.0
            for j in range(40):
                s, c = sincos(2 * PI * j / 120)
                s3, c3 = 3 * s - 4 * s * s * s, 4 * c * c * c - 3 * c
                v = -(s3 * tc - c3 * ts)
                if v > best:
                    best, ang = v, 2 * PI * j / 120
            ang += 2 * PI * (i % 3) / 3 + (rnd() - rnd()) * 0.34
            s, c = sincos(ang)
            m = rnd()
            cv.glint(cx + c * r * size, cy + s * r * size, size * (0.010 + 0.017 * m * m) + 0.3, mix(WHITE, LIME, r), 0.35 + 0.55 * m)


# ---------------------------------------------------------------- pictures


def make_logo():
    cv = Canvas(1024, 256)
    Mark().draw(cv, 130, 128, 98)
    x, y, h, t = 264.0, 82.0, 92.0, 17.0
    widths = {"L": 56, "-": 30, "X": 74, "Y": 74, "B": 64}
    letters = []
    for ch in "GALAXY-BOX":
        w = widths.get(ch, 68)
        letters.append(word_glyph(ch, x, y, w, h, t))
        x += w + {"L": 5, "A": 9, "X": 9}.get(ch, 11)
    left, right = letters[0].box[0], letters[-1].box[2]
    for s in letters:  # a dark edge keeps it readable on a bright page
        cv.fill(s, rgb(0x06140D), grow=5.0)

    def paint(px, py):
        u = (px - left) / (right - left)
        c = mix(WHITE, GOLD, smooth(0.0, 0.45, u)) if u < 0.45 else mix(GOLD, rgb(0x54F07A), smooth(0.45, 0.8, u))
        return mix(c, (1.0, 1.0, 1.0), 0.35 * clamp(1 - (py - y) / h * 1.6))

    for s in letters:
        cv.fill(s, paint)
    return cv


def make_icon(n):
    cv = Canvas(n, n)
    top, low = rgb(0x0A2018), rgb(0x010403)
    for y in range(n):
        for x in range(n):
            dx, dy = (x + 0.5) / n - 0.5, (y + 0.5) / n - 0.5
            cv.px[y * n + x][:] = list(mix(top, low, smooth(0.1, 0.62, sqrt(dx * dx + dy * dy)))) + [1.0]
    rnd = Noise(5)
    for _ in range(46 if n > 64 else 16):
        cv.glint(rnd() * n, rnd() * n, 0.8 + 0.7 * rnd(), mix(WHITE, GREEN, 0.5 * rnd()), 0.25 + 0.5 * rnd())
    small = n <= 64
    Mark(line=1.7 if small else 1.25, stars=0 if small else 60).draw(cv, n / 2, n / 2, n * 0.435)
    return cv


# ---------------------------------------------------------------- button prompts

INK = rgb(0x080808)
PALE = rgb(0xF7F7F7)
STEEL = rgb(0x505050)
LIT = rgb(0x5CF07E)

ATLAS_W, ATLAS_H, ROW = 256, 64, 32


def shaded(c, y0, y1):
    """A gentle top-to-bottom shade, in 4 steps so the atlas stays within 256 colours."""
    steps = [mix(c, (1.0, 1.0, 1.0), 0.16), mix(c, (1.0, 1.0, 1.0), 0.06), c, mix(c, (0.0, 0.0, 0.0), 0.12)]
    return lambda x, y: steps[min(3, max(0, int((y - y0) * 4 / (y1 - y0))))]


def button(cv, x, colour, ring=INK, letter=None, ink=PALE):
    s = circle(x + 13.5, 16, 13.0)
    cv.fill(s, INK)
    if ring is not INK:
        cv.fill(s, ring, grow=-1.0)
        cv.fill(s, INK, grow=-2.6)
    cv.fill(s, shaded(colour, 4, 28), grow=-1.6 if ring is INK else -2.6)
    if letter:
        cv.fill(glyph(letter, x + 7.5, 9, 12, 14, 3.0), ink)


def plate(c, s):
    """The grey key that triggers, Start and Back are drawn on."""
    c.fill(s, INK, grow=0.5)
    c.fill(s, rgb(0xB3B3B3), grow=-0.6)
    c.fill(s, shaded(STEEL, s.box[1], s.box[3]), grow=-2.0)


def make_prompts():
    """Returns the atlas and {name: (x0, y0, x1, y1)} in pixels. A mirrored picture has its corners swapped."""
    cv, rects = Canvas(ATLAS_W, ATLAS_H), {}
    pos = [0, 0]

    def cell(name, w):
        if pos[0] + w > ATLAS_W:
            pos[0], pos[1] = 0, pos[1] + ROW
        x, y = pos
        pos[0] += w
        rects[name] = (x, y, x + w, y + ROW)
        sub = Canvas(w, ROW)
        cells.append((sub, x, y))
        return sub

    cells = []
    button(cell("A", 28), 0, rgb(0x2C9A35), letter="A")
    button(cell("B", 28), 0, rgb(0xCB332C), letter="B")
    button(cell("X", 28), 0, rgb(0x2B63D0), letter="X")
    button(cell("Y", 28), 0, rgb(0xF0BE22), letter="Y", ink=INK)
    button(cell("BLACK", 28), 0, rgb(0x202020), ring=rgb(0xC8C8C8))
    button(cell("WHITE", 28), 0, rgb(0xEEEEEE))

    for name, ch in (("LTRIGGER", "L"), ("RTRIGGER", "R")):
        c = cell(name, 28)
        pts = [(2, 30), (2, 11), (5, 5), (11, 2), (25, 2), (25, 30)]
        if ch == "R":
            pts = [(27 - x, y) for x, y in pts]
        s = Poly([(float(x), float(y)) for x, y in pts])
        plate(c, s)
        c.fill(glyph(ch, 8.0, 10, 11, 14, 3.0), PALE)

    def dpad(c, lit):
        s = Poly([(9.0, 3.0), (18.0, 3.0), (18.0, 12.0), (27.0 - .5, 12.0), (26.5, 21.0), (18.0, 21.0), (18.0, 30.0 - .5), (9.0, 29.5),
                  (9.0, 21.0), (.5, 21.0), (.5, 12.0), (9.0, 12.0)])
        c.fill(s, INK, grow=0.5)
        c.fill(s, PALE if not lit else STEEL, grow=-1.2)
        if lit == "up":
            c.fill(Poly([(9.0, 3.0), (18.0, 3.0), (18.0, 13.0), (13.5, 16.5), (9.0, 13.0)]), LIT, grow=-1.2)
        elif lit == "left":
            c.fill(Poly([(.5, 12.0), (10.0, 12.0), (13.5, 16.5), (10.0, 21.0), (.5, 21.0)]), LIT, grow=-1.2)

    dpad(cell("DPAD", 28), None)
    dpad(cell("DPAD_UP", 28), "up")
    dpad(cell("DPAD_LEFT", 28), "left")

    for name, ch in (("LSTICK", "L"), ("RSTICK", "R")):
        c = cell(name, 28)
        c.fill(circle(13.5, 16, 13.0), INK)
        c.fill(circle(13.5, 16, 13.0), STEEL, grow=-1.4)
        c.fill(circle(13.5, 16, 9.6), INK)
        c.fill(circle(13.5, 16, 9.6), PALE, grow=-1.0)
        c.fill(glyph(ch, 9.0, 11, 9, 10, 2.6), INK)
    for name, ch in (("LSTICK_CLICK", "L"), ("RSTICK_CLICK", "R")):
        c = cell(name, 28)
        c.fill(circle(13.5, 20, 11.0), INK)
        c.fill(circle(13.5, 20, 11.0), LIT, grow=-1.4)
        c.fill(glyph(ch, 9.0, 15, 9, 10, 2.6), INK)
        arrow = Poly([(7.0, 2.0), (20.0, 2.0), (13.5, 9.0)])
        c.fill(arrow, INK, grow=1.0)
        c.fill(arrow, LIT, grow=-0.6)

    for name in ("START", "BACK"):
        c = cell(name, 44)
        s = Round(0.5, 6.5, 41.5, 25.5, 6.0)
        plate(c, s)
        gw, gap = (6, 1) if name == "START" else (7, 2)
        x = 4.0
        for ch in name:
            c.fill(glyph(ch, x, 11, gw, 10, 2.0), PALE)
            x += gw + gap

    for sub, x, y in cells:
        for j in range(ROW):
            cv.px[(y + j) * ATLAS_W + x:(y + j) * ATLAS_W + x + sub.w] = sub.px[j * sub.w:(j + 1) * sub.w]
    x0, y0, x1, y1 = rects["DPAD_UP"]
    rects["DPAD_DOWN"] = (x0, y1, x1, y0)
    x0, y0, x1, y1 = rects["DPAD_LEFT"]
    rects["DPAD_RIGHT"] = (x1, y0, x0, y1)
    return cv, rects


HEADER = """\
/* Written by tools/make_art.py. Do not edit.
 *
 * Where each button prompt is in assets/prompts.png, in pixels: P(name, x0, y0, x1, y1).
 * Corners are given as they appear on screen, so x0 > x1 or y0 > y1 means the picture is mirrored: use them as texture
 * coordinates as they are, and take the absolute difference for the size. Draw at 1:1 on a 640x480 screen, with alpha
 * blending. The last column and row of each picture are clear, so filtering can't pick up its neighbour.
 *
 * This is a list, not a table, so including it costs no memory. Make one table, in one file.
 */
#ifndef GXB_ASSETS_PROMPTS_H
#define GXB_ASSETS_PROMPTS_H

#define GXB_PROMPTS_WIDTH %d
#define GXB_PROMPTS_HEIGHT %d

#define GXB_PROMPT_LIST(P) \\
%s

enum GxbPrompt {
#define GXB_PROMPT_ENUM(name, x0, y0, x1, y1) GXB_PROMPT_##name,
    GXB_PROMPT_LIST(GXB_PROMPT_ENUM)
#undef GXB_PROMPT_ENUM
    GXB_PROMPT_COUNT
};

#endif
"""


# ---------------------------------------------------------------- the game's own prompts (U07)

FACE = {"A": 0x2C9A35, "B": 0xCB332C, "X": 0x2B63D0}  # as in make_prompts()
GREY = rgb(0xDDDDDD)


def lit(c, y0, y1):
    """From light above to the full color below, in 6 steps, so that it packs well."""
    steps = [mix(mix(c, (1.0, 1.0, 1.0), 0.45), c, i / 5.0) for i in range(6)]
    return lambda x, y: steps[min(5, max(0, int((y - y0) * 6 / (y1 - y0))))]


def key(cv, shape, colour, y0, y1, line=2.0):
    cv.fill(shape, INK)
    cv.fill(shape, lit(colour, y0, y1), grow=-line)


def round_button(n, letter, down=False):
    """A face button from the front. Pressed, it is darker and lies in a green ring."""
    cv, m, r = Canvas(n, n), n / 2.0, n / 2.0 - 1.0
    face = rgb(FACE[letter])
    if down:
        cv.fill(circle(m, m, r), INK)
        cv.fill(circle(m, m, r), LIT, grow=-1.4)
        r -= 4.5
        face = mix(face, INK, 0.25)
    key(cv, circle(m, m, r), face, m - r, m + r, 2.0 if n < 40 else 2.6)
    h = r * 1.0
    cv.fill(glyph(letter, m - h * 0.45, m - h / 2, h * 0.9, h, h * 0.23), PALE)
    return cv


def start_button():
    cv, word = Canvas(30, 30), "START"
    key(cv, Round(0.0, 6.0, 30.0, 24.0, 6.0), GREY, 6, 24, 1.6)
    for i, ch in enumerate(word):
        cv.fill(glyph(ch, 3.2 + i * 4.9, 11, 4.0, 8, 1.4), INK)
    return cv


def trigger(letter):
    cv = Canvas(30, 30)
    pts = [(1, 28), (1, 11), (4, 5), (10, 2), (27, 2), (27, 28)]
    if letter == "R":
        pts = [(30 - x, y) for x, y in pts]
    key(cv, Poly([(float(x), float(y)) for x, y in pts]), GREY, 2, 28)
    x = 10.5 if letter == "L" else 9.0
    cv.fill(glyph(letter, x, 8.5, 11, 14, 2.4), INK)
    return cv


def small_stick(letter):
    """From slightly above: the cap on its foot."""
    cv = Canvas(30, 30)
    key(cv, Round(4.0, 19.0, 26.0, 29.0, 5.0), STEEL, 19, 29, 1.6)
    cv.fill(Round(11.0, 14.0, 19.0, 25.0, 2.0), INK)
    key(cv, circle(15.0, 11.0, 10.8), GREY, 0, 22)
    cv.fill(glyph(letter, 10.8, 5.8, 8.4, 10.4, 1.9), INK)
    return cv


def pad_shape(k, x, y):
    """The outline of a pad with two grips, 100 wide before it is made k times as big. It is no particular one."""
    half = [(50, 8), (66, 8), (72, 4), (84, 5), (92, 12), (97, 28), (100, 48), (98, 62), (91, 67), (83, 64), (75, 54), (67, 47), (50, 46)]
    pts = half + [(100 - a, b) for a, b in reversed(half[1:-1])]
    # Two rounds of cutting corners
    for _ in range(2):
        pts = [q for (ax, ay), (bx, by) in zip(pts, pts[1:] + pts[:1])
               for q in ((ax * 0.75 + bx * 0.25, ay * 0.75 + by * 0.25), (ax * 0.25 + bx * 0.75, ay * 0.25 + by * 0.75))]
    return Poly([(x + a * k, y + b * k) for a, b in pts])


def draw_pad(cv, k, x, y, line, small):
    def spot(cx, cy, r, c, edge=1.0):
        cv.fill(circle(x + cx * k, y + cy * k, r * k), INK)
        cv.fill(circle(x + cx * k, y + cy * k, r * k), c, grow=-edge)
    body = pad_shape(k, x, y)
    key(cv, body, GREY, body.box[1], body.box[3], line)
    if small:
        spot(24, 24, 11, STEEL)
        spot(76, 24, 11, rgb(FACE["A"]))
        return
    spot(22, 23, 10, STEEL, 1.2)
    spot(22, 23, 6.5, PALE)
    spot(64, 38, 8, STEEL, 1.2)
    spot(64, 38, 5, PALE)
    cross = [(33, 34), (37, 34), (37, 38), (41, 38), (41, 42), (37, 42), (37, 46), (33, 46), (33, 42), (29, 42), (29, 38), (33, 38)]
    cv.fill(Poly([(x + a * k, y + (b - 3) * k) for a, b in cross]), INK)
    for cx, cy, c in ((78, 31, FACE["A"]), (87, 23, FACE["B"]), (69, 23, FACE["X"]), (78, 15, 0xF0BE22)):
        spot(cx, cy, 4.6, rgb(c))
    for cx in (43, 57):
        cv.fill(Round(x + (cx - 3) * k, y + 22 * k, x + (cx + 3) * k, y + 25 * k, 1.5 * k), INK)


def make_game_prompts():
    """[(name, canvas)], in the order of src/port/prompts.cpp's enum. The first ones are 30x30, where the font's own have their ink."""
    pad = Canvas(30, 30)
    draw_pad(pad, 0.3, 0.0, 4.0, 1.6, True)
    out = [("A", round_button(30, "A")), ("B", round_button(30, "B")), ("X", round_button(30, "X")), ("RTRIGGER", trigger("R")), ("LTRIGGER", trigger("L")),
           ("LSTICK", small_stick("L")), ("RSTICK", small_stick("R")), ("START", start_button()),
           ("PAD", pad)]
    big = Canvas(100, 67)
    draw_pad(big, 1.0, 0.0, -2.0, 2.0, False)
    out += [("BIG_PAD", big), ("BIG_A", round_button(48, "A")), ("BIG_A_DOWN", round_button(40, "A", True)),
            ("BIG_X", round_button(48, "X")), ("BIG_X_DOWN", round_button(40, "X", True))]
    well = Canvas(48, 48)
    key(well, circle(24.0, 24.0, 23.0), STEEL, 1, 47, 2.6)
    well.fill(circle(24.0, 24.0, 13.0), INK)
    cap = Canvas(32, 32)
    key(cap, circle(16.0, 16.0, 15.0), GREY, 1, 31, 2.6)
    cap.fill(glyph("L", 11.5, 9.0, 10, 14, 3.4), INK)
    arrow = Canvas(16, 16)
    s = Poly([(1.0, 8.0), (13.0, 1.0), (13.0, 15.0)])
    arrow.fill(s, INK, grow=0.8)
    arrow.fill(s, LIT, grow=-1.4)
    out += [("WELL", well), ("CAP", cap), ("ARROW", arrow)]
    for name, n in (("RING", 26), ("RING_SMALL", 16)):  # around what is used on the pad
        ring = Canvas(n, n)
        outer, inner = circle(n / 2, n / 2, n / 2 - 1.0), circle(n / 2, n / 2, n / 2 - 3.6)
        for y in range(n):
            for x in range(n):
                cov = min(clamp(0.5 - outer(x + 0.5, y + 0.5)), clamp(0.5 + inner(x + 0.5, y + 0.5)))
                if cov > 0:
                    ring.over(x, y, LIT, cov)
        out.append((name, ring))
    return out


def yaz0(data):
    """The longest match at each place, the nearest if there are several. src/sdk/dvd/archive.h unpacks it."""
    out, at = bytearray(b"Yaz0" + struct.pack(">I", len(data)) + bytes(8)), 0
    while at < len(data):
        place, flags = len(out), 0
        out.append(0)
        for bit in range(7, -1, -1):
            if at >= len(data):
                break
            best, back = 0, 0
            for d in range(1, min(at, 4096) + 1):
                n = 0
                while n < 273 and at + n < len(data) and data[at + n] == data[at + n - d]:
                    n += 1
                if n > best:
                    best, back = n, d
            if best < 3:
                flags |= 1 << bit
                out.append(data[at])
                at += 1
                continue
            word = back - 1
            if best < 18:
                out += bytes(((best - 2) << 4 | word >> 8, word & 255))
            else:
                out += bytes((word >> 8, word & 255, best - 18))
            at += best
        out[place] = flags
    return bytes(out)


GAME_HEADER = """\
/* Written by tools/make_art.py. Do not edit.
 *
 * The controls that the game's own texts and layouts show, see src/port/prompts.cpp; assets/game_prompts.png has them for looking at.
 * P(name, width, height, bytes when packed). The pictures follow each other in that order, in rows, a byte a texel: a number in the table
 * of colors, which are A4R4G4B4. Each piece of at most GXB_GAME_PROMPT_PIECE texels is a Yaz0 file of its own, on whole rows, with its size
 * in two bytes before it. */
#ifndef GXB_ASSETS_GAME_PROMPTS_H
#define GXB_ASSETS_GAME_PROMPTS_H

#define GXB_GAME_PROMPT_PIECE %d

#define GXB_GAME_PROMPT_LIST(P) \\
%s

#define GXB_GAME_PROMPT_COLORS \\
%s

#define GXB_GAME_PROMPT_BYTES \\
%s

#endif
"""
PIECE = 2048


def pack_game_prompts(pictures):
    """The header's text, and one canvas with all of them."""
    colours, rows, packed = {(0, 0, 0, 0): 0}, [], bytearray()
    x, y, high, places = 0, 0, 0, []
    for name, cv in pictures:
        indices, px = bytearray(), cv.rgba()
        for i in range(0, len(px), 4):
            a = (px[i + 3] * 5 + 127) // 255 * 3    # few steps, for few colors
            n = 15 if a == 15 else 5
            c = (*((v * n + 127) // 255 * 15 // n for v in px[i:i + 3]), a) if a else (0, 0, 0, 0)
            n = colours.setdefault(c, len(colours))
            if n > 255:
                raise ValueError("more than 256 colors")
            indices.append(n)
        start, step = len(packed), PIECE // cv.w * cv.w
        for i in range(0, len(indices), step):
            piece = yaz0(bytes(indices[i:i + step]))
            packed += struct.pack("<H", len(piece)) + piece
        rows.append("    P(%s, %d, %d, %d)" % (name, cv.w, cv.h, len(packed) - start))
        if x + cv.w > 256:
            x, y, high = 0, y + high, 0
        places.append((cv, x, y))
        x, high = x + cv.w, max(high, cv.h)
    sheet = Canvas(256, y + high)
    for cv, x, y in places:
        for j in range(cv.h):
            sheet.px[(y + j) * 256 + x:(y + j) * 256 + x + cv.w] = cv.px[j * cv.w:(j + 1) * cv.w]

    def lines(numbers, form, across):
        return " \\\n".join("    " + ", ".join(form % n for n in numbers[i:i + across]) + ("," if i + across < len(numbers) else "")
                            for i in range(0, len(numbers), across))
    argb = [a << 12 | r << 8 | g << 4 | b for r, g, b, a in colours]
    return GAME_HEADER % (PIECE, " \\\n".join(rows), lines(argb, "0x%04X", 14), lines(packed, "%d", 28)), sheet


def make_all():
    """{file name: (w, h, rgba) or text}"""
    out = {}
    for name, cv in (("logo.png", make_logo()), ("title_image.png", make_icon(128)), ("save_image.png", make_icon(64))):
        out[name] = cv.w, cv.h, cv.rgba()
    cv, rects = make_prompts()
    out["prompts.png"] = cv.w, cv.h, cv.rgba(palette=True)
    rows = " \\\n".join("    P(%s, %d, %d, %d, %d)" % ((n,) + r) for n, r in rects.items())
    out["prompts.h"] = HEADER % (cv.w, cv.h, rows)
    out["game_prompts.h"], cv = pack_game_prompts(make_game_prompts())
    out["game_prompts.png"] = cv.w, cv.h, cv.rgba()
    return out


def check(files, folder):
    """Names of files that are missing or differ. Compares pixels: compressed bytes depend on the zlib version."""
    bad = []
    for name, want in files.items():
        try:
            if isinstance(want, str):
                have = (folder / name).read_text(encoding="ascii")  # reads CRLF as LF
            else:
                have = png_decode((folder / name).read_bytes())
        except (OSError, ValueError, struct.error, zlib.error):
            have = None
        if have != want:
            bad.append(name)
    return bad


def main():
    ap = argparse.ArgumentParser(description="Draws Galaxy-Box's logo, icons and button prompts into assets/.")
    ap.add_argument("--check", action="store_true", help="write nothing; fail if the files in assets/ are out of date")
    args = ap.parse_args()
    files = make_all()
    if args.check:
        bad = check(files, ASSETS)
        for name in bad:
            print(f"assets/{name} doesn't match tools/make_art.py. Run: python3 tools/make_art.py")
        return 1 if bad else 0
    ASSETS.mkdir(exist_ok=True)
    for name in check(files, ASSETS):  # leaves matching files alone, so another zlib doesn't cause a diff
        want = files[name]
        (ASSETS / name).write_bytes(want.encode("ascii") if isinstance(want, str) else png_encode(*want))
        print(f"wrote assets/{name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
