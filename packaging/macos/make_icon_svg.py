#!/usr/bin/env python3
"""Writes the PolyPI app icon as SVG: a stylised water polyp (a soft-coral polyp with eight feathery
tentacles) on a deep-sea background, on the macOS icon grid (1024x1024, 824x824 rounded square).

    python3 -I packaging/macos/make_icon_svg.py packaging/macos/PolyPI.svg

The SVG is the source; scripts/make_macos_icon.sh renders it to PolyPI.icns.
"""
import math
import sys

W = 1024
CX = 512


def fmt(v):
    return ("%.1f" % v).rstrip("0").rstrip(".")


def tapered_path(points, w0, w1):
    """A closed outline around a centre line, width w0 at the start tapering to w1, round tip."""
    left, right = [], []
    n = len(points)
    for i, (x, y) in enumerate(points):
        a = points[max(i - 1, 0)]
        b = points[min(i + 1, n - 1)]
        dx, dy = b[0] - a[0], b[1] - a[1]
        ln = math.hypot(dx, dy) or 1.0
        nx, ny = -dy / ln, dx / ln
        t = i / (n - 1)
        w = (w0 + (w1 - w0) * t) / 2
        left.append((x + nx * w, y + ny * w))
        right.append((x - nx * w, y - ny * w))
    # round tip: a curve that bulges outward, past the end of the centre line
    tip, before = points[-1], points[-2]
    ux, uy = tip[0] - before[0], tip[1] - before[1]
    ul = math.hypot(ux, uy) or 1.0
    cx, cy = tip[0] + ux / ul * w1, tip[1] + uy / ul * w1
    d = "M %s %s " % (fmt(left[0][0]), fmt(left[0][1]))
    d += " ".join("L %s %s" % (fmt(x), fmt(y)) for x, y in left[1:])
    d += " Q %s %s %s %s " % (fmt(cx), fmt(cy), fmt(right[-1][0]), fmt(right[-1][1]))
    d += " ".join("L %s %s" % (fmt(x), fmt(y)) for x, y in reversed(right))
    return d + " Z", left, right


def curve(p0, p1, p2, steps=40):
    """Quadratic Bezier centre line."""
    out = []
    for i in range(steps + 1):
        t = i / steps
        x = (1 - t) ** 2 * p0[0] + 2 * (1 - t) * t * p1[0] + t * t * p2[0]
        y = (1 - t) ** 2 * p0[1] + 2 * (1 - t) * t * p1[1] + t * t * p2[1]
        out.append((x, y))
    return out


def main(path):
    s = []
    s.append('<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d">' % (W, W, W, W))
    s.append("""<defs>
  <linearGradient id="sea" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#1b7f9e"/>
    <stop offset="0.55" stop-color="#0b3f63"/>
    <stop offset="1" stop-color="#05192e"/>
  </linearGradient>
  <radialGradient id="glow" cx="512" cy="470" r="330" gradientUnits="userSpaceOnUse">
    <stop offset="0" stop-color="#7ff6ff" stop-opacity="0.35"/>
    <stop offset="1" stop-color="#7ff6ff" stop-opacity="0"/>
  </radialGradient>
  <linearGradient id="ray" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#ffffff" stop-opacity="0.22"/>
    <stop offset="1" stop-color="#ffffff" stop-opacity="0"/>
  </linearGradient>
  <linearGradient id="stalk" x1="0" y1="0" x2="1" y2="0">
    <stop offset="0" stop-color="#ff5d6c"/>
    <stop offset="0.45" stop-color="#ff9a76"/>
    <stop offset="1" stop-color="#e0405f"/>
  </linearGradient>
  <linearGradient id="tentacle" x1="0" y1="1" x2="0" y2="0">
    <stop offset="0" stop-color="#ff8f73"/>
    <stop offset="1" stop-color="#ffd2b0"/>
  </linearGradient>
  <linearGradient id="rock" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#2a5b6e"/>
    <stop offset="1" stop-color="#0d2a3d"/>
  </linearGradient>
  <clipPath id="tile"><rect x="100" y="100" width="824" height="824" rx="185"/></clipPath>
</defs>""")
    s.append('<g clip-path="url(#tile)">')
    s.append('<rect x="100" y="100" width="824" height="824" fill="url(#sea)"/>')
    # light rays from the surface
    for x0, w, sk in ((250, 70, 140), (430, 110, 90), (640, 80, 40), (780, 60, -10)):
        s.append('<polygon points="%d,90 %d,90 %d,930 %d,930" fill="url(#ray)"/>' % (x0, x0 + w, x0 + w + sk, x0 + sk - w))
    s.append('<circle cx="512" cy="470" r="330" fill="url(#glow)"/>')
    # rock the polyp grows from
    s.append('<path d="M 230 930 C 300 820 420 790 512 800 C 620 790 740 830 800 930 Z" fill="url(#rock)"/>')
    s.append('<path d="M 330 860 C 390 828 450 822 500 826" stroke="#3f7f93" stroke-width="10" stroke-linecap="round" fill="none" opacity="0.6"/>')

    # stalk: a soft tube from the rock up to the oral disc
    stalk = curve((512, 815), (488, 690), (512, 575))
    d, _, _ = tapered_path(stalk, 120, 96)
    s.append('<clipPath id="body"><path d="%s"/></clipPath>' % d)
    s.append('<path d="%s" fill="url(#stalk)"/>' % d)
    # rings and the highlight stay inside the body (clipped to its outline)
    s.append('<g clip-path="url(#body)">')
    s.append('<path d="M 486 800 C 470 700 480 640 492 590" stroke="#ffd0b8" stroke-width="12" stroke-linecap="round" fill="none" opacity="0.5"/>')
    for y in (640, 695, 750):  # body rings
        s.append('<path d="M 400 %d Q 512 %d 624 %d" stroke="#c8344f" stroke-width="5" fill="none" opacity="0.45"/>' % (y, y + 18, y))
    s.append('</g>')

    # eight feathery tentacles fanning out of the oral disc
    disc_y = 575
    tentacles = []
    for i in range(8):
        a = math.radians(-160 + i * (140 / 7))          # spread from left to right, upwards
        base = (CX + math.cos(a) * 46, disc_y + math.sin(a) * 14)
        reach = 235 + 25 * math.sin(i * 1.7)
        tip = (CX + math.cos(a) * reach * 1.05, disc_y + math.sin(a) * reach - 70)
        ctrl = ((base[0] + tip[0]) / 2 + math.cos(a) * 30, (base[1] + tip[1]) / 2 - 110)
        tentacles.append((abs(i - 3.5), curve(base, ctrl, tip)))
    tentacles.sort(key=lambda t: -t[0])  # outer ones behind
    for _, line in tentacles:
        d, left, right = tapered_path(line, 34, 15)
        s.append('<path d="%s" fill="url(#tentacle)" stroke="#e8596b" stroke-width="3" stroke-opacity="0.5"/>' % d)
        # pinnules: small side branches that make a soft-coral tentacle feathery
        for k in range(8, len(line) - 4, 5):
            x, y = line[k]
            for side in (left, right):
                sx, sy = side[k]
                ex, ey = x + (sx - x) * 1.9, y + (sy - y) * 1.9 - 6
                s.append('<line x1="%s" y1="%s" x2="%s" y2="%s" stroke="#ffc6a6" stroke-width="7" stroke-linecap="round"/>'
                         % (fmt(sx), fmt(sy), fmt(ex), fmt(ey)))
        tx, ty = line[-1]
        s.append('<circle cx="%s" cy="%s" r="9" fill="#fff4e6"/>' % (fmt(tx), fmt(ty)))
    # oral disc and mouth
    s.append('<ellipse cx="512" cy="%d" rx="50" ry="17" fill="#ff7b74" stroke="#e0405f" stroke-width="3"/>' % disc_y)
    s.append('<ellipse cx="512" cy="%d" rx="20" ry="7" fill="#9e2443"/>' % disc_y)

    # bubbles
    for x, y, r in ((700, 330, 16), (728, 262, 10), (706, 206, 7), (300, 300, 9), (318, 248, 6)):
        s.append('<circle cx="%d" cy="%d" r="%d" fill="#bff6ff" fill-opacity="0.18" stroke="#d8fbff" stroke-width="4" stroke-opacity="0.7"/>' % (x, y, r))
    s.append("</g>")
    # a thin rim, like the light edge of a macOS icon tile
    s.append('<rect x="101" y="101" width="822" height="822" rx="184" fill="none" stroke="#ffffff" stroke-opacity="0.16" stroke-width="2"/>')
    s.append("</svg>")
    with open(path, "w") as f:
        f.write("\n".join(s) + "\n")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "PolyPI.svg")
