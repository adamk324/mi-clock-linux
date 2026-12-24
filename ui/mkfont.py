#!/usr/bin/env python3
"""Turn Pillow's built-in font (Aileron Regular, CC0) into a C header: ui/mkfont.py font.h

The font has no accented letters. Those of European languages are made here from
the plain letter and an accent drawn over or under it.
"""
import math
import sys
import unicodedata

from PIL import Image, ImageDraw, ImageFont

ASCII = "".join(map(chr, range(32, 127)))
TEXT = ASCII + "\u2018\u2019\u201c\u201d\u2026"
SIZES = (("big", 280, "0123456789:-", False), ("word", 100, "abcdefghijklmnopqrstuvwxyz' ", False),
         ("title", 52, TEXT, True), ("mid", 40, TEXT, True), ("small", 26, TEXT, True))
STROKED = {"\u0142": "l", "\u0141": "L", "\u0111": "d", "\u0110": "D", "\u00f8": "o", "\u00d8": "O"}
FINE = 4        # accents are drawn this much larger, then reduced


def plain(font, c):
    mask, (dx, dy) = font.getmask2(c, mode="L", anchor="ls")
    image = Image.new("L", mask.size)
    if mask.size[0] and mask.size[1]:
        image.putdata(list(mask))
    return image, dx, dy, round(font.getlength(c))


def without_dot(image, dy):
    """i and j lose their dot under an accent."""
    w, h = image.size
    data = image.tobytes()
    y = 0
    while y < h and max(data[y * w:(y + 1) * w]) > 40:
        y += 1
    while y < h and max(data[y * w:(y + 1) * w]) <= 40:
        y += 1
    return image.crop((0, y, w, h)), dy + y


def accent(d, mark, size, x, top, bottom, right):
    """Draw on d, in fine pixels. x: middle of the letter, top and bottom: its edges."""
    s, w = size * FINE, round(size * FINE * 0.07)
    low, high = top - 0.06 * s, top - 0.19 * s

    def line(*p):
        d.line(p, fill=255, width=w, joint="curve")
        for i in range(0, len(p), 2):
            d.ellipse((p[i] - w / 2, p[i + 1] - w / 2, p[i] + w / 2, p[i + 1] + w / 2), fill=255)

    def dot(cx, cy, r):
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=255)

    if mark == "\u0301":        # acute
        line(x - 0.03 * s, low, x + 0.07 * s, high)
    elif mark == "\u0300":      # grave
        line(x + 0.03 * s, low, x - 0.07 * s, high)
    elif mark == "\u030b":      # double acute
        line(x - 0.10 * s, low, x - 0.02 * s, high)
        line(x + 0.05 * s, low, x + 0.13 * s, high)
    elif mark == "\u0308":      # two dots
        dot(x - 0.10 * s, low - 0.04 * s, 0.05 * s)
        dot(x + 0.10 * s, low - 0.04 * s, 0.05 * s)
    elif mark == "\u0307":
        dot(x, low - 0.04 * s, 0.05 * s)
    elif mark == "\u0302":      # circumflex
        line(x - 0.10 * s, low, x, high, x + 0.10 * s, low)
    elif mark == "\u030c":      # caron
        line(x - 0.10 * s, high, x, low, x + 0.10 * s, high)
    elif mark == "'":           # caron of d, t and l
        line(right + 0.07 * s, top + 0.02 * s, right + 0.04 * s, top + 0.17 * s)
    elif mark == "\u0306":      # breve
        line(*sum(((x + 0.10 * s * math.cos(a / 8 * math.pi), high + 0.12 * s * math.sin(a / 8 * math.pi))
                   for a in range(9)), ()))
    elif mark == "\u0304":      # macron
        line(x - 0.10 * s, low - 0.05 * s, x + 0.10 * s, low - 0.05 * s)
    elif mark == "\u0303":      # tilde
        line(*sum(((x + (i / 12 - 0.5) * 0.26 * s, low - 0.06 * s - 0.035 * s * math.sin(i / 12 * 2 * math.pi))
                   for i in range(13)), ()))
    elif mark == "\u030a":      # ring
        r = 0.085 * s
        d.ellipse((x - r, low - 1.9 * r, x + r, low + 0.1 * r), outline=255, width=round(w * 0.8))
    elif mark == "\u0327":      # cedilla
        line(x, bottom, x, bottom + 0.05 * s, x + 0.06 * s, bottom + 0.10 * s, x - 0.04 * s, bottom + 0.16 * s)
    elif mark == "\u0328":      # ogonek
        line(right - 0.05 * s, bottom, right - 0.10 * s, bottom + 0.08 * s, right - 0.03 * s, bottom + 0.14 * s)
    elif mark == "/":
        m = (top + bottom) / 2
        line(x - 0.13 * s, m + 0.09 * s, x + 0.13 * s, m - 0.09 * s)
    else:
        return False
    return True


def accented(font, size, c):
    parts = unicodedata.normalize("NFD", c)
    if c in STROKED:
        parts = STROKED[c] + "/"
    elif c == "\u0131":         # i without its dot
        parts = "i-"
    if len(parts) != 2 or parts[0] not in ASCII:
        return None
    base, mark = parts
    image, dx, dy, adv = plain(font, base)
    if base in "ij" and mark not in "\u0328":
        image, dy = without_dot(image, dy)
    if mark == "-":
        return image, dx, dy, adv
    if mark == "\u030c" and base in "dtlL":
        mark = "'"
        adv += round(0.08 * size)
    pad = round(size * 0.3)
    w, h = image.size
    fine = Image.new("L", ((w + 2 * pad) * FINE, (h + 2 * pad) * FINE))
    if not accent(ImageDraw.Draw(fine), mark, size, (pad + w / 2) * FINE, pad * FINE, (pad + h) * FINE,
                  (pad + w) * FINE):
        return None
    out = fine.resize((w + 2 * pad, h + 2 * pad), Image.LANCZOS)
    letter = Image.new("L", out.size)
    letter.paste(image, (pad, pad))
    out = Image.frombytes("L", out.size, bytes(map(max, out.tobytes(), letter.tobytes())))
    box = out.getbbox()
    return out.crop(box), dx - pad + box[0], dy - pad + box[1], adv


def main():
    with open(sys.argv[1], "w", encoding="ascii", newline="\n") as out:
        out.write("/* Generated by mkfont.py. */\n")
        for name, size, chars, more in SIZES:
            font = ImageFont.load_default(size)
            ascent, descent = font.getmetrics()
            made = [(c, plain(font, c)) for c in chars]
            if more:
                made += [(chr(n), g) for n in range(0xC0, 0x180) if (g := accented(font, size, chr(n)))]
            glyphs, data = [], bytearray()
            for c, (image, dx, dy, adv) in made:
                glyphs.append((ord(c), len(data), *image.size, dx, dy, adv))
                data += image.tobytes()
            out.write(f"static const unsigned char {name}_data[] = {{")
            for i, b in enumerate(data):
                out.write(("\n" if i % 24 == 0 else "") + f"{b},")
            out.write(f"\n}};\nstatic const struct glyph {name}_glyphs[] = {{\n")
            for g in glyphs:
                out.write("\t{%d, %d, %d, %d, %d, %d, %d},\n" % g)
            out.write(f"}};\nstatic const struct font {name} = {{{name}_glyphs, {len(glyphs)}, "
                      f"{name}_data, {ascent}, {descent}}};\n")


if __name__ == "__main__":
    main()
