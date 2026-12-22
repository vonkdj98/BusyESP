// BusyESP: a USB desk light for your Outlook meetings. Firmware v1.4
// Waveshare ESP32-C6-LCD-1.47: ST7789 172x320 over SPI, one RGB LED, BOOT button.
//
// The PC sends one short line over USB serial; the light shows it. Nothing else.
//   PING          -> replies "PONG BusyESP v1.4"
//   FREE          -> green: nothing in the next hour
//   NEXT <min>    -> blue under 60 min, yellow at 15 or less, flashing at 1 or less
//   BUSY <min>    -> red: in a meeting, <min> until it ends (0 = unknown)
//   DIM           -> screen and LED off (PC locked)
//   DEMO          -> cycles every look, for filming; any other command ends it
// Anything else gets "ERR" and changes nothing. No radios are built in.
// If the PC goes quiet for 3 minutes the light says NO DATA instead of a stale colour.
// The BOOT button: a short press turns Do Not Disturb (purple) on for 30 minutes, or off again.
// Holding it for 3 seconds turns the screen a quarter turn; keep going to come full circle.
// The board remembers which way up it is. Every screen lays itself out to fit tall or wide.
//
// v1.3: the light resets its own USB port if a PC that was talking to it goes quiet, so it can't stay deaf.
// v1.2: screen turns in 90-degree steps; layouts fit both ways; themes for personal versions.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "hal/usb_serial_jtag_ll.h"
#include "led_strip.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "font_smooth.h"
#include "light.h"

#define FW_VERSION "v1.4"

// Pins (Waveshare wiki)
#define PIN_MOSI      6
#define PIN_SCLK      7
#define PIN_LCD_CS    14
#define PIN_LCD_DC    15
#define PIN_LCD_RST   21
#define PIN_LCD_BL    22
#define PIN_RGB       8
#define PIN_BOOT_BTN  9

#define PANEL_W       172
#define PANEL_H       320
#define PANEL_GAP     34          // the 172-wide panel sits in the middle of the 240-wide controller
#define MAX_STRIPS    8
#define MAX_STRIP_PX  (320 * 43)  // one strip: 40 rows upright, 43 rows sideways

#define NO_DATA_AFTER_US  (180LL * 1000 * 1000)
#define DND_US            (30LL * 60 * 1000 * 1000)
#define DEMO_STEP_US      (3LL * 1000 * 1000)
#define LONG_PRESS_US     (3LL * 1000 * 1000)

const rgb_t C_GREEN  = {0, 170, 70};
const rgb_t C_BLUE   = {0, 90, 230};
const rgb_t C_YELLOW = {255, 200, 0};
const rgb_t C_RED    = {210, 0, 0};
const rgb_t C_PURPLE = {150, 20, 200};
const rgb_t C_GREY   = {50, 50, 55};
const rgb_t C_BLACK  = {0, 0, 0};
const rgb_t C_WHITE  = {255, 255, 255};

static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_fb;
static SemaphoreHandle_t s_flush_done;
static led_strip_handle_t s_led;
static int s_w = PANEL_W, s_h = PANEL_H, s_rot = 0;
static const theme_t *s_theme;

// What the PC last told us
static view_kind_t s_pc_kind = V_BOOT;
static int s_pc_min = 0;
static int64_t s_last_msg_us = 0;
static int64_t s_dnd_until_us = 0;
static bool s_demo = false;
static int64_t s_demo_start_us = 0;

// ---------- drawing ----------

int lw(void) { return s_w; }
int lh(void) { return s_h; }

static inline uint16_t rgb565(rgb_t c)
{
    uint16_t v = (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3));
    return (uint16_t)((v >> 8) | (v << 8));   // the panel wants big-endian over SPI
}

rgb_t mix(rgb_t a, rgb_t b, int t)
{
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    return (rgb_t){(uint8_t)(a.r + ((b.r - a.r) * t) / 256), (uint8_t)(a.g + ((b.g - a.g) * t) / 256),
                   (uint8_t)(a.b + ((b.b - a.b) * t) / 256)};
}

void put_px(int x, int y, rgb_t c)
{
    if (x >= 0 && y >= 0 && x < s_w && y < s_h) s_fb[y * s_w + x] = rgb565(c);
}

void fill_rect(int x, int y, int w, int h, rgb_t c)
{
    uint16_t px = rgb565(c);
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s_w) w = s_w - x;
    if (y + h > s_h) h = s_h - y;
    for (int yy = y; yy < y + h; yy++) {
        uint16_t *row = s_fb + yy * s_w;
        for (int xx = x; xx < x + w; xx++) row[xx] = px;
    }
}

void fill_screen(rgb_t c) { fill_rect(0, 0, s_w, s_h, c); }

void ring(int cx, int cy, int r_in, int r_out, rgb_t c)
{
    uint16_t px = rgb565(c);
    int lo = r_in * r_in, hi = r_out * r_out;
    for (int y = -r_out; y <= r_out; y++) {
        int yy = cy + y;
        if (yy < 0 || yy >= s_h) continue;
        for (int x = -r_out; x <= r_out; x++) {
            int d = x * x + y * y, xx = cx + x;
            if (d >= lo && d <= hi && xx >= 0 && xx < s_w) s_fb[yy * s_w + xx] = px;
        }
    }
}

void fill_circle(int cx, int cy, int r, rgb_t c) { ring(cx, cy, 0, r, c); }

void ring_segments(int cx, int cy, int r_in, int r_out, int count, const rgb_t *colors)
{
    int lo = r_in * r_in, hi = r_out * r_out;
    const float tau = 6.2831853f;
    for (int y = -r_out; y <= r_out; y++) {
        int yy = cy + y;
        if (yy < 0 || yy >= s_h) continue;
        for (int x = -r_out; x <= r_out; x++) {
            int d = x * x + y * y, xx = cx + x;
            if (d < lo || d > hi || xx < 0 || xx >= s_w) continue;
            float a = atan2f((float)x, (float)-y);       // 0 at the top, clockwise
            if (a < 0) a += tau;
            float f = a / tau * count;
            int i = (int)f;
            float frac = f - i;
            if (frac < 0.10f || frac > 0.90f) continue;  // the gap between segments
            s_fb[yy * s_w + xx] = rgb565(colors[i % count]);
        }
    }
}

// Mix a colour over what's already there. alpha: 0 = leave it, 255 = cover it.
static inline void blend_px(int x, int y, rgb_t c, int alpha)
{
    if (x < 0 || y < 0 || x >= s_w || y >= s_h || alpha <= 0) return;
    uint16_t *px = &s_fb[y * s_w + x];
    if (alpha < 255) {
        uint16_t v = (uint16_t)((*px >> 8) | (*px << 8));
        rgb_t under = {(uint8_t)((v >> 8) & 0xF8), (uint8_t)((v >> 3) & 0xFC), (uint8_t)((v << 3) & 0xF8)};
        c = mix(under, c, alpha + 1);
    }
    *px = rgb565(c);
}

// Letters are kept once, 56 pixels tall with soft edges, and shrunk to `cap` pixels (the height of a capital).
static const font_glyph_t *glyph_for(char c)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    const char *at = c ? strchr(FONT_CHARS, c) : NULL;
    return at ? &FONT_GLYPHS[at - FONT_CHARS] : NULL;
}

static int glyph_advance(char c)   // in master pixels
{
    const font_glyph_t *g = glyph_for(c);
    return g ? g->advance + 2 : FONT_SPACE;
}

int text_width_px(const char *s, int cap)
{
    int w = 0;
    for (; *s; s++) w += glyph_advance(*s);
    return (w * cap + FONT_CAP - 1) / FONT_CAP;
}

static inline int font_px(const font_glyph_t *g, int x, int y)
{
    uint8_t b = FONT_PX[g->at + (uint32_t)(y * ((g->w + 1) / 2) + x / 2)];
    return (x & 1) ? b & 15 : b >> 4;
}

void text_at_px(const char *s, int x, int y, int cap, rgb_t c)
{
    if (cap < 1) return;
    int step = FONT_CAP * 256 / cap;                       // master pixels per screen pixel, in 256ths
    int pen = 0;
    for (; *s; pen += glyph_advance(*s), s++) {
        const font_glyph_t *g = glyph_for(*s);
        if (!g) continue;
        int left = pen + g->left;                          // where the letter starts, in master pixels
        int dx0 = left * cap / FONT_CAP - 1, dx1 = (left + g->w) * cap / FONT_CAP + 1;
        int dy0 = -(FONT_ABOVE * cap / FONT_CAP) - 1, dy1 = (FONT_H - FONT_ABOVE) * cap / FONT_CAP + 1;
        for (int dy = dy0; dy <= dy1; dy++) {
            int sy0 = dy * step + FONT_ABOVE * 256, sy1 = sy0 + step;
            if (sy0 < 0) sy0 = 0;
            if (sy1 > FONT_H * 256) sy1 = FONT_H * 256;
            if (sy0 >= sy1) continue;
            for (int dx = dx0; dx <= dx1; dx++) {
                int sx0 = dx * step - left * 256, sx1 = sx0 + step;
                if (sx0 < 0) sx0 = 0;
                if (sx1 > g->w * 256) sx1 = g->w * 256;
                if (sx0 >= sx1) continue;
                uint32_t sum = 0;                          // how much of this screen pixel the letter covers
                for (int yy = sy0 >> 8; yy << 8 < sy1; yy++) {
                    int hy = (sy1 < (yy + 1) << 8 ? sy1 : (yy + 1) << 8) - (sy0 > yy << 8 ? sy0 : yy << 8);
                    uint32_t line = 0;
                    for (int xx = sx0 >> 8; xx << 8 < sx1; xx++) {
                        int v = font_px(g, xx, yy);
                        if (v) line += (uint32_t)(v * ((sx1 < (xx + 1) << 8 ? sx1 : (xx + 1) << 8) - (sx0 > xx << 8 ? sx0 : xx << 8)));
                    }
                    sum += (line >> 4) * (uint32_t)hy >> 4;
                }
                blend_px(x + dx, y + dy, c, (int)((uint64_t)sum * 256 * 17 / ((uint32_t)step * (uint32_t)step)));
            }
        }
    }
}

int text_width(const char *s, int scale) { return text_width_px(s, 7 * scale); }
void text_at(const char *s, int x, int y, int scale, rgb_t c) { text_at_px(s, x, y, 7 * scale, c); }

void text_c(const char *s, int y, int scale, rgb_t c)
{
    int cap = 7 * scale;
    while (text_width_px(s, cap) > s_w - 6 && cap > 7) cap--;
    text_at_px(s, (s_w - text_width_px(s, cap)) / 2, y, cap, c);
}

// A picture is stored row by row as runs: 0 ends the row; 1-63 skips that many pixels; 64+n is n solid
// pixels (2 bytes each); 128+n is n see-through ones (2 bytes of colour and 1 of how solid it is).
void draw_sprite(const sprite_t *sp, int x, int y)
{
    const uint8_t *d = sp->data;
    for (int row = 0; row < sp->h; row++) {
        int xx = x;
        for (uint8_t op; (op = *d++) != 0;) {
            int n = op & 63;
            if (op < 64) { xx += n; continue; }
            for (; n > 0; n--, xx++) {
                uint16_t v;
                if (sp->pal) {
                    v = sp->pal[*d++];
                } else {
                    v = (uint16_t)(d[0] << 8 | d[1]);
                    d += 2;
                }
                rgb_t c = {(uint8_t)((v >> 8) & 0xF8), (uint8_t)((v >> 3) & 0xFC), (uint8_t)((v << 3) & 0xF8)};
                blend_px(xx, y + row, c, op < 128 ? 255 : *d++);
            }
        }
    }
}

static bool on_flush_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_flush_done, &woken);
    return woken == pdTRUE;
}

static int s_flush_w = 0, s_flush_y0 = 0, s_flush_y1 = PANEL_H;   // what the next flush sends (w 0 = full width)
static uint16_t *s_part;                                          // a narrow part gets packed together here first
#define PART_PX (PANEL_W * PANEL_W)

void flush_only(int w, int y0, int y1)
{
    s_flush_w = w;
    s_flush_y0 = y0 < 0 ? 0 : y0;
    s_flush_y1 = y1;
}

static void flush(void)
{
    int rows = (s_h == PANEL_H) ? 40 : 43;
    int sent = 0;
    int y0 = s_flush_y0, end = s_flush_y1 > s_h ? s_h : s_flush_y1;
    int w = s_flush_w > 0 && s_flush_w < s_w ? s_flush_w : s_w;
    const uint16_t *from = s_fb + y0 * s_w;
    if (w < s_w && s_part && w * (end - y0) <= PART_PX) {
        for (int y = y0; y < end; y++) memcpy(s_part + (y - y0) * w, s_fb + y * s_w, (size_t)w * sizeof(uint16_t));
        from = s_part;
    } else {
        w = s_w;
    }
    for (int y = y0; y < end; y += rows, sent++) {
        int y1 = y + rows > end ? end : y + rows;
        esp_lcd_panel_draw_bitmap(s_panel, 0, y, w, y1, from + (y - y0) * w);
    }
    for (int i = 0; i < sent; i++) xSemaphoreTake(s_flush_done, pdMS_TO_TICKS(200));
    s_flush_w = 0;
    s_flush_y0 = 0;
    s_flush_y1 = PANEL_H;
}

void set_led(rgb_t c)
{
    // The bead is very bright: run it at about a sixth.
    led_strip_set_pixel(s_led, 0, c.r / 6, c.g / 6, c.b / 6);
    led_strip_refresh(s_led);
}

static void backlight(bool on) { gpio_set_level(PIN_LCD_BL, on ? 1 : 0); }

// ---------- screens as stacked lines ----------

static void add_line(screen_t *s, const char *text, int scale, rgb_t color, bool tight)
{
    if (s->n >= MAX_LINES) return;
    line_t *l = &s->lines[s->n++];
    snprintf(l->text, sizeof l->text, "%s", text);
    l->scale = (uint8_t)scale;
    l->color = color;
    l->tight = tight && s->n > 1;
}

void screen_add(screen_t *s, const char *text, int scale, rgb_t color) { add_line(s, text, scale, color, false); }
void screen_add_tight(screen_t *s, const char *text, int scale, rgb_t color) { add_line(s, text, scale, color, true); }

// Stack the lines down the middle of whatever the theme's picture leaves free. Each line shrinks until it
// fits across; then, if the stack is too tall, the biggest lines shrink until it fits. Spare height goes
// evenly above, between and below the groups; a tight line sits close under the one above.
void layout_screen(const screen_t *s)
{
    fill_screen(s->bg);
    if (s->n == 0) return;
    int cap[MAX_LINES];
    int left = s->left_reserve, across = s_w - left;
    for (int i = 0; i < s->n; i++) {
        cap[i] = 7 * s->lines[i].scale;
        while (cap[i] > 7 && text_width_px(s->lines[i].text, cap[i]) > across - 12) cap[i]--;
    }
    int top = s->top_reserve, avail = s_h - top - 8;
    int total, groups;
    for (;;) {
        total = 0;
        groups = 1;
        for (int i = 0; i < s->n; i++) {
            total += cap[i];
            if (i > 0 && s->lines[i].tight) total += cap[i] / 2;
            if (i > 0 && !s->lines[i].tight) groups++;
        }
        if (total + (groups + 1) * 8 <= avail) break;
        int big = 0;
        for (int i = 1; i < s->n; i++) if (cap[i] > cap[big]) big = i;
        if (cap[big] <= 7) break;
        cap[big]--;
    }
    int gap = (avail - total) / (groups + 1);
    int y = top + 4 + gap;
    for (int i = 0; i < s->n; i++) {
        if (i > 0) y += s->lines[i].tight ? cap[i] / 2 : gap;
        text_at_px(s->lines[i].text, left + (across - text_width_px(s->lines[i].text, cap[i])) / 2, y, cap[i], s->lines[i].color);
        y += cap[i];
    }
}

void default_screen(const view_t *v, screen_t *s)
{
    char num[16];
    s->backlight = true;
    switch (v->kind) {
    case V_INTRO:
    case V_BOOT: {
        rgb_t dim = {150, 150, 160};
        s->bg = C_BLACK; s->led = C_BLACK;
        screen_add(s, "HELLO", 5, C_WHITE);
        screen_add(s, "WAITING", 2, dim);
        screen_add_tight(s, "FOR PC", 2, dim);
        break;
    }
    case V_FREE:
        s->bg = C_GREEN; s->led = C_GREEN;
        screen_add(s, "FREE", 7, C_BLACK);
        screen_add(s, "NO MEETINGS", 2, C_BLACK);
        screen_add_tight(s, "SOON", 2, C_BLACK);
        break;
    case V_NEXT: {
        bool soon = v->minutes <= 15;
        rgb_t bg = soon ? C_YELLOW : C_BLUE, fg = soon ? C_BLACK : C_WHITE;
        if (v->flash_off) { bg = C_BLACK; fg = C_YELLOW; }
        s->bg = bg; s->led = v->flash_off ? C_BLACK : bg;
        snprintf(num, sizeof num, "%d", v->minutes);
        screen_add(s, "NEXT IN", 3, fg);
        screen_add(s, num, strlen(num) > 2 ? 8 : 12, fg);
        screen_add(s, v->minutes == 1 ? "MINUTE" : "MIN", 4, fg);
        break;
    }
    case V_BUSY:
        s->bg = C_RED; s->led = C_RED;
        screen_add(s, "IN A", 4, C_WHITE);
        screen_add_tight(s, "MEETING", 3, C_WHITE);
        if (v->minutes > 0) {
            snprintf(num, sizeof num, "%d", v->minutes);
            screen_add(s, "ENDS IN", 3, C_WHITE);
            screen_add_tight(s, num, 8, C_WHITE);
            screen_add_tight(s, "MIN", 3, C_WHITE);
        }
        break;
    case V_DND:
        s->bg = C_PURPLE; s->led = C_PURPLE;
        snprintf(num, sizeof num, "%d MIN", v->minutes);
        screen_add(s, "DO NOT", 4, C_WHITE);
        screen_add_tight(s, "DISTURB", 3, C_WHITE);
        screen_add(s, num, 3, C_WHITE);
        break;
    case V_DIM:
        s->bg = C_BLACK; s->led = C_BLACK; s->backlight = false;
        break;
    case V_NODATA:
        s->bg = C_GREY; s->led = C_BLACK;
        screen_add(s, "NO DATA", 3, C_WHITE);
        screen_add_tight(s, "CHECK USB", 2, C_WHITE);
        break;
    }
}

static void draw_view(const view_t *v)
{
    screen_t s = {0};
    default_screen(v, &s);
    // A theme starts from the plain look and changes what it wants (s->n = 0 to start over).
    if (s_theme->screen) s_theme->screen(v, &s);
    layout_screen(&s);
    if (s_theme->decorate) s_theme->decorate(v, &s);
    backlight(s.backlight);
    set_led(s.led);
    flush();
}

static view_t steady_view(int64_t now)
{
    view_t v = {.kind = s_pc_kind, .minutes = s_pc_min, .flash_off = false};

    if (now / 1000 < s_theme->intro_ms) {
        v.kind = V_INTRO;
        return v;
    }
    if (s_dnd_until_us > now) {
        v.kind = V_DND;
        v.minutes = (int)((s_dnd_until_us - now + 59999999) / 60000000);
        return v;
    }
    if (s_demo) {
        static const view_t steps[] = {
            {V_FREE, 0, false, 0}, {V_NEXT, 42, false, 0}, {V_NEXT, 12, false, 0},
            {V_NEXT, 1, false, 0}, {V_BUSY, 25, false, 0}, {V_DND, 30, false, 0},
        };
        int i = (int)(((now - s_demo_start_us) / DEMO_STEP_US) % (sizeof steps / sizeof steps[0]));
        v = steps[i];
    } else if (s_pc_kind != V_BOOT && now - s_last_msg_us > NO_DATA_AFTER_US) {
        v.kind = V_NODATA;
        v.minutes = 0;
        return v;
    }
    if (v.kind == V_NEXT && v.minutes > 60) v.kind = V_FREE;
    return v;
}

// The 1-minute warning flashes when it first comes up, then stays solid yellow until the meeting starts.
#define WARN_FLASH_US (5 * 1000000LL)
static view_t current_view(int64_t now)
{
    static int64_t warned_us = -1;      // when this warning came up; the PC repeating it doesn't restart it
    view_t v = steady_view(now);
    if (v.kind != V_NEXT || v.minutes > 1) {
        warned_us = -1;
        return v;
    }
    if (warned_us < 0) warned_us = now;
    v.flash_off = now - warned_us < WARN_FLASH_US && ((now - warned_us) / 500000) % 2 == 1;
    return v;
}

// ---------- the protocol ----------

static int64_t s_reply_us = 0;    // when the last reply was handed to USB; 0 once the PC has picked it up

static void reply(const char *s)
{
    usb_serial_jtag_write_bytes(s, strlen(s), pdMS_TO_TICKS(20));
    s_reply_us = esp_timer_get_time();
}

// ---------- keeping the USB port alive ----------
// Now and then the chip's USB side stops answering while everything else keeps running (seen while handling the
// bare board). The PC still lists the light, but no message gets through until a replug. The driver never notices,
// so when a PC that was talking to us goes quiet, we unplug and replug ourselves in software, once.
// Plain link drops recover on their own, and a sleeping PC is left alone so we never wake it.

#define USB_SETTLE_US   (4LL * 1000 * 1000)   // after a reset, give the PC this long before judging the link again

#ifdef LIGHT_USBTEST
#define USB_QUIET_US    (15LL * 1000 * 1000)
#else
#define USB_QUIET_US    (75LL * 1000 * 1000)  // the PC checks in every 30 s, so this is two missed in a row
#endif

static int64_t s_usb_reset_us = 0;
#ifdef LIGHT_USBTEST
static int s_usb_resets, s_usb_why;   // 1 reply stuck, 2 PC went quiet
#endif
static bool s_usb_fix = true;       // only a test build ever turns this off

static void usb_start(void)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
}

// Let go of the USB line (the pull-up on D+ is what tells the PC something is plugged in), or take it back.
static void usb_let_go(bool off)
{
    const usb_serial_jtag_pull_override_vals_t none = {.dp_pu = 0, .dm_pu = 0, .dp_pd = 1, .dm_pd = 1};
    const usb_serial_jtag_pull_override_vals_t normal = {.dp_pu = 1, .dm_pu = 0, .dp_pd = 0, .dm_pd = 0};
    usb_serial_jtag_ll_phy_enable_pull_override(off ? &none : &normal);
    if (!off) usb_serial_jtag_ll_phy_disable_pull_override();   // back to the chip's own settings
}

static void usb_reset(void)
{
    usb_serial_jtag_driver_uninstall();
    usb_serial_jtag_ll_reset_register();
    usb_let_go(true);                           // off the bus for a moment, so the PC sees a clean plug-in
    vTaskDelay(pdMS_TO_TICKS(200));
    usb_serial_jtag_ll_reset_register();        // start fresh; this also takes the line back
    usb_start();
    s_usb_reset_us = esp_timer_get_time();
    s_reply_us = 0;
}

// Called on every pass of the main loop. Returns true if it reset the port.
static bool usb_check(int64_t now)
{
    static bool quiet_done = false;
    static int64_t link_since_us = 0;
    if (!usb_serial_jtag_is_connected()) {    // no PC, or it's asleep
        link_since_us = 0;
        s_reply_us = 0;
        return false;
    }
    if (link_since_us == 0) link_since_us = now;
    if (!s_usb_fix || now - s_usb_reset_us < USB_SETTLE_US) return false;

    // 1. A reply the PC hasn't picked up in 2 seconds: sending is stuck.
    if (s_reply_us && usb_serial_jtag_wait_tx_done(0) == ESP_OK) s_reply_us = 0;
    bool fix = s_reply_us && now - s_reply_us > 2000000;
    // 2. The PC was talking, it's awake, and it went quiet: try once, in case we're the ones who can't hear.
    int64_t since = s_last_msg_us > link_since_us ? s_last_msg_us : link_since_us;
    bool quiet = s_pc_kind != V_BOOT && now - since > USB_QUIET_US;
    if (!quiet) quiet_done = false;
    else if (!quiet_done) { quiet_done = true; fix = true; }

    if (fix) {
#ifdef LIGHT_USBTEST
        s_usb_resets++;
        s_usb_why = quiet ? 2 : 1;
#endif
        usb_reset();
    }
    return fix;
}

static bool parse_minutes(const char *s, int *out)
{
    if (*s == '\0') return false;
    int v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10 + (*p - '0');
        if (v > 999) return false;
    }
    *out = v;
    return true;
}

static void handle_line(const char *line, int64_t now)
{
    int m = 0;
    if (strcmp(line, "PING") == 0) {
#ifdef LIGHT_USBTEST   // LIGHT_USBTEST pong: also say how often the port was reset, and why
        char b[80]; snprintf(b, sizeof b, "PONG BusyESP " FW_VERSION " resets=%d why=%d up=%ds\n", s_usb_resets, s_usb_why, (int)(esp_timer_get_time() / 1000000)); reply(b);
#else
        reply("PONG BusyESP " FW_VERSION "\n");
#endif
        return;
    }
    if (strcmp(line, "DEMO") == 0) {
        s_demo = true;
        s_demo_start_us = now;
        reply("OK\n");
        return;
    }

    if (strcmp(line, "FREE") == 0) {
        s_pc_kind = V_FREE; s_pc_min = 0;
    } else if (strncmp(line, "NEXT ", 5) == 0 && parse_minutes(line + 5, &m)) {
        s_pc_kind = V_NEXT; s_pc_min = m;
    } else if (strncmp(line, "BUSY ", 5) == 0 && parse_minutes(line + 5, &m)) {
        s_pc_kind = V_BUSY; s_pc_min = m;
    } else if (strcmp(line, "DIM") == 0) {
        s_pc_kind = V_DIM; s_pc_min = 0;
    } else {
        reply("ERR\n");
        return;
    }
    s_demo = false;
    s_last_msg_us = now;
    reply("OK\n");
}

// ---------- which way up (saved, so it survives unplugging) ----------

// Quarter turns: swap the axes for sideways, mirror to pick the direction.
static const struct { bool swap, mx, my; } ROT[4] = {
    {false, false, false}, {true, true, false}, {false, true, true}, {true, false, true},
};

static void set_rotation(int r, bool save)
{
    s_rot = r & 3;
    bool sw = ROT[s_rot].swap;
    s_w = sw ? PANEL_H : PANEL_W;
    s_h = sw ? PANEL_W : PANEL_H;
    esp_lcd_panel_swap_xy(s_panel, sw);
    esp_lcd_panel_mirror(s_panel, ROT[s_rot].mx, ROT[s_rot].my);
    // The 34 spare controller columns move to the other axis when the picture is sideways.
    esp_lcd_panel_set_gap(s_panel, sw ? 0 : PANEL_GAP, sw ? PANEL_GAP : 0);
    if (save) {
        nvs_handle_t h;
        if (nvs_open("light", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_u8(h, "rot", (uint8_t)s_rot);
            nvs_commit(h);
            nvs_close(h);
        }
    }
}

static void load_rotation(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    uint8_t r = 0;
    nvs_handle_t h;
    if (err == ESP_OK && nvs_open("light", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "rot", &r);
        nvs_close(h);
    }
    set_rotation(r, false);
}

// ---------- setup ----------

static void lcd_init(void)
{
    gpio_config_t bl = {.pin_bit_mask = 1ULL << PIN_LCD_BL, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&bl);
    backlight(false);

    spi_bus_config_t bus = {
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = MAX_STRIP_PX * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    s_flush_done = xSemaphoreCreateCounting(MAX_STRIPS, 0);

    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = PIN_LCD_DC,
        .cs_gpio_num = PIN_LCD_CS,
        .pclk_hz = 40 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = MAX_STRIPS + 2,
        .on_color_trans_done = on_flush_done,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(s_panel, PANEL_GAP, 0));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    s_fb = heap_caps_malloc(PANEL_W * PANEL_H * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    assert(s_fb);
    s_part = heap_caps_malloc(PART_PX * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);   // fine without it, just slower
}

static void led_init(void)
{
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = PIN_RGB,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_led));
    led_strip_clear(s_led);
}

static void button_init(void)
{
    gpio_config_t btn = {
        .pin_bit_mask = 1ULL << PIN_BOOT_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn);
}

void app_main(void)
{
    s_theme = theme_get();
    lcd_init();
    load_rotation();
    led_init();
    button_init();

    usb_start();
    s_usb_reset_us = esp_timer_get_time();

    char line[33];
    size_t len = 0;
    bool overflow = false;
    bool btn_was_down = false, btn_long_done = false;
    int64_t btn_changed_us = 0;
    view_t shown = {.kind = (view_kind_t)-1};
    bool was_animating = false;

    while (true) {
        int64_t now = esp_timer_get_time();

        // 1. Read whatever the PC sent, one line at a time.
        uint8_t buf[64];
        int n = usb_serial_jtag_read_bytes(buf, sizeof buf, pdMS_TO_TICKS(was_animating ? 5 : 30));
        for (int i = 0; i < n; i++) {
            char c = (char)buf[i];
            if (c == '\n' || c == '\r') {
                if (!overflow && len > 0) {
                    line[len] = '\0';
                    handle_line(line, now);
                } else if (overflow) {
                    reply("ERR\n");
                }
                len = 0;
                overflow = false;
            } else if (c < 0x20 || c > 0x7E || len >= sizeof line - 1) {
                overflow = true;   // junk or too long: drop the whole line
            } else if (!overflow) {
                line[len++] = c;
            }
        }

#ifdef LIGHT_USBTEST
        // Test builds only: at 8 s, make the chip forget its USB address without the PC noticing, which looks just
        // like the real failure. Round 0 has the fix off, round 1 has it on; a 1-second deep sleep in between.
        static RTC_DATA_ATTR int round_no;
        static bool broke;
        if (round_no < 2) {
            s_usb_fix = round_no == 1;
            if (!broke && now > 8000000) { broke = true; usb_serial_jtag_ll_reset_register(); }
            if (now > (round_no ? 40 : 30) * 1000000LL) { round_no++; esp_deep_sleep(1000000); }
        }
#endif
        if (usb_check(now)) {    // the port was reset: drop any half-received line
            len = 0;
            overflow = false;
        }

        // 2. BOOT button. Short press: Do Not Disturb for 30 minutes, or cancel it.
        //    Hold for 3 seconds: a quarter turn (fires while still held, so you see it move).
        bool down = gpio_get_level(PIN_BOOT_BTN) == 0;
        if (down != btn_was_down && now - btn_changed_us > 30000) {
            if (!down && !btn_long_done) {
                s_dnd_until_us = (s_dnd_until_us > now) ? 0 : now + DND_US;
            }
            btn_changed_us = now;
            btn_was_down = down;
            btn_long_done = false;
        }
        if (down && !btn_long_done && now - btn_changed_us >= LONG_PRESS_US) {
            btn_long_done = true;
            set_rotation(s_rot + 1, true);
            shown.kind = (view_kind_t)-1;   // redraw the whole screen the new way round
        }

        // 3. A theme's animation draws its own frames; otherwise redraw only on a change.
        view_t v = current_view(now);
        if (s_theme->frame) v.frame = s_theme->frame(&v, now / 1000);
        if (s_theme->animate && s_theme->animate(&v, now / 1000)) {
            if (v.kind != V_DIM) backlight(true);
            flush();
#ifdef LIGHT_BENCH   // test builds only: say how many frames a second we really draw
            static int frames; static int64_t since;
            frames++;
            if (now - since >= 500000) {
                char b[32]; snprintf(b, sizeof b, "FPS %d\n", (int)(frames * 1000000LL / (now - since)));
                reply(b); frames = 0; since = now;
            }
#endif
            was_animating = true;
            shown.kind = (view_kind_t)-1;
            continue;
        }
        was_animating = false;
        if (v.kind != shown.kind || v.minutes != shown.minutes || v.flash_off != shown.flash_off ||
            v.frame != shown.frame) {
            draw_view(&v);
            shown = v;
        }
    }
}
