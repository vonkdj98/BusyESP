"""Turn a font file into firmware/main/font_smooth.h: one large master of each letter with soft edges,
which the light shrinks to any size. The font used is Inter (SIL Open Font License 1.1).
Usage: python make_font.py <Inter variable font file>"""
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

CHARS = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:-,.!';?/&%"
CAP, ABOVE, BELOW = 56, 2, 14            # capital height, and spare rows over and under it
H = ABOVE + CAP + BELOW
font = lambda px: (lambda f: (f.set_variation_by_axes([32, 750]), f)[1])(ImageFont.truetype(sys.argv[1], px))
size = next(s for s in range(60, 110) if -font(s).getbbox("H", anchor="ls")[1] >= CAP)
f = font(size); data, glyphs = [], []
for ch in CHARS:
    l, t, r, b = f.getbbox(ch, anchor="ls"); w = r - l
    im = Image.new("L", (w, H)); ImageDraw.Draw(im).text((-l, ABOVE + CAP), ch, font=f, fill=255, anchor="ls")
    glyphs.append((len(data), w, l, round(f.getlength(ch)))); px = im.tobytes()
    for y in range(H):
        row = [p >> 4 for p in px[y * w:(y + 1) * w]] + [0] * (w & 1)
        data += [row[i] << 4 | row[i + 1] for i in range(0, len(row), 2)]
out = ["// Made by tools/make_font.py from Inter (SIL Open Font License 1.1). 4 bits a pixel, capitals 56 tall.", "#pragma once", "#include <stdint.h>",
       f"#define FONT_CAP {CAP}", f"#define FONT_ABOVE {ABOVE}", f"#define FONT_H {H}", f"#define FONT_SPACE {round(f.getlength(' '))}",
       "typedef struct { uint32_t at; uint8_t w; int8_t left; uint8_t advance; } font_glyph_t;",
       'static const char FONT_CHARS[] = "' + CHARS + '";',
       "static const font_glyph_t FONT_GLYPHS[] = {" + ",".join("{%d,%d,%d,%d}" % g for g in glyphs) + "};",
       "static const uint8_t FONT_PX[] = {" + ",".join(map(str, data)) + "};"]
Path(__file__).resolve().parents[1].joinpath("firmware/main/font_smooth.h").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")
print(len(data) // 1024, "KB,", len(CHARS), "letters, font size", size)
