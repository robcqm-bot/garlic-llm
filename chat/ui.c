// Garlic LLM user interface (see ui.h). Software rendering into `back` (1920 x 1080, 0x80RRGGBB): a dark,
// blue theme; anti-aliased shapes from signed distances; bitmap fonts from pc/export_chat.py; a small markdown
// renderer (headings, lists, bold, italics, code, quotes, tables); the chat, the keyboard and the voice screens.
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32   // (this file also builds for Windows, which uses malloc instead)
#include <orbis/libkernel.h>
#endif

// ---- theme ---------------------------------------------------------------------------------------------------
#define C_BG_TOP 0x0B1C3A
#define C_BG_BOT 0x040A18
#define C_ACCENT 0x0070D1
#define C_ACCENT_HI 0x3FA9F5
#define C_TEXT 0xE8EFFA
#define C_TEXT_DIM 0xA3B5D2
#define C_TEXT_MUTED 0x6A80A3
#define C_SURFACE 0x0E1D3A
#define C_SURFACE_HI 0x15284B
#define C_LINE 0x1C3358
#define C_LINE_HI 0x2A4672
#define C_USER 0x0B5DC6
#define C_PANEL 0x0A1631
#define C_KEY 0x152A4E
#define C_KEY_SPECIAL 0x0F1F3E
#define C_GREEN 0x3DDC97
#define C_RED 0xFF6B76
#define C_CROSS 0x8AB4FF
#define C_CIRCLE 0xFF7A85
#define C_TRIANGLE 0x45D6A0
#define C_SQUARE 0xF59ADB

#define HEADER_H 100
#define FOOTER_H 84
#define COL_W 1440
#define COL_X ((SCREEN_W - COL_W) / 2)
#define AI_INDENT 84
#define USER_MAX_W 1000
#define BUB_PAD_X 28
#define BUB_PAD_Y 16
#define MSG_GAP 40

int ui_lang = LANG_ES;
const char* ui_error = "";

// ---- strings ---------------------------------------------------------------------------------------------------
#include "ui_strings.inc"
// ---- pixels and shapes -------------------------------------------------------------------------------------------

static int clip_x0, clip_y0, clip_x1 = SCREEN_W, clip_y1 = SCREEN_H;
static int text_alpha = 255;   // multiplies text and shapes drawn by the fading toast

static void set_clip(int x0, int y0, int x1, int y1) {
    clip_x0 = x0 < 0 ? 0 : x0, clip_y0 = y0 < 0 ? 0 : y0;
    clip_x1 = x1 > SCREEN_W ? SCREEN_W : x1, clip_y1 = y1 > SCREEN_H ? SCREEN_H : y1;
}
static void no_clip(void) { set_clip(0, 0, SCREEN_W, SCREEN_H); }

static inline void blend(uint32_t* d, uint32_t rgb, uint32_t a) {
    if (a >= 255) {
        *d = 0x80000000 | rgb;
        return;
    }
    uint32_t s = *d, ia = 255 - a;
    uint32_t r = ((s >> 16 & 255) * ia + (rgb >> 16 & 255) * a) * 257 >> 16;
    uint32_t g = ((s >> 8 & 255) * ia + (rgb >> 8 & 255) * a) * 257 >> 16;
    uint32_t b = ((s & 255) * ia + (rgb & 255) * a) * 257 >> 16;
    *d = 0x80000000 | r << 16 | g << 8 | b;
}

static void fill_a(int x, int y, int w, int h, uint32_t rgb, int alpha) {
    int x0 = x < clip_x0 ? clip_x0 : x, y0 = y < clip_y0 ? clip_y0 : y;
    int x1 = x + w > clip_x1 ? clip_x1 : x + w, y1 = y + h > clip_y1 ? clip_y1 : y + h;
    alpha = alpha * text_alpha / 255;
    for (int j = y0; j < y1; j++) {
        uint32_t* row = back + j * SCREEN_W;
        if (alpha >= 255)
            for (int i = x0; i < x1; i++) row[i] = 0x80000000 | rgb;
        else
            for (int i = x0; i < x1; i++) blend(row + i, rgb, alpha);
    }
}
static void fill(int x, int y, int w, int h, uint32_t rgb) { fill_a(x, y, w, h, rgb, 255); }

static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Signed distance from (px, py) to a rounded box (centre, half size, corner radius r); negative inside.
static inline float rbox_sd(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float qx = fabsf(px - cx) - (hw - r), qy = fabsf(py - cy) - (hh - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float in = qx > qy ? qx : qy;
    if (in > 0) in = 0;
    float out = ox == 0 ? oy : oy == 0 ? ox : sqrtf(ox * ox + oy * oy);
    return out + in - r;
}

// Rounded rectangle, filled (thick 0) or outlined; radii top-left, top-right, bottom-right, bottom-left.
static void rrect4(int x, int y, int w, int h, const int rad[4], int thick, uint32_t rgb, int alpha) {
    if (w <= 0 || h <= 0) return;
    alpha = alpha * text_alpha / 255;
    float cx = x + w * 0.5f, cy = y + h * 0.5f, hw = w * 0.5f, hh = h * 0.5f;
    int rmax = rad[0];
    for (int k = 1; k < 4; k++)
        if (rad[k] > rmax) rmax = rad[k];
    int band = (thick > rmax ? thick : rmax) + 1;
    int y0 = y < clip_y0 ? clip_y0 : y, y1 = y + h > clip_y1 ? clip_y1 : y + h;
    int xa = x < clip_x0 ? clip_x0 : x, xb = x + w > clip_x1 ? clip_x1 : x + w;
    for (int py = y0; py < y1; py++) {
        uint32_t* row = back + py * SCREEN_W;
        float fy = py + 0.5f;
        int top = fy < cy;
        int edge_row = py < y + band || py >= y + h - band;
        for (int px = xa; px < xb; px++) {
            if (!edge_row && px >= x + band && px < x + w - band) {   // the plain middle of the row
                if (thick) {
                    px = x + w - band - 1;
                    continue;
                }
                int stop = x + w - band < xb ? x + w - band : xb;
                for (; px < stop; px++) blend(row + px, rgb, alpha);
                px--;
                continue;
            }
            float fx = px + 0.5f;
            float r = (float)(fx < cx ? (top ? rad[0] : rad[3]) : (top ? rad[1] : rad[2]));
            if (r > hw) r = hw;
            if (r > hh) r = hh;
            float d = rbox_sd(fx, fy, cx, cy, hw, hh, r);
            float cov = clamp01(0.5f - d);
            if (thick) cov -= clamp01(0.5f - (d + thick));
            if (cov > 0.004f) blend(row + px, rgb, (uint32_t)(cov * alpha));
        }
    }
}
static void rrect(int x, int y, int w, int h, int r, uint32_t rgb, int alpha) {
    int rad[4] = {r, r, r, r};
    rrect4(x, y, w, h, rad, 0, rgb, alpha);
}
static void rrect_line(int x, int y, int w, int h, int r, int thick, uint32_t rgb, int alpha) {
    int rad[4] = {r, r, r, r};
    rrect4(x, y, w, h, rad, thick, rgb, alpha);
}

// Disc (thick 0) or ring of radius r around (cx, cy). Per row, only the pixels near an edge need their distance:
// further out they are not covered, and the inner span is either fully covered (a disc: cov 1) or the ring's hole
// (cov 0). The margins of 0.01 px keep those spans strictly where the per-pixel formula gives exactly 1 or 0, so the
// result is the same as computing every pixel (this keeps the voice screen's big halo discs cheap to draw).
static void circle(float cx, float cy, float r, float thick, uint32_t rgb, int alpha) {
    alpha = alpha * text_alpha / 255;
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1), y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    if (x0 < clip_x0) x0 = clip_x0;
    if (y0 < clip_y0) y0 = clip_y0;
    if (x1 > clip_x1) x1 = clip_x1;
    if (y1 > clip_y1) y1 = clip_y1;
    const float ro = r + 0.51f, ri = thick > 0 ? r - thick - 0.51f : r - 0.51f;
    for (int py = y0; py < y1; py++) {
        float dy = py + 0.5f - cy, ady = fabsf(dy);
        if (ady >= ro) continue;   // the whole row is outside (d > 0.5: cov 0)
        float ho = sqrtf(ro * ro - dy * dy);
        int o0 = (int)floorf(cx - ho - 0.5f), o1 = (int)ceilf(cx + ho - 0.5f) + 1;   // outside [o0, o1): cov 0
        if (o0 < x0) o0 = x0;
        if (o1 > x1) o1 = x1;
        int a0 = o1, a1 = o1;   // [a0, a1): the inner span
        if (ri > ady) {
            float hi = sqrtf(ri * ri - dy * dy);
            a0 = (int)ceilf(cx - hi - 0.5f), a1 = (int)floorf(cx + hi - 0.5f) + 1;
            if (a0 < o0) a0 = o0;
            if (a1 > o1) a1 = o1;
            if (a1 < a0) a1 = a0;
        }
        uint32_t* row = back + py * SCREEN_W;
        for (int px = o0; px < o1; px++) {
            if (px == a0) {
                if (thick <= 0)
                    for (; px < a1; px++) blend(row + px, rgb, (uint32_t)(1.0f * alpha));
                px = a1;
                if (px >= o1) break;
            }
            float dx = px + 0.5f - cx;
            float d = sqrtf(dx * dx + dy * dy) - r;
            float cov = clamp01(0.5f - d);
            if (thick > 0) cov -= clamp01(0.5f - (d + thick));
            if (cov > 0.004f) blend(row + px, rgb, (uint32_t)(cov * alpha));
        }
    }
}

// Line with round ends, width wd.
static void line(float x0, float y0, float x1, float y1, float wd, uint32_t rgb, int alpha) {
    alpha = alpha * text_alpha / 255;
    float r = wd * 0.5f;
    int bx0 = (int)floorf(fminf(x0, x1) - r - 1), bx1 = (int)ceilf(fmaxf(x0, x1) + r + 1);
    int by0 = (int)floorf(fminf(y0, y1) - r - 1), by1 = (int)ceilf(fmaxf(y0, y1) + r + 1);
    if (bx0 < clip_x0) bx0 = clip_x0;
    if (by0 < clip_y0) by0 = clip_y0;
    if (bx1 > clip_x1) bx1 = clip_x1;
    if (by1 > clip_y1) by1 = clip_y1;
    float vx = x1 - x0, vy = y1 - y0, len2 = vx * vx + vy * vy;
    for (int py = by0; py < by1; py++)
        for (int px = bx0; px < bx1; px++) {
            float wx = px + 0.5f - x0, wy = py + 0.5f - y0;
            float t = len2 > 0 ? (wx * vx + wy * vy) / len2 : 0;
            t = clamp01(t);
            float dx = wx - vx * t, dy = wy - vy * t;
            float cov = clamp01(r - sqrtf(dx * dx + dy * dy) + 0.5f);
            if (cov > 0.004f) blend(back + py * SCREEN_W + px, rgb, (uint32_t)(cov * alpha));
        }
}

// ---- background: a dark blue gradient with a soft glow, computed once --------------------------------------------

static uint32_t* bg;

// The four 8 MB screen copies (the frame being drawn, this background, the backdrop of modal screens and the
// keyboard's picture) come from a 32 MiB block of direct memory of their own, CPU cached (WB Onion) like malloc's, so
// they stay out of the system RAM (flexible memory), where the 9B's dictation weights leave ~20 MiB free.
// The engine then leaves 32 MiB less for the system (ui_screen_pool_mb). Without the block: malloc.
static uint8_t* scr_pool;
static int scr_tried, scr_used;
#define SCR_POOL (32u << 20)
#define SCR_ONE (((size_t)SCREEN_W * SCREEN_H * 4 + 0xFFFF) & ~(size_t)0xFFFF)

int ui_screen_pool_mb(void) {
#ifndef _WIN32
    if (!scr_tried) {
        scr_tried = 1;
        off_t off = 0;
        void* m = NULL;
        if (!sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), SCR_POOL, 0x200000, 0 /* WB Onion */, &off)) {
            if (!sceKernelMapDirectMemory(&m, SCR_POOL, 0x03 /* CPU read/write */, 0, off, 0x200000)) scr_pool = m;
            else sceKernelReleaseDirectMemory(off, SCR_POOL);
        }
    }
#endif
    return scr_pool ? (int)(SCR_POOL >> 20) : 0;
}

static int in_pool(const void* p) { return scr_pool && (const uint8_t*)p >= scr_pool && (const uint8_t*)p < scr_pool + SCR_POOL; }

uint32_t* ui_screen_buf(void) {
    ui_screen_pool_mb();
    if (scr_pool && (size_t)(scr_used + 1) * SCR_ONE <= SCR_POOL) return (uint32_t*)(scr_pool + SCR_ONE * scr_used++);
    return malloc(SCREEN_W * SCREEN_H * 4);
}

static void make_background(void) {
    bg = ui_screen_buf();
    uint32_t seed = 1;
    for (int y = 0; y < SCREEN_H; y++) {
        float t = (float)y / (SCREEN_H - 1);
        float base[3] = {(C_BG_TOP >> 16 & 255) + ((C_BG_BOT >> 16 & 255) - (C_BG_TOP >> 16 & 255)) * t,
                         (C_BG_TOP >> 8 & 255) + ((C_BG_BOT >> 8 & 255) - (C_BG_TOP >> 8 & 255)) * t,
                         (C_BG_TOP & 255) + ((C_BG_BOT & 255) - (C_BG_TOP & 255)) * t};
        for (int x = 0; x < SCREEN_W; x++) {
            float dx = (x - SCREEN_W * 0.5f) / (SCREEN_W * 0.75f), dy = (y + 200.0f) / (SCREEN_H * 1.1f);
            float g = 1.0f - (dx * dx + dy * dy);
            g = g > 0 ? g * g * 0.55f : 0;
            seed = seed * 1664525u + 1013904223u;
            float dither = ((seed >> 24) / 255.0f - 0.5f) * 1.2f;   // breaks up banding in the gradient
            int r = (int)(base[0] + g * 6 + dither), gr = (int)(base[1] + g * 34 + dither), b = (int)(base[2] + g * 80 + dither);
            r = r < 0 ? 0 : r > 255 ? 255 : r, gr = gr < 0 ? 0 : gr > 255 ? 255 : gr, b = b < 0 ? 0 : b > 255 ? 255 : b;
            if (y < HEADER_H || y >= SCREEN_H - FOOTER_H) {   // header and footer bars: darker
                r = r * 5 / 9 + 1, gr = gr * 5 / 9 + 3, b = b * 5 / 9 + 8;
                if (y == HEADER_H - 1 || y == SCREEN_H - FOOTER_H) r = C_LINE >> 16, gr = C_LINE >> 8 & 255, b = C_LINE & 255;
            }
            bg[y * SCREEN_W + x] = 0x80000000 | r << 16 | gr << 8 | b;
        }
    }
}

static void draw_background(void) { memcpy(back, bg, SCREEN_W * SCREEN_H * 4); }

// Modal screens (keyboard, voice) draw the scene behind them once, keep it here and restore it every frame.
// Little system memory may be left (the dictation weights are there), so neither copy is guaranteed:
// without one, the plain background stands in.
static uint32_t* backdrop;
static int kb_cache_sig = -1;
static uint32_t* kb_cache;
void ui_backdrop_save(void) {
    kb_cache_sig = -1;   // the keyboard's cached picture contains the old backdrop
    if (!backdrop) backdrop = ui_screen_buf();
    if (backdrop) memcpy(backdrop, back, SCREEN_W * SCREEN_H * 4);
}
void ui_backdrop_draw(void) {
    if (backdrop) memcpy(back, backdrop, SCREEN_W * SCREEN_H * 4);
    else draw_background();
}
// Gives back the two 8 MB screen copies (they come back when next needed, if there is room); those in the screen
// block are not system RAM and stay.
void ui_free_caches(void) {
    if (backdrop && !in_pool(backdrop)) free(backdrop), backdrop = NULL;
    if (kb_cache && !in_pool(kb_cache)) free(kb_cache), kb_cache = NULL;
    kb_cache_sig = -1;
}

// Darkens the area between the header and the footer by half (cheap: one shift per pixel).
void ui_dim(void) {
    for (uint32_t* p = back + HEADER_H * SCREEN_W; p < back + (SCREEN_H - FOOTER_H) * SCREEN_W; p++)
        *p = 0x80000000 | ((*p & 0xFEFEFE) >> 1) + 0x010307;
}

// Rows y0..y1 fade from the background (alpha a0) to the current picture (a1): soft edges for scrolled text.
static void fade_rows(int y0, int y1, int a0, int a1) {
    for (int y = y0; y < y1; y++) {
        int a = a0 + (a1 - a0) * (y - y0) / (y1 - y0);
        uint32_t* d = back + y * SCREEN_W;
        const uint32_t* s = bg + y * SCREEN_W;
        for (int x = 0; x < SCREEN_W; x++) blend(d + x, s[x] & 0xFFFFFF, 255 - a);
    }
}

// ---- fonts (PFN2 from pc/export_chat.py) ----------------------------------------------------------------------
#include "ui_fonts.inc"
// ---- images (PIMG from pc/make_brand.py) ----------------------------------------------------------------------

typedef struct {
    int w, h;
    const uint8_t* px;
} Image;
static Image logo_s, logo_l;

static int images_load(const char* path) {
    size_t size;
    uint8_t* d = read_all(path, &size);
    if (!d || size < 8 || memcmp(d, "PIMG", 4)) return -1;
    uint32_t n;
    memcpy(&n, d + 4, 4);
    Image* out[2] = {&logo_s, &logo_l};
    for (uint32_t i = 0; i < n && i < 2; i++) {
        uint16_t w, h;
        uint32_t off;
        memcpy(&w, d + 8 + i * 8, 2);
        memcpy(&h, d + 10 + i * 8, 2);
        memcpy(&off, d + 12 + i * 8, 4);
        out[i]->w = w, out[i]->h = h, out[i]->px = d + off;
    }
    return 0;
}

static void draw_image(const Image* im, int x, int y, int alpha) {
    if (!im->px) return;
    alpha = alpha * text_alpha / 255;
    for (int j = 0; j < im->h; j++) {
        int py = y + j;
        if (py < clip_y0 || py >= clip_y1) continue;
        for (int i = 0; i < im->w; i++) {
            int px = x + i;
            if (px < clip_x0 || px >= clip_x1) continue;
            const uint8_t* c = im->px + (j * im->w + i) * 4;
            if (c[3]) blend(back + py * SCREEN_W + px, (uint32_t)c[0] << 16 | c[1] << 8 | c[2], c[3] * alpha / 255);
        }
    }
}

int ui_init(const char* dir) {
    static const struct {
        Font* f;
        const char* name;
    } files[] = {{&font, "font.bin"},           {&font_bold, "font_bold.bin"}, {&font_italic, "font_italic.bin"},
                 {&font_small, "font_small.bin"}, {&font_big, "font_big.bin"},  {&mono, "mono.bin"}};
    char path[256];
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, files[i].name);
        if (font_load(files[i].f, path)) {
            ui_error = files[i].name;
            return -1;
        }
    }
    font_bold.next = font_italic.next = font_small.next = font_big.next = mono.next = &font;
    snprintf(path, sizeof(path), "%s/logo.bin", dir);
    if (images_load(path)) say("logo.bin missing");
    make_background();
    return 0;
}

// ---- messages --------------------------------------------------------------------------------------------------

Msg msgs[MAX_MSGS];
int n_msgs;
static void layout_free(Layout* L);

void msg_append(Msg* m, const char* s, size_t n) {
    if (m->len + n + 1 > m->cap) {
        m->cap = (m->len + n + 1) * 2;
        m->text = realloc(m->text, m->cap);
    }
    memcpy(m->text + m->len, s, n);
    m->len += n;
    m->text[m->len] = 0;
}

Msg* msg_new(int who) {
    if (n_msgs == MAX_MSGS) {
        free(msgs[0].text);
        layout_free(msgs[0].lay);
        memmove(msgs, msgs + 1, sizeof(Msg) * (MAX_MSGS - 1));
        n_msgs--;
    }
    Msg* m = &msgs[n_msgs++];
    memset(m, 0, sizeof(*m));
    m->who = who;
    msg_append(m, "", 0);
    return m;
}

void msgs_clear(void) {
    for (int i = 0; i < n_msgs; i++) free(msgs[i].text), layout_free(msgs[i].lay);
    n_msgs = 0;
}

// ---- markdown tables -------------------------------------------------------------------------------------------
#include "ui_tables.inc"
// ---- text layout: markdown blocks and inline styles, word wrap ----------------------------------------------
#include "ui_layout.inc"
// ---- buttons and footer --------------------------------------------------------------------------------------

// Draws a controller button with its left edge at x, centred on cy; returns its width.
static int draw_btn(int btn, int x, int cy) {
    const int d = 34;
    float cx = x + d * 0.5f;
    if (btn <= BTN_SQUARE || btn == BTN_UPDOWN) {
        circle(cx, cy, d * 0.5f, 0, 0x1A2D52, 255);
        circle(cx, cy, d * 0.5f, 1.2f, 0x34548A, 255);
        switch (btn) {
        case BTN_CROSS:
            line(cx - 6.5f, cy - 6.5f, cx + 6.5f, cy + 6.5f, 3.2f, C_CROSS, 255);
            line(cx - 6.5f, cy + 6.5f, cx + 6.5f, cy - 6.5f, 3.2f, C_CROSS, 255);
            break;
        case BTN_CIRCLE: circle(cx, cy, 8.5f, 3.0f, C_CIRCLE, 255); break;
        case BTN_TRIANGLE:
            line(cx, cy - 8, cx + 8.5f, cy + 6, 2.8f, C_TRIANGLE, 255);
            line(cx + 8.5f, cy + 6, cx - 8.5f, cy + 6, 2.8f, C_TRIANGLE, 255);
            line(cx - 8.5f, cy + 6, cx, cy - 8, 2.8f, C_TRIANGLE, 255);
            break;
        case BTN_SQUARE: rrect_line((int)cx - 8, cy - 8, 16, 16, 2, 3, C_SQUARE, 255); break;
        default:   // up / down
            line(cx - 5, cy - 3, cx, cy - 8, 2.6f, 0xDCE6F5, 255);
            line(cx, cy - 8, cx + 5, cy - 3, 2.6f, 0xDCE6F5, 255);
            line(cx - 5, cy + 3, cx, cy + 8, 2.6f, 0xDCE6F5, 255);
            line(cx, cy + 8, cx + 5, cy + 3, 2.6f, 0xDCE6F5, 255);
        }
        return d;
    }
    static const char* names[] = {[BTN_L1] = "L1", [BTN_R1] = "R1", [BTN_L2] = "L2", [BTN_R2] = "R2", [BTN_OPTIONS] = "OPTIONS",
                                  [BTN_R3] = "R3"};
    const char* s = names[btn];
    int w = str_width(&font_small, s) + 20, h = 30;
    int rad[4] = {8, 8, 8, 8};
    if (btn == BTN_L2 || btn == BTN_R2) rad[0] = rad[1] = 14, rad[2] = rad[3] = 6;
    rrect4(x, cy - h / 2, w, h, rad, 0, 0x1A2D52, 255);
    rrect4(x, cy - h / 2, w, h, rad, 1, 0x34548A, 255);
    draw_str(&font_small, x + 10, cy - font_small.line / 2, s, 0xDCE6F5);
    return w;
}

static int hint_width(const Hint* h) {
    static const int glyph_w[] = {34, 34, 34, 34, 0, 0, 0, 0, 34, 0, 0};
    int g = glyph_w[h->btn];
    if (!g) {
        static const char* names[] = {[BTN_L1] = "L1", [BTN_R1] = "R1", [BTN_L2] = "L2", [BTN_R2] = "R2", [BTN_OPTIONS] = "OPTIONS",
                                      [BTN_R3] = "R3"};
        g = str_width(&font_small, names[h->btn]) + 20;
    }
    return g + 10 + str_width(&font_small, tr(h->label));
}

static int footer_extra;   // (chat screen) room kept on the right for the L2 / R2 buttons drawn after the footer
static struct { int left,right,button; } footer_hits[16];
static int footer_hit_n;
int ui_footer_hit(int x,int y) {
    if(y<SCREEN_H-FOOTER_H || y>=SCREEN_H) return -1;
    for(int i=0;i<footer_hit_n;i++) if(x>=footer_hits[i].left && x<footer_hits[i].right) return footer_hits[i].button;
    return -1;
}

void draw_footer(const Hint* hints, int n, const char* right) {
    const int y = SCREEN_H - FOOTER_H, cy = y + FOOTER_H / 2;
    memcpy(back + y * SCREEN_W, bg + y * SCREEN_W, FOOTER_H * SCREEN_W * 4);   // a clean footer bar
    int right_w = right ? str_width(&font_small, right) + 40 : 0;
    int avail = SCREEN_W - 2 * 72 - right_w - footer_extra, total = 0;
    for (int i = 0; i < n; i++) total += hint_width(&hints[i]);
    int gap = n > 1 ? (avail - total) / (n - 1) : 0;
    if (gap > 44) gap = 44;
    if (gap < 14) gap = 14;
    int x = 72;
    footer_hit_n=0;
    for (int i = 0; i < n; i++) {
        if(footer_hit_n<16) {
            footer_hits[footer_hit_n].left=x;
            footer_hits[footer_hit_n].right=x+hint_width(&hints[i]);
            footer_hits[footer_hit_n++].button=hints[i].btn;
        }
        int w = draw_btn(hints[i].btn, x, cy);
        draw_str(&font_small, x + w + 10, cy - font_small.line / 2, tr(hints[i].label), C_TEXT_DIM);
        x += hint_width(&hints[i]) + gap;
    }
    if (right) draw_str(&font_small, SCREEN_W - 72 - str_width(&font_small, right), cy - font_small.line / 2, right, C_TEXT_MUTED);
}

// ---- header ----------------------------------------------------------------------------------------------------

static void fmt_k(char* out, int n) {   // 1234 -> "1.2k"
    if (n < 1000) sprintf(out, "%d", n);
    else if (n < 9950) sprintf(out, "%d.%dk", (n + 50) / 1000, (n + 50) % 1000 / 100);
    else sprintf(out, "%dk", n / 1000);
}

// A rounded label at the right edge x_right; returns its left edge.
static int chip(int x_right, int cy, const char* text, uint32_t color, uint32_t dot, float dot_alpha, int bar_frac_x1000) {
    int tw = str_width(&font_small, text);
    int w = tw + 36 + (dot ? 20 : 0) + (bar_frac_x1000 >= 0 ? 96 : 0), h = 44, x = x_right - w;
    rrect(x, cy - h / 2, w, h, h / 2, 0x0D1D3B, 230);
    rrect_line(x, cy - h / 2, w, h, h / 2, 1, C_LINE_HI, 255);
    int tx = x + 18;
    if (dot) {
        circle(tx + 5, cy, 5, 0, dot, (int)(255 * dot_alpha));
        tx += 20;
    }
    draw_str(&font_small, tx, cy - font_small.line / 2, text, color);
    if (bar_frac_x1000 >= 0) {
        int bx = tx + tw + 14;
        rrect(bx, cy - 3, 78, 6, 3, 0x1B3156, 255);
        int fw = 78 * bar_frac_x1000 / 1000;
        if (fw > 0) rrect(bx, cy - 3, fw < 6 ? 6 : fw, 6, 3, bar_frac_x1000 > 850 ? 0xF2A65A : C_ACCENT_HI, 255);
    }
    return x;
}

static void draw_header(const ChatView* v) {
    draw_image(&logo_s, 64, (HEADER_H - logo_s.h) / 2 - 2, 255);
    int tx = 64 + (logo_s.w ? logo_s.w + 14 : 0);
    tx = draw_str(&font_big, tx, (HEADER_H - font_big.line) / 2, "Garlic", 0xFFFFFF);
    draw_str(&font_big, tx + font_big.space, (HEADER_H - font_big.line) / 2, "LLM", C_ACCENT_HI);
    int cy = HEADER_H / 2, x = SCREEN_W - 64;
    char a[24], b[24], ctx[96];
    fmt_k(a, v->pos), fmt_k(b, v->max_seq);
    snprintf(ctx, sizeof(ctx), "%s  %s / %s", tr(S_CONTEXT), a, b);
    int frac = v->max_seq ? (int)(1000.0 * v->pos / v->max_seq) : 0;
    x = chip(x, cy, ctx, C_TEXT_DIM, 0, 0, frac) - 14;
    float pulse = v->generating || v->reading ? 0.55f + 0.45f * sinf((float)v->time * 6.0f) : 1.0f;
    x = chip(x, cy, v->model ? v->model : "", 0xFFFFFF, v->generating || v->reading ? C_ACCENT_HI : C_GREEN, pulse, -1) - 14;
    if (v->think_on) {   // the next question is thought first
        char t[48];
        snprintf(t, sizeof(t), "%s · %d", tr(S_THINK_CHIP), v->think_cap);
        x = chip(x, cy, t, C_ACCENT_HI, C_ACCENT_HI, 1.0f, -1) - 14;
    }
    if (v->api)   // the API is on: where it listens (the dot pulses while it answers a request)
        x = chip(x, cy, v->api, 0xFFFFFF, v->api_busy ? C_ACCENT_HI : C_GREEN, v->api_busy ? pulse : 1.0f, -1) - 14;
    if (v->generating && v->tok_per_s > 0) {
        char s[48];
        snprintf(s, sizeof(s), "%.1f tok/s", v->tok_per_s);
        chip(x, cy, s, C_ACCENT_HI, 0, 0, -1);
    } else if (v->reading) {
        chip(x, cy, tr(S_READING), C_TEXT_DIM, 0, 0, -1);
    }
}

// ---- chat ------------------------------------------------------------------------------------------------------

static int msg_layout_width(int who) { return who == MSG_USER ? USER_MAX_W - 2 * BUB_PAD_X : who == MSG_AI ? COL_W - AI_INDENT : COL_W - 240; }
static const Palette* msg_palette(int who) { return who == MSG_USER ? &PAL_USER : who == MSG_AI ? &PAL_AI : &PAL_NOTE; }

// ---- thinking: the reasoning's last lines while the model thinks; then a short line over the answer ----------------
#include "ui_thinking.inc"
// ---- loading and error screens --------------------------------------------------------------------------------

static void brand_block(int y) {
    int cx = SCREEN_W / 2;
    circle(cx, y + logo_l.h / 2, 130, 0, C_ACCENT, 30);
    circle(cx, y + logo_l.h / 2, 98, 0, C_ACCENT_HI, 22);
    draw_image(&logo_l, cx - logo_l.w / 2, y, 255);
    y += logo_l.h + 28;
    int w1 = str_width(&font_big, "Garlic"), w2 = str_width(&font_big, "LLM");
    int x = cx - (w1 + font_big.space + w2) / 2;
    x = draw_str(&font_big, x, y, "Garlic", 0xFFFFFF);
    draw_str(&font_big, x + font_big.space, y, "LLM", C_ACCENT_HI);
}

void draw_loading(float frac, const char* what) {
    draw_background();
    brand_block(270);
    int cx = SCREEN_W / 2, y = 600, w = 560;
    rrect(cx - w / 2, y, w, 10, 5, 0x12264A, 255);
    int fw = (int)(w * clamp01(frac));
    if (fw > 0) {
        rrect(cx - w / 2, y, fw < 10 ? 10 : fw, 10, 5, C_ACCENT, 255);
        rrect(cx - w / 2 + (fw > 40 ? fw - 40 : 0), y, fw > 40 ? 40 : fw, 10, 5, C_ACCENT_HI, 200);
    }
    char line_[160];
    snprintf(line_, sizeof(line_), "%s…  %d %%", what, (int)(clamp01(frac) * 100));
    draw_center(&font_small, cx, y + 30, line_, C_TEXT_DIM);
    draw_center(&font_small, cx, SCREEN_H - 90, "Qwen3.5  ·  Parakeet  ·  Chatterbox", C_TEXT_MUTED);
}

void draw_error(const char* what) {
    draw_background();
    brand_block(220);
    int cx = SCREEN_W / 2, y = 560;
    draw_center(&font_big, cx, y, tr(S_ERROR_TITLE), C_RED);
    static Layout* L;
    Layout* l = layout_get(&L, what, strlen(what), 1200, &PAL_AI, 1);
    draw_layout(l, cx - l->max_w / 2, y + font_big.line + 20);
    draw_center(&font_small, cx, y + font_big.line + 40 + l->height, tr(S_ERROR_HINT), C_TEXT_MUTED);
}

// ---- on-screen keyboard ----------------------------------------------------------------------------------------
#include "ui_keyboard.inc"
// ---- voice -------------------------------------------------------------------------------------------------------

static void mic_icon(float cx, float cy, float s, uint32_t col) {   // s = 1: about 60 px tall
    rrect((int)(cx - 13 * s), (int)(cy - 30 * s), (int)(26 * s), (int)(42 * s), (int)(13 * s), col, 255);
    int sx0 = clip_x0, sy0 = clip_y0, sx1 = clip_x1, sy1 = clip_y1;
    set_clip((int)(cx - 40 * s), (int)(cy - 6 * s), (int)(cx + 40 * s), (int)(cy + 40 * s));
    circle(cx, cy - 8 * s, 21 * s, 4 * s, col, 255);
    set_clip(sx0, sy0, sx1, sy1);
    line(cx, cy + 13 * s, cx, cy + 25 * s, 4 * s, col, 255);
    line(cx - 11 * s, cy + 26 * s, cx + 11 * s, cy + 26 * s, 4 * s, col, 255);
}

void draw_voice(int phase, const float* levels, int n_levels, float secs, float max_secs, double time) {
    int w = 760, h = 420, x = (SCREEN_W - w) / 2, y = HEADER_H + (SCREEN_H - HEADER_H - FOOTER_H - h) / 2;
    rrect(x, y, w, h, 34, C_PANEL, 255);
    rrect_line(x, y, w, h, 34, 1, C_LINE_HI, 255);
    int cx = SCREEN_W / 2, cy = y + 140;
    float level = n_levels ? levels[n_levels - 1] : 0;
    if (phase == VOICE_RECORDING) {
        float pulse = 0.5f + 0.5f * sinf((float)time * 4.0f);
        circle(cx, cy, 78 + 26 * level + 6 * pulse, 0, C_ACCENT_HI, 40);
        circle(cx, cy, 66 + 12 * level, 0, C_ACCENT_HI, 60);
        circle(cx, cy, 58, 0, C_ACCENT, 255);
        mic_icon(cx, cy + 2, 1.0f, 0xFFFFFF);
        draw_center(&font_big, cx, y + 236, tr(S_LISTENING), 0xFFFFFF);
        char t[64];
        snprintf(t, sizeof(t), "%d:%02d / %d:%02d", (int)secs / 60, (int)secs % 60, (int)max_secs / 60, (int)max_secs % 60);
        draw_center(&font_small, cx, y + 298, t, C_TEXT_DIM);
        const int bars = 40, bw = 9, gap = 5, total = bars * (bw + gap) - gap;
        for (int i = 0; i < bars; i++) {
            int src = n_levels - bars + i;
            float lv = src >= 0 ? levels[src] : 0;
            int bh = 6 + (int)(lv * 46);
            int bx = cx - total / 2 + i * (bw + gap), by = y + 372 - bh / 2;
            rrect(bx, by, bw, bh, 4, i > bars - 4 ? C_ACCENT_HI : 0x3C78C8, 255);
        }
        const Hint hh[] = {{BTN_SQUARE, S_RELEASE_TO_END}};
        draw_footer(hh, 1, NULL);
    } else {
        for (int k = 0; k < 12; k++) {   // spinner
            float a = (float)k / 12 * 6.2831853f + (float)time * 6.0f;
            float fade = (float)k / 12;
            circle(cx + 44 * cosf(a), cy + 44 * sinf(a), 7, 0, C_ACCENT_HI, (int)(40 + 215 * fade));
        }
        draw_center(&font_big, cx, y + 236, tr(S_TRANSCRIBING), 0xFFFFFF);
        draw_footer(NULL, 0, NULL);
    }
}

void draw_confirm(const char* text) {
    static Layout* L;
    int w = COL_W, pad = 36;
    Layout* l = layout_get(&L, text, strlen(text), w - 2 * pad - 90, &PAL_FIELD, 1);
    int text_h = l->height > 4 * TEXT_LINE_H ? 4 * TEXT_LINE_H : l->height;
    int h = 64 + text_h + 30, x = COL_X, y = SCREEN_H - FOOTER_H - 28 - h;
    rrect(x, y, w, h, 28, C_PANEL, 255);
    rrect_line(x, y, w, h, 28, 2, C_ACCENT_HI, 150);
    circle(x + pad + 30, y + h / 2, 30, 0, C_ACCENT, 255);
    mic_icon(x + pad + 30, y + h / 2 + 1, 0.5f, 0xFFFFFF);
    int tx = x + pad + 90;
    draw_str(&font_small, tx, y + 22, tr(S_YOUR_MESSAGE), C_ACCENT_HI);
    set_clip(tx, y + 58, x + w - pad, y + 58 + text_h + 4);
    draw_layout(l, tx, y + 58 + (l->height > text_h ? text_h - l->height : 0));
    no_clip();
    const Hint hh[] = {{BTN_CROSS, S_SEND}, {BTN_TRIANGLE, S_EDIT}, {BTN_SQUARE, S_RETRY}, {BTN_CIRCLE, S_DISCARD}};
    draw_footer(hh, 4, NULL);
}

#include "ui_run.inc"
#include "ui_voice.inc"

void draw_keyboard_controls(int editing) {
    memcpy(back,bg,SCREEN_W*SCREEN_H*4);
    const int x=360,y=120,w=1200,h=840;
    int radii[4]={24,24,24,24};
    rrect4(x,y,w,h,radii,0,0x101D35,255);
    draw_center(&font_bold,SCREEN_W/2,y+26,tr(S_KB_CONTROLS),0xF2F6FF);
    static const char* keys[]={"F1 / Enter  (X)","F2","F3","F4  (OPTIONS)",
        "F5  (L1)","F6  (R1)","F7  (L2)","F8  (R2)","F9  (L3)","F10  (R3)","Esc / F12  (O)",
        "Wheel / Win / Pause"};
    static const StrId chat_labels[]={S_WRITE,S_TALK_HOLD,S_NEW_CHAT,S_KB_SYSTEM,S_VOICE_MODE,
        S_PY_RUN,S_TEMPERATURE,S_TEMPERATURE,S_KB_API,S_KB_THINK,S_KB_CANCEL,S_KB_PS};
    static const StrId edit_labels[]={S_KB_TYPE,S_KB_DELETE,S_KB_SPACE,N_STRINGS,S_KB_SHIFT,
        S_KB_EMOJI,S_KB_DICTATE,S_KB_SEND,N_STRINGS,N_STRINGS,S_KB_CLOSE,S_KB_PS};
    int row=0;
    for(unsigned i=0;i<sizeof(chat_labels)/sizeof(chat_labels[0]);i++) {
        StrId label=editing?edit_labels[i]:chat_labels[i];
        if(label==N_STRINGS)continue;
        char text[160];snprintf(text,sizeof(text),"%s%s",!editing&&i==6?"- ":!editing&&i==7?"+ ":"",tr(label));
        draw_str(&font_small,x+64,y+110+row*50,editing&&i==0?"F1 (X)":keys[i],0x9EB9E8);
        draw_str(&font_small,x+440,y+110+row*50,text,0xF2F6FF);row++;
    }
    draw_center(&font_small,SCREEN_W/2,y+h-86,tr(S_KB_EDIT_HINT),0x9EB9E8);
    draw_center(&font_small,SCREEN_W/2,y+h-42,tr(S_KB_HELP_CLOSE),0xF2F6FF);
}
