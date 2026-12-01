// Header "<4sHHII" (magic, line height, ascent, glyph count, bitmap bytes); per glyph "<IHHhhHBBI" (codepoint,
// width, height, left, top, advance, kind 0 = alpha / 1 = RGBA, pad, bitmap offset), sorted by codepoint; then
// the bitmaps; then optionally "SEQS" + count + per sequence "<BBHI" (length, 0, 0, glyph index) and its
// codepoints: emoji made of several characters (flags, keycaps, joined emoji), drawn as one image.
// Emoji images are Twemoji (CC-BY 4.0, credited in assets/CREDITOS.txt).
#define FONT_HEADER 16
#define FONT_REC 20

typedef struct Font {
    uint16_t line, ascent;
    uint32_t n;
    const uint8_t* recs;
    const uint8_t* bitmaps;
    uint32_t* cps;
    int fallback;
    const struct Font* next;   // font to ask when this one lacks a character
    uint32_t n_seq;
    uint32_t* seq_first;
    uint8_t* seq_len;
    uint32_t* seq_glyph;
    const uint8_t** seq_cps;
    int space;                 // advance of ' '
} Font;

typedef struct {
    uint16_t w, h, adv;
    int16_t bx, by;
    uint8_t kind;
    const uint8_t* bm;
} Glyph;

static Font font, font_bold, font_italic, font_small, font_big, mono;

static uint32_t utf8_next(const char** s) {
    const uint8_t* p = (const uint8_t*)*s;
    uint32_t c = *p++;
    int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 0;
    if (extra) c &= 0x3F >> extra;
    for (int k = 0; k < extra && (*p & 0xC0) == 0x80; k++) c = c << 6 | (*p++ & 0x3F);
    *s = (const char*)p;
    return c;
}

static int utf8_put(uint32_t c, char* o) {
    if (c < 0x80) return o[0] = (char)c, 1;
    if (c < 0x800) return o[0] = (char)(0xC0 | c >> 6), o[1] = (char)(0x80 | (c & 63)), 2;
    if (c < 0x10000)
        return o[0] = (char)(0xE0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 63)), o[2] = (char)(0x80 | (c & 63)), 3;
    o[0] = (char)(0xF0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 63)), o[2] = (char)(0x80 | (c >> 6 & 63));
    o[3] = (char)(0x80 | (c & 63));
    return 4;
}

static void glyph_at(const Font* f, int i, Glyph* g) {
    const uint8_t* r = f->recs + i * FONT_REC;
    uint32_t off;
    memcpy(&g->w, r + 4, 2);
    memcpy(&g->h, r + 6, 2);
    memcpy(&g->bx, r + 8, 2);
    memcpy(&g->by, r + 10, 2);
    memcpy(&g->adv, r + 12, 2);
    g->kind = r[14];
    memcpy(&off, r + 16, 4);
    g->bm = f->bitmaps + off;
}

static int find_cp(const Font* f, uint32_t cp) {
    int lo = 0, hi = (int)f->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->cps[mid] == cp) return mid;
        if (f->cps[mid] < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static int font_load(Font* f, const char* path) {
    size_t size;
    uint8_t* d = read_all(path, &size);
    if (!d || size < FONT_HEADER || memcmp(d, "PFN2", 4)) return -1;
    memset(f, 0, sizeof(*f));
    uint32_t bitmap_bytes;
    memcpy(&f->line, d + 4, 2);
    memcpy(&f->ascent, d + 6, 2);
    memcpy(&f->n, d + 8, 4);
    memcpy(&bitmap_bytes, d + 12, 4);
    f->recs = d + FONT_HEADER;
    f->bitmaps = d + FONT_HEADER + f->n * FONT_REC;
    f->cps = malloc(f->n * 4);
    for (uint32_t i = 0; i < f->n; i++) {
        memcpy(&f->cps[i], f->recs + i * FONT_REC, 4);
        if (f->cps[i] == 0xFFFD) f->fallback = (int)i;
    }
    const uint8_t* p = f->bitmaps + bitmap_bytes;
    if ((size_t)(p - d) + 8 <= size && !memcmp(p, "SEQS", 4)) {
        memcpy(&f->n_seq, p + 4, 4);
        p += 8;
        f->seq_first = malloc(f->n_seq * 4);
        f->seq_len = malloc(f->n_seq);
        f->seq_glyph = malloc(f->n_seq * 4);
        f->seq_cps = malloc(f->n_seq * sizeof(*f->seq_cps));
        for (uint32_t k = 0; k < f->n_seq; k++) {
            f->seq_len[k] = p[0];
            memcpy(&f->seq_glyph[k], p + 4, 4);
            memcpy(&f->seq_first[k], p + 8, 4);
            f->seq_cps[k] = p + 12;
            p += 8 + 4 * f->seq_len[k];
        }
    }
    int sp = find_cp(f, ' ');
    Glyph g;
    if (sp >= 0) glyph_at(f, sp, &g), f->space = g.adv;
    else f->space = f->line / 4;
    return 0;
}

// Joiners, variation selectors, keycap marks and skin-tone modifiers outside a known sequence draw as nothing.
static int invisible(uint32_t cp) {
    return (cp >= 0x200B && cp <= 0x200F) || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0x1F3FB && cp <= 0x1F3FF) ||
           (cp >= 0xE0000 && cp <= 0xE007F) || cp == 0x20E3;
}

static void missing(uint32_t cp) {   // each character no font can draw is logged once
    static uint32_t seen[64];
    static int n;
    for (int i = 0; i < n; i++)
        if (seen[i] == cp) return;
    if (n < 64) seen[n++] = cp;
    say("no glyph for U+%04X", (unsigned)cp);
}

static int match_sequence(const Font* f, uint32_t cp, const char* s, const char* end, const char** after) {
    if (!f->n_seq) return -1;
    int lo = 0, hi = (int)f->n_seq;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (f->seq_first[mid] < cp) lo = mid + 1;
        else hi = mid;
    }
    int best = -1, best_len = 0;
    for (int k = lo; k < (int)f->n_seq && f->seq_first[k] == cp; k++) {
        const char* q = s;
        int ok = 1;
        for (int j = 1; j < f->seq_len[k] && ok; j++) {
            uint32_t want;
            memcpy(&want, f->seq_cps[k] + 4 * (j - 1), 4);
            uint32_t got = 0;
            do {
                if (q >= end || !*q) {
                    ok = 0;
                    break;
                }
                got = utf8_next(&q);
            } while (got == 0xFE0F);
            if (ok && got != want) ok = 0;
        }
        if (ok && f->seq_len[k] > best_len) {
            best = k, best_len = f->seq_len[k];
            *after = q;
        }
    }
    return best;
}

static int next_glyph(const Font* f, const char** s, const char* end, Glyph* g) {
    while (*s < end && **s) {
        uint32_t cp = utf8_next(s);
        if (invisible(cp)) continue;
        if (cp == '\t') cp = ' ';
        for (const Font* t = f; t; t = t->next) {
            const char* after;
            int k = match_sequence(t, cp, *s, end, &after);
            if (k >= 0) {
                *s = after;
                glyph_at(t, (int)t->seq_glyph[k], g);
                if (t != f) g->by += (int)f->ascent - (int)t->ascent;   // keep the baseline of the asking font
                return 1;
            }
            int i = find_cp(t, cp);
            if (i >= 0) {
                glyph_at(t, i, g);
                if (t != f) g->by += (int)f->ascent - (int)t->ascent;
                return 1;
            }
        }
        missing(cp);
        glyph_at(f, f->fallback, g);
        return 1;
    }
    return 0;
}

static int text_width(const Font* f, const char* s, const char* end) {
    int w = 0;
    Glyph g;
    while (next_glyph(f, &s, end, &g)) w += g.adv;
    return w;
}
static int str_width(const Font* f, const char* s) { return text_width(f, s, s + strlen(s)); }

// Draws s[0..end) with its top-left at (x, y); returns the x after the text. Emoji keep their own colours.
static int draw_text(const Font* f, int x, int y, const char* s, const char* end, uint32_t rgb) {
    Glyph g;
    while (next_glyph(f, &s, end, &g)) {
        int gx = x + g.bx, gy = y + g.by;
        if (gx + g.w > clip_x0 && gx < clip_x1 && gy + g.h > clip_y0 && gy < clip_y1)
            for (int j = 0; j < g.h; j++) {
                int py = gy + j;
                if (py < clip_y0 || py >= clip_y1) continue;
                uint32_t* row = back + py * SCREEN_W;
                for (int i = 0; i < g.w; i++) {
                    int px = gx + i;
                    if (px < clip_x0 || px >= clip_x1) continue;
                    if (g.kind == 1) {
                        const uint8_t* c = g.bm + (j * g.w + i) * 4;
                        if (c[3]) blend(row + px, (uint32_t)c[0] << 16 | c[1] << 8 | c[2], c[3] * text_alpha / 255);
                    } else {
                        uint32_t a = g.bm[j * g.w + i];
                        if (a) blend(row + px, rgb, a * text_alpha / 255);
                    }
                }
            }
        x += g.adv;
    }
    return x;
}
static int draw_str(const Font* f, int x, int y, const char* s, uint32_t rgb) { return draw_text(f, x, y, s, s + strlen(s), rgb); }
static void draw_center(const Font* f, int cx, int y, const char* s, uint32_t rgb) { draw_str(f, cx - str_width(f, s) / 2, y, s, rgb); }

