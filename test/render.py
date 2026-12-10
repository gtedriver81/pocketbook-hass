#!/usr/bin/env python3
"""Spielt das Zeichenprotokoll der Fake-libinkview ab und erzeugt ein PNG."""
import sys
from PIL import Image, ImageDraw, ImageFont

FONTS = {0: "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
         1: "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"}
_cache = {}


def font(size, bold):
    k = (size, bold)
    if k not in _cache:
        _cache[k] = ImageFont.truetype(FONTS[bold], size)
    return _cache[k]


def wrap(d, s, f, w):
    lines = []
    for para in s.split("\n"):
        cur = ""
        for word in para.split(" "):
            t = (cur + " " + word).strip()
            if d.textlength(t, font=f) <= w or not cur:
                cur = t
            else:
                lines.append(cur)
                cur = word
        lines.append(cur)
    return lines


def main(log, out):
    img = None
    for line in open(log, encoding="utf-8"):
        p = line.rstrip("\n").split(" ", 9)
        if p[0] == "INIT" or img is None and p[0] == "CLEAR":
            pass
        if p[0] == "ORIENT":
            size = (int(p[2]), int(p[3]))
            img = Image.new("L", size, 255)
            d = ImageDraw.Draw(img)
            continue
        if p[0] == "CLEAR":
            if img is None:
                size = (int(sys.argv[3]), int(sys.argv[4])) if len(sys.argv) > 4 else (1072, 1448)
                img = Image.new("L", size, 255)
                d = ImageDraw.Draw(img)
            d.rectangle([0, 0, img.width, img.height], fill=255)
        elif img is None:
            continue
        elif p[0] == "FILL":
            x, y, w, h, c = map(int, p[1:6])
            if w > 0 and h > 0:
                d.rectangle([x, y, x + w - 1, y + h - 1], fill=c & 0xFF)
        elif p[0] == "LINE":
            x1, y1, x2, y2, c = map(int, p[1:6])
            d.line([x1, y1, x2, y2], fill=c & 0xFF)
        elif p[0] == "TEXT":
            x, y, w, h, flags, size, bold, col = map(int, p[1:9])
            s = p[9].replace("\\n", "\n") if len(p) > 9 else ""
            f = font(size, bold)
            lines = wrap(d, s, f, w)
            lh = int(size * 1.2)
            maxl = max(1, h // lh)
            if len(lines) > maxl:
                lines = lines[:maxl]
                if flags & 512:
                    lines[-1] = lines[-1].rstrip() + "…"
            th = lh * len(lines)
            ty = y + (h - th) // 2 if flags & 32 else (y + h - th if flags & 64 else y)
            for ln in lines:
                lw = d.textlength(ln, font=f)
                tx = x + (w - lw) / 2 if flags & 2 else (x + w - lw if flags & 4 else x)
                d.text((tx, ty), ln, font=f, fill=col & 0xFF)
                ty += lh
    img.save(out)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
