// light.h: what a theme can use. A theme changes words, accents and animations;
// the status colours (green, blue, yellow, red, purple) stay the same on every light,
// because the colour is what you read from across the room.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct { uint8_t r, g, b; } rgb_t;

extern const rgb_t C_GREEN, C_BLUE, C_YELLOW, C_RED, C_PURPLE, C_GREY, C_BLACK, C_WHITE;

typedef enum { V_INTRO, V_BOOT, V_FREE, V_NEXT, V_BUSY, V_DND, V_DIM, V_NODATA } view_kind_t;

typedef struct {
    view_kind_t kind;
    int minutes;
    bool flash_off;   // dark half of a flash (the first 5 seconds of NEXT at 1 minute or less)
    int frame;        // which picture of a moving screen to show (from the theme's frame())
} view_t;

// ---- drawing (into the frame buffer; the core sends it to the screen) ----
int lw(void);          // current width:  172 upright, 320 sideways
int lh(void);          // current height: 320 upright, 172 sideways
void fill_rect(int x, int y, int w, int h, rgb_t c);
void fill_screen(rgb_t c);
void put_px(int x, int y, rgb_t c);
void fill_circle(int cx, int cy, int r, rgb_t c);
void ring(int cx, int cy, int r_in, int r_out, rgb_t c);
// A ring split into `count` segments with small gaps; segment i gets colors[i] (from the top, clockwise).
void ring_segments(int cx, int cy, int r_in, int r_out, int count, const rgb_t *colors);
int text_width(const char *s, int scale);
void text_at(const char *s, int x, int y, int scale, rgb_t c);
void text_c(const char *s, int y, int scale, rgb_t c);       // centred across the screen
int text_width_px(const char *s, int cap);                   // the same, with the height of a capital in pixels
void text_at_px(const char *s, int x, int y, int cap, rgb_t c);
typedef struct {            // a picture with soft, see-through edges
    uint8_t w, h;
    const uint8_t *data;
    const uint16_t *pal;    // its colours, when a pixel is one byte (0 = two bytes a pixel)
} sprite_t;
void draw_sprite(const sprite_t *sp, int x, int y);
rgb_t mix(rgb_t a, rgb_t b, int t256);                         // 0 = a, 256 = b
void set_led(rgb_t c);
void flush_only(int w, int y0, int y1);   // next time, send just the left w columns of these rows (faster, for quick animations)

// ---- a screen as stacked lines of text, laid out to fit upright or sideways ----
#define MAX_LINES 6
typedef struct {
    char text[28];
    uint8_t scale;    // preferred size; shrunk to fit if needed
    bool tight;       // sits close under the line above (a two-line phrase)
    rgb_t color;
} line_t;

typedef struct {
    rgb_t bg;
    rgb_t led;
    bool backlight;
    int n;
    line_t lines[MAX_LINES];
    int top_reserve;  // pixels kept free at the top for a theme's picture (0 = none)
    int left_reserve; // the same on the left, for when the screen is sideways
} screen_t;

void screen_add(screen_t *s, const char *text, int scale, rgb_t color);
void screen_add_tight(screen_t *s, const char *text, int scale, rgb_t color);
void default_screen(const view_t *v, screen_t *s);   // the plain look
void layout_screen(const screen_t *s);                 // draws it into the frame buffer

// ---- a theme ----
typedef struct {
    const char *name;
    // Words for each view. NULL = the plain look.
    void (*screen)(const view_t *v, screen_t *s);
    // Optional extra drawing after the words (an icon, a picture).
    void (*decorate)(const view_t *v, const screen_t *s);
    // Optional animation. Called every frame (about 30 a second); return true if it drew
    // the whole frame itself, false to show the normal screen. `ms` counts from power-up.
    bool (*animate)(const view_t *v, int64_t ms);
    // Optional: a picture number that changes over time. The screen is redrawn whenever it changes.
    int (*frame)(const view_t *v, int64_t ms);
    // How long the power-up animation runs (V_INTRO), in milliseconds. 0 = none.
    int intro_ms;
} theme_t;

const theme_t *theme_get(void);
