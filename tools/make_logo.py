#!/usr/bin/env python3
"""Draws the logo of the project's pages into docs/logo/: a box that is a black hole, with its disc of dust around it.

  python3 tools/make_logo.py [folder]

  mark.svg            the picture alone
  mono.svg            the same in one color, a green that shows on light and on dark pages. For another, change its one stroke color
  lockup-dark.svg     picture and name, for a dark page
  lockup-light.svg    the same for a light page

Everything here is original, the letters too: they are drawn below, stroke by stroke, after no font. The files need no
font, no script and nothing from outside.

The game's and the dashboard's own art (assets/) is made by tools/make_art.py.
"""
import math
import random
import sys
from pathlib import Path


def n(v):
    s = f"{v:.1f}"
    s = s[:-2] if s.endswith(".0") else s
    return "0" if s == "-0" else s


# ---------------------------------------------------------------- letters
# The line they stand on is y = 0. Capitals are 100 high, small letters 72. t is the width of a stroke, e half of it.


def corner(x0, y0, x1, y1, way):
    """A soft corner from the pen's place (x0, y0) to (x1, y1). way: how it leaves, "h" level or "v" upright."""
    k = 0.58
    if way == "h":
        return f"C{n(x0 + (x1 - x0) * k)} {n(y0)} {n(x1)} {n(y1 + (y0 - y1) * (1 - k))} {n(x1)} {n(y1)}"
    return f"C{n(x0)} {n(y0 + (y1 - y0) * k)} {n(x1 + (x0 - x1) * (1 - k))} {n(y1)} {n(x1)} {n(y1)}"


def box(l, a, r, b, k):
    return (f"M{n(l + k)} {n(a)}H{n(r - k)}" + corner(r - k, a, r, a + k, "h") + f"V{n(b - k)}" + corner(r, b - k, r - k, b, "v")
            + f"H{n(l + k)}" + corner(l + k, b, l, b - k, "h") + f"V{n(a + k)}" + corner(l, a + k, l + k, a, "v") + "Z")


def slant(x0, x1, h, q):
    """A filled slanted stroke with level ends, from x0 at the top to x1 on the line."""
    return f"M{n(x0)} {n(-h)}h{n(q)}L{n(x1 + q)} 0h{n(-q)}Z"


def letter(ch, t):
    """(path to stroke, path to fill, width)"""
    e = t / 2
    if ch == "G":
        w, k = 72, 25
        l, r, a, b, m = e, w - e, e - 100, -e, -47
        return (f"M{n(w - 4)} {n(a)}H{n(l + k)}" + corner(l + k, a, l, a + k, "h") + f"V{n(b - k)}" + corner(l, b - k, l + k, b, "v")
                + f"H{n(r)}V{n(m)}H{n(w * .54)}", "", w)
    if ch == "a":
        w, k = 60, 20
        l, r, a, b, m = e, w - e, e - 72, -e, -40 + e * .3
        q = (b - m) / 2
        return (f"M8 {n(a)}H{n(r - k)}" + corner(r - k, a, r, a + k, "h") + f"V0M{n(r)} {n(m)}H{n(l + q)}" + corner(l + q, m, l, m + q, "h")
                + corner(l, m + q, l + q, b, "v") + f"H{n(r)}", "", w)
    if ch == "l":
        k = 16
        return f"M{n(e)} -104V{n(-e - k)}" + corner(e, -e - k, e + k, -e, "v") + "h7", "", e + k + 7
    if ch == "x":
        w, q = 64, t * 1.22
        return "", slant(0, w - q, 72, q) + slant(w - q, 0, 72, q), w
    if ch == "y":
        w, k = 60, 20
        l, r, d = e, w - e, 27 - e
        return (f"M{n(l)} -72V{n(-e - k)}" + corner(l, -e - k, l + k, -e, "v") + f"H{n(r)}M{n(r)} -72V{n(d - k)}"
                + corner(r, d - k, r - k, d, "v") + "H9", "", w)
    if ch == "B":
        w = 70
        l, r, a, b, m = e, w - e, e - 100, -e, -52
        u, p, q = r - 4, (m - a) / 2, (b - m) / 2
        return (f"M{n(l)} -100V0M{n(l)} {n(a)}H{n(u - p)}" + corner(u - p, a, u, a + p, "h") + corner(u, a + p, u - p, m, "v") + f"H{n(l)}"
                f"M{n(u - p)} {n(m)}H{n(r - q)}" + corner(r - q, m, r, m + q, "h") + corner(r, m + q, r - q, b, "v") + f"H{n(l)}", "", w)
    if ch == "o":
        w = 64
        return box(e, e - 72, w - e, -e, 21), "", w
    if ch == "-":
        return "", f"M0 {n(-37 - e)}h32v{n(t)}h-32Z", 32
    return capital(ch, t)


def capital(ch, t):
    """The other capitals, for the small line."""
    e, w, k = t / 2, 68, 22
    l, r, a, b, m = e, w - e, e - 100, -e, -50
    if ch == " ":
        return "", "", 30
    if ch == "A":
        return f"M{n(l)} 0V{n(a + k)}" + corner(l, a + k, l + k, a, "v") + f"H{n(r - k)}" + corner(r - k, a, r, a + k, "h") + f"V0M{n(l)} -38H{n(r)}", "", w
    if ch == "E":
        return f"M60 {n(a)}H{n(l)}V{n(b)}H60M{n(l)} {n(m)}H54", "", 60
    if ch == "F":
        return f"M60 {n(a)}H{n(l)}V0M{n(l)} {n(m + 4)}H54", "", 60
    if ch == "H":
        return f"M{n(l)} -100V0M{n(r)} -100V0M{n(l)} {n(m)}H{n(r)}", "", w
    if ch == "I":
        return f"M{n(e)} -100V0", "", t
    if ch == "L":
        return f"M{n(l)} -100V{n(b)}H56", "", 56
    if ch == "N":
        q = t * 1.1
        return f"M{n(l)} -100V0M{n(r)} -100V0", slant(0, w - q, 100, q), w
    if ch == "O":
        return box(l, a, r, b, k), "", w
    if ch in "PR":
        q = 21
        s = f"M{n(l)} 0V{n(a)}H{n(r - q)}" + corner(r - q, a, r, a + q, "h") + f"V{n(-36 - q)}" + corner(r, -36 - q, r - q, -36, "v") + f"H{n(l)}"
        return s, (slant(30, w - t * 1.15, 40, t * 1.2) if ch == "R" else ""), w
    if ch == "T":
        return f"M0 {n(a)}H64M32 {n(a)}V0", "", 64
    if ch == "V":
        q = t * 1.1
        return "", slant(0, 34 - q / 2, 100, q) + slant(68 - q, 34 - q / 2, 100, q), w
    if ch == "X":
        q = t * 1.2
        return "", slant(0, w - q, 100, q) + slant(w - q, 0, 100, q), w
    raise KeyError(ch)


def word(text, t, gap, colour, kern=None):
    """Returns the drawing and its width. colour: a function of the letter's number."""
    out, x, groups = "", 0, {}
    for i, ch in enumerate(text):
        strokes, fills, w = letter(ch, t)
        x += (kern or {}).get(text[max(0, i - 1):i + 1], 0)
        parts = f'<path d="{strokes}"/>' if strokes else ""
        parts += f'<path d="{fills}" fill="{colour(i)}" stroke="none"/>' if fills else ""
        if parts:
            groups.setdefault(colour(i), []).append(f'<g transform="translate({n(x)})">{parts}</g>')
        x += w + gap
    for c, letters in groups.items():
        out += f'<g fill="none" stroke="{c}" stroke-width="{n(t)}">' + "".join(letters) + "</g>\n"
    return out, x - gap


# ---------------------------------------------------------------- the picture, 512 by 512, its middle at 0, 0

TILT = "rotate(-14)"
BOX = 148  # from the middle to a corner of the box
FLAT = 0.29  # how flat the disc is seen
INNER, OUTER = 180, 250

DEFS = """<defs>
<clipPath id="tile"><rect x="-256" y="-256" width="512" height="512" rx="112"/></clipPath>
<radialGradient id="sky" cx=".5" cy=".45" r=".75"><stop offset="0" stop-color="#12463a"/><stop offset=".5" stop-color="#08222b"/><stop offset="1" stop-color="#02060e"/></radialGradient>
<radialGradient id="green"><stop offset="0" stop-color="#1fb57c" stop-opacity=".6"/><stop offset="1" stop-color="#1fb57c" stop-opacity="0"/></radialGradient>
<radialGradient id="warm"><stop offset="0" stop-color="#ffb95e" stop-opacity=".38"/><stop offset="1" stop-color="#ffb95e" stop-opacity="0"/></radialGradient>
<linearGradient id="rim" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#c4ffd2" stop-opacity=".9"/><stop offset=".5" stop-color="#2fbf6a" stop-opacity=".3"/><stop offset="1" stop-color="#ffdb92" stop-opacity=".75"/></linearGradient>
<linearGradient id="hot"><stop offset="0" stop-color="#fffdf0"/><stop offset=".5" stop-color="#ffe9b0"/><stop offset="1" stop-color="#ffc766"/></linearGradient>
<linearGradient id="dust"><stop offset="0" stop-color="#c9ffb8"/><stop offset=".5" stop-color="#6fe884" stop-opacity=".85"/><stop offset="1" stop-color="#35c56b" stop-opacity=".45"/></linearGradient>
<linearGradient id="edge" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#c8ffd0"/><stop offset="1" stop-color="#4fe886"/></linearGradient>
<filter id="soft" x="-40%" y="-60%" width="180%" height="220%"><feGaussianBlur stdDeviation="5"/></filter>
<filter id="wide" x="-60%" y="-90%" width="220%" height="280%"><feGaussianBlur stdDeviation="14"/></filter>
</defs>
"""


def hexagon(r):
    """The box seen on a corner: its outline, from the top clockwise."""
    return [(r * math.sin(math.radians(60 * i)), -r * math.cos(math.radians(60 * i))) for i in range(6)]


def polygon(points):
    return "M" + "L".join(f"{n(x)} {n(y)}" for x, y in points) + "Z"


def box_edges(r):
    h = hexagon(r)
    return polygon(h) + f"M{n(h[5][0])} {n(h[5][1])}L0 0L{n(h[1][0])} {n(h[1][1])}M0 0V{n(r)}"


def half_ring(r, near, flat=FLAT):
    return f"M{n(-r)} 0A{n(r)} {n(r * flat)} 0 0 {0 if near else 1} {n(r)} 0"


def specks(points):
    return "".join(f"M{n(x)} {n(y)}h0" for x, y in points)


def disc_points(rnd, count, r0, r1, near):
    """The side that turns toward us, the left one, is fuller."""
    out = []
    while len(out) < count:
        r, a = r0 + (r1 - r0) * rnd.random() ** 1.3, math.pi * rnd.random()
        if rnd.random() < 0.6 - 0.4 * math.cos(a):
            out.append((r * math.cos(a), r * math.sin(a) * (FLAT if near else -FLAT)))
    return out


def disc(rnd, near):
    o = f'<g transform="{TILT}" fill="none" stroke-linecap="round">'
    o += f'<path d="{half_ring(216, near)}" stroke="url(#dust)" stroke-width="30" filter="url(#wide)" opacity=".9"/>'
    o += f'<path d="{half_ring(200, near)}" stroke="url(#dust)" stroke-width="16" filter="url(#soft)" opacity=".8"/>'
    o += f'<path d="{specks(disc_points(rnd, 240, INNER + 12, OUTER, near))}" stroke="#86f5a0" stroke-width="3" opacity=".9"/>'
    o += f'<path d="{specks(disc_points(rnd, 90, INNER, OUTER - 20, near))}" stroke="#fff6d2" stroke-width="3.4"/>'
    o += f'<path d="{specks(disc_points(rnd, 26, INNER + 8, OUTER, near))}" stroke="#fff" stroke-width="5"/>'
    o += f'<path d="{half_ring(INNER, near)}" stroke="url(#hot)" stroke-width="20" filter="url(#soft)" opacity=".75"/>'
    o += f'<path d="{half_ring(INNER, near)}" stroke="url(#hot)" stroke-width="{16 if near else 9}"/></g>\n'
    return o


def sky(rnd):
    sizes = {1.8: [], 2.6: [], 3.6: []}
    for _ in range(64):
        sizes[rnd.choice(list(sizes))].append((rnd.random() * 500 - 250, rnd.random() * 500 - 250))
    o = '<rect x="-256" y="-256" width="512" height="512" fill="url(#sky)"/><ellipse cx="-120" cy="90" rx="270" ry="180" fill="url(#green)"/>'
    o += '<ellipse cx="140" cy="-130" rx="230" ry="150" fill="url(#warm)"/><g stroke="#e9ffee" stroke-linecap="round" opacity=".75">'
    return o + "".join(f'<path d="{specks(p)}" stroke-width="{w}"/>' for w, p in sizes.items()) + "</g>\n"


def bent_light(rnd):
    """The far side of the disc, seen bent over the box."""
    pts = []
    while len(pts) < 170:
        a, r = math.pi * rnd.random(), 166 + 42 * rnd.random() ** 1.6
        if rnd.random() < 0.65 - 0.3 * math.cos(a):
            pts.append((r * math.cos(a), -r * math.sin(a)))
    arc = "M-168 0A168 168 0 0 1 168 0"
    return (f'<g transform="{TILT}" fill="none" stroke-linecap="round"><path d="{arc}" stroke="url(#dust)" stroke-width="26" filter="url(#wide)" opacity=".75"/>'
            f'<path d="{specks(pts)}" stroke="#a9ffba" stroke-width="2.8" opacity=".8"/></g>\n')


def picture():
    rnd = random.Random(8)
    h, c = hexagon(BOX), (0, 0)
    faces = (((h[0], h[1], c, h[5]), "#0d3224"), ((h[5], c, h[3], h[4]), "#020a07"), ((h[1], h[2], h[3], c), "#000302"))
    o = '<g clip-path="url(#tile)">' + sky(rnd) + bent_light(rnd) + disc(rnd, False)
    o += '<g stroke-linejoin="round">' + "".join(f'<path d="{polygon(p)}" fill="{f}"/>' for p, f in faces)
    o += f'<g fill="none" stroke-linecap="round"><path d="{box_edges(BOX)}" stroke="#4dea82" stroke-width="24" filter="url(#soft)" opacity=".6"/>'
    o += f'<path d="{box_edges(BOX)}" stroke="url(#edge)" stroke-width="14"/></g></g>\n'
    o += disc(rnd, True) + '</g><rect x="-254" y="-254" width="508" height="508" rx="110" fill="none" stroke="url(#rim)" stroke-width="4"/>\n'
    return o


# ---------------------------------------------------------------- the files


def svg(w, h, body, label):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {n(w)} {n(h)}" width="{n(w)}" height="{n(h)}" role="img" aria-label="{label}">\n'
            f"<title>{label}</title>\n{body}</svg>\n")


def mark():
    return svg(512, 512, DEFS + f'<g transform="translate(256 256)">\n{picture()}</g>\n', "Galaxy-Box")


def mono():
    """Without the tile. Where the ring passes the box, a gap keeps the two apart."""
    r, w, gap = 196, 22, 14
    ring = lambda near: f'<path transform="{TILT}" d="{half_ring(r, near, .3)}"/>'
    # The far half stops short of the box; the near half cuts the box's lines.
    o = ('<defs><mask id="far" maskUnits="userSpaceOnUse" x="-256" y="-256" width="512" height="512"><path d="M-256-256h512v512h-512Z" fill="#fff"/>'
         f'<path d="{polygon(hexagon(156))}" stroke="#000" stroke-width="{2 * gap + w}" stroke-linejoin="round"/></mask>\n'
         '<mask id="near" maskUnits="userSpaceOnUse" x="-256" y="-256" width="512" height="512"><path d="M-256-256h512v512h-512Z" fill="#fff"/>'
         f'<path transform="{TILT}" d="{half_ring(r, True, .3)}" fill="none" stroke="#000" stroke-width="{2 * gap + w}"/></mask></defs>\n')
    o += (f'<g transform="translate(256 256)" fill="none" stroke="#149150" stroke-width="{w}" stroke-linejoin="round" stroke-linecap="round">\n'
          f'<path mask="url(#near)" d="{box_edges(156)}"/>\n<g mask="url(#far)" stroke-linecap="butt">{ring(False)}</g>\n{ring(True)}\n</g>\n')
    return svg(512, 512, o, "Galaxy-Box")


def lockup(name, box_name, line):
    kern = {"ax": -2, "xy": -1, "ox": -3}
    big, wide = word("Galaxy-Box", 17.5, 12, lambda i: name if i < 6 else box_name, kern)
    small, wide2 = word("A NATIVE PORT FOR THE ORIGINAL XBOX", 15.5, 23, lambda i: line)
    k, k2 = 0.87, 0.165
    o = DEFS + f'<g transform="translate(104 104) scale(.34375)">\n{picture()}</g>\n'
    o += f'<g transform="translate(236 119) scale({k})">\n{big}</g>\n<g transform="translate(237 174) scale({k2})">\n{small}</g>\n'
    return svg(236 + wide * k + 16, 208, o, "Galaxy-Box: a native port for the original Xbox")


def main():
    folder = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "docs" / "logo"
    folder.mkdir(parents=True, exist_ok=True)
    for name, text in (("mark.svg", mark()), ("mono.svg", mono()), ("lockup-dark.svg", lockup("#f1fff3", "#6fe68a", "#93b8a6")),
                       ("lockup-light.svg", lockup("#08251c", "#149150", "#476a5c"))):
        (folder / name).write_bytes(text.encode())
        print(f"{name}: {len(text)} bytes")


if __name__ == "__main__":
    main()
