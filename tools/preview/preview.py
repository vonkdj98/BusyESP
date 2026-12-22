"""Draw every screen of a light on this PC, with the light's own drawing code, as one picture.
Usage: python preview.py <person or 'default'> <out.png>
It compiles the drawing part of firmware/main/main.c together with the theme, so what you see is what the light shows."""
import subprocess, sys, tempfile
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT / "firmware/main"
CLANG = next(Path.home().glob("AppData/Local/Programs/Swift/Toolchains/*/usr/bin/clang.exe"))
person, out = sys.argv[1], Path(sys.argv[2])
theme = MAIN / "theme_default.c" if person == "default" else ROOT / f"personal/{person}.c"

src = (MAIN / "main.c").read_text(encoding="utf-8")
def part(a, b):
    i = src.index(a); return src[i:src.index(b, i)]
drawing = part("// ---------- drawing ----------", "static bool on_flush_done")
screens = part("// ---------- screens as stacked lines", "static void draw_view")
colours = part("const rgb_t C_GREEN", "static esp_lcd_panel_handle_t")
SHOTS = [("intro", 0, 0, t) for t in (600, 1500, 2400, 3200, 4300)] + [
    ("boot", 1, 0, 9000), ("free", 2, 0, 9000), ("next 42", 3, 42, 9000), ("next 12", 3, 12, 9000), ("next 1", 3, 1, 9000),
    ("next 1 off", 3, -1, 9000), ("busy 25", 4, 25, 9000), ("busy 0", 4, 0, 9000), ("dnd 30", 5, 30, 9000), ("no data", 7, 0, 9000)]
rows = ",".join("{%d,%d,%d}" % s[1:] for s in SHOTS)
main = f'''
#define _CRT_SECURE_NO_WARNINGS
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "font_smooth.h"
#include "light.h"
#define PANEL_W 172
#define PANEL_H 320
static uint16_t *s_fb; static int s_w, s_h; static const theme_t *s_theme;
{colours}
{drawing}
void set_led(rgb_t c) {{ (void)c; }}
void flush_only(int w, int a, int b) {{ (void)w; (void)a; (void)b; }}
{screens}
int main(int argc, char **argv) {{
    static const int shots[][3] = {{{rows}}};
    s_theme = theme_get(); s_fb = malloc(PANEL_W * PANEL_H * 2);
    FILE *f = fopen(argv[1], "wb");
    for (int side = 0; side < 2; side++) for (int i = 0; i < (int)(sizeof shots / sizeof shots[0]); i++) {{
        s_w = side ? PANEL_H : PANEL_W; s_h = side ? PANEL_W : PANEL_H;
        view_t v = {{0}}; v.kind = (view_kind_t)shots[i][0]; v.minutes = abs(shots[i][1]); v.flash_off = shots[i][1] < 0;
        fill_screen(C_BLACK); if (s_theme->frame) v.frame = s_theme->frame(&v, shots[i][2]);
        if (!(s_theme->animate && s_theme->animate(&v, shots[i][2]))) {{
            screen_t s = {{0}}; default_screen(&v, &s);
            if (s_theme->screen) s_theme->screen(&v, &s);
            layout_screen(&s);
            if (s_theme->decorate) s_theme->decorate(&v, &s);
        }}
        fwrite(s_fb, 2, PANEL_W * PANEL_H, f);
    }}
    fclose(f); return 0;
}}
'''
with tempfile.TemporaryDirectory() as td:
    td = Path(td); (td / "p.c").write_text(main, encoding="utf-8")
    subprocess.run([str(CLANG), "-O1", "-w", "-I", str(MAIN), str(td / "p.c"), str(theme), "-o", str(td / "p.exe")], check=True)
    subprocess.run([str(td / "p.exe"), str(td / "o.bin")], check=True)
    raw = (td / "o.bin").read_bytes()

N, SZ = len(SHOTS), 172 * 320 * 2
def shot(k, w, h):
    d = raw[k * SZ:(k + 1) * SZ]; im = Image.new("RGB", (w, h))
    im.putdata([((v >> 8) & 0xF8, (v >> 3) & 0xFC, (v << 3) & 0xF8) for v in ((d[i] << 8) | d[i + 1] for i in range(0, SZ, 2))])
    return im
tall = 8; wide = 5; tr = (N + tall - 1) // tall; wr = (N + wide - 1) // wide
def sheet(cols, nrows, w, h, base):
    im = Image.new("RGB", (cols * (w + 10) + 10, nrows * (h + 24) + 6), (28, 28, 32)); d = ImageDraw.Draw(im)
    for i, s in enumerate(SHOTS):
        x, y = 10 + (i % cols) * (w + 10), 18 + (i // cols) * (h + 24)
        d.text((x, y - 13), s[0] + (f" {s[3]}ms" if s[1] == 0 else ""), fill=(220, 220, 220)); im.paste(shot(base + i, w, h), (x, y))
    return im
sheet(tall, tr, 172, 320, 0).save(out); sheet(wide, wr, 320, 172, N).save(out.with_name(out.stem + "-side.png"))
print("wrote", out, "and", out.stem + "-side.png")
