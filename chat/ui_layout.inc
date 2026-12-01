
enum { ST_BOLD = 1, ST_ITALIC = 2, ST_CODE = 4, ST_STRIKE = 8, ST_LINK = 16 };
enum { DECO_NONE, DECO_CODE_TOP, DECO_CODE, DECO_CODE_BOT, DECO_TABLE, DECO_HR };

typedef struct {
    uint32_t text, strong, italic, code, code_bg, link, head, quote, marker;
} Palette;
static const Palette PAL_AI = {C_TEXT, 0xFFFFFF, 0xD2E2F8, 0x9CD6FF, 0x10264D, 0x63BBFF, 0xFFFFFF, 0xA8BAD6, C_ACCENT_HI};
static const Palette PAL_USER = {0xFFFFFF, 0xFFFFFF, 0xE6F0FF, 0xFFFFFF, 0x0A4AA6, 0xDDEEFF, 0xFFFFFF, 0xDCE9FF, 0xCFE6FF};
static const Palette PAL_NOTE = {C_TEXT_MUTED, C_TEXT_DIM, C_TEXT_MUTED, C_TEXT_DIM, C_SURFACE, C_TEXT_DIM, C_TEXT_DIM,
                                 C_TEXT_MUTED, C_TEXT_MUTED};
static const Palette PAL_FIELD = {C_TEXT, C_TEXT, C_TEXT, C_TEXT, 0, C_TEXT, C_TEXT, C_TEXT, C_TEXT};

typedef struct {
    const Font* f;
    uint32_t color;
    int x, w;
    const char* s, * e;
    uint8_t style;
} Run;

typedef struct {
    int y, h, base;            // top, height, baseline offset
    uint8_t deco, quote, header;
    int run0, nrun;
    const char* a, * b;        // table row text
} Line;

struct Layout {
    char* src;                 // copy of the source, to see whether it changed
    size_t src_len;
    char* text;                // source with the tables converted; runs point into it
    int width, plain;
    const Palette* pal;
    Line* lines;
    int n_lines, cap_lines;
    Run* runs;
    int n_runs, cap_runs;
    int height, max_w;
    int line_start;            // first run of the line being built
};

#define TEXT_LINE_H (font.line + 7)
#define QUOTE_INDENT 30
#define LIST_INDENT 38

static void layout_free(Layout* L) {
    if (!L) return;
    free(L->src), free(L->text), free(L->lines), free(L->runs), free(L);
}

static void add_run(Layout* L, const Font* f, uint32_t color, int x, int w, const char* s, const char* e, int style) {
    if (L->n_runs > L->line_start) {   // merge with the previous run when it is the same style and text follows on
        Run* r = &L->runs[L->n_runs - 1];
        if (r->f == f && r->color == color && r->style == style && !(style & ST_CODE) &&
            (r->e == s || (r->e + 1 == s && *r->e == ' ' && x == r->x + r->w + f->space))) {
            r->e = e;
            r->w = x + w - r->x;
            return;
        }
    }
    if (L->n_runs == L->cap_runs) {
        L->cap_runs = L->cap_runs ? L->cap_runs * 2 : 64;
        L->runs = realloc(L->runs, L->cap_runs * sizeof(Run));
    }
    Run* r = &L->runs[L->n_runs++];
    r->f = f, r->color = color, r->x = x, r->w = w, r->s = s, r->e = e, r->style = (uint8_t)style;
}

static Line* end_line(Layout* L, int h, int base, int deco, int quote) {
    if (L->n_lines == L->cap_lines) {
        L->cap_lines = L->cap_lines ? L->cap_lines * 2 : 32;
        L->lines = realloc(L->lines, L->cap_lines * sizeof(Line));
    }
    Line* ln = &L->lines[L->n_lines++];
    memset(ln, 0, sizeof(*ln));
    ln->y = L->height, ln->h = h, ln->base = base, ln->deco = (uint8_t)deco, ln->quote = (uint8_t)quote;
    ln->run0 = L->line_start, ln->nrun = L->n_runs - L->line_start;
    for (int i = ln->run0; i < L->n_runs; i++)
        if (L->runs[i].x + L->runs[i].w > L->max_w) L->max_w = L->runs[i].x + L->runs[i].w;
    L->height += h;
    L->line_start = L->n_runs;
    return ln;
}

typedef struct {
    const char* s, * e;
    uint8_t style, space;
} Piece;

#define MAX_PIECES 2048
static Piece pieces[MAX_PIECES];
static int n_pieces;

static void piece(const char* s, const char* e, int style, int* space) {
    if (e <= s || n_pieces == MAX_PIECES) return;
    pieces[n_pieces].s = s, pieces[n_pieces].e = e, pieces[n_pieces].style = (uint8_t)style;
    pieces[n_pieces].space = (uint8_t)*space;
    n_pieces++;
    *space = 0;
}

static int is_alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (uint8_t)c >= 0x80; }

// Is there a closing single marker c in p..b (preceded by a non-space, not part of a double marker)?
static int has_closer(const char* p, const char* b, char c) {
    for (const char* q = p + 1; q < b; q++)
        if (*q == c && q[-1] != ' ' && q[-1] != c && (q + 1 >= b || q[1] != c)) {
            if (c == '_' && q + 1 < b && is_alnum(q[1])) continue;
            return 1;
        }
    return 0;
}

// Splits a[..b) into pieces at spaces and style markers (markers are dropped).
static void parse_inline(const char* a, const char* b, int plain) {
    n_pieces = 0;
    int style = 0, space = 0;
    const char* cur = a;
    const char* p = a;
    while (p < b) {
        char c = *p;
        if (c == ' ') {
            piece(cur, p, style, &space);
            while (p < b && *p == ' ') p++;
            cur = p;
            space = 1;
            continue;
        }
        if (plain) {
            p++;
            continue;
        }
        if (style & ST_CODE) {
            if (c == '`') {
                piece(cur, p, style, &space);
                style &= ~ST_CODE;
                cur = ++p;
            } else p++;
            continue;
        }
        if (c == '\\' && p + 1 < b && (p[1] == '*' || p[1] == '_' || p[1] == '`' || p[1] == '#' || p[1] == '~' || p[1] == '|')) {
            piece(cur, p, style, &space);
            cur = p + 1;
            p += 2;
            continue;
        }
        if (c == '`' && memchr(p + 1, '`', b - p - 1)) {
            piece(cur, p, style, &space);
            style |= ST_CODE;
            cur = ++p;
            continue;
        }
        if (c == '~' && p + 1 < b && p[1] == '~') {
            piece(cur, p, style, &space);
            style ^= ST_STRIKE;
            p += 2;
            cur = p;
            continue;
        }
        if (c == '*' || c == '_') {
            int n = 1;
            while (p + n < b && p[n] == c && n < 3) n++;
            char left = p > a ? p[-1] : ' ', right = p + n < b ? p[n] : ' ';
            int can_open = right != ' ', can_close = left != ' ';
            if (c == '_') can_open = can_open && !is_alnum(left), can_close = can_close && !(right != ' ' && is_alnum(right));
            int toggled = 0, ns = style;
            if (n >= 2) {
                if ((style & ST_BOLD) && can_close) ns &= ~ST_BOLD, toggled = 1;
                else if (!(style & ST_BOLD) && can_open) ns |= ST_BOLD, toggled = 1;
            }
            if (n == 1 || n == 3) {
                if ((style & ST_ITALIC) && can_close) ns &= ~ST_ITALIC, toggled = 1;
                else if (!(style & ST_ITALIC) && can_open && has_closer(p + n - 1, b, c)) ns |= ST_ITALIC, toggled = 1;
                else if (n == 3 && toggled) n = 2;   // *** that only opens bold: keep one * as text
            }
            if (!toggled && p + n == b && !can_close) {   // a marker at the end of the text still being written
                piece(cur, p, style, &space);
                p += n;
                cur = p;
                continue;
            }
            if (toggled) {
                piece(cur, p, style, &space);
                style = ns;
                p += n;
                cur = p;
                continue;
            }
            p += n;
            continue;
        }
        if (c == '[') {   // [text](link): show the text as a link
            const char* q = memchr(p, ']', b - p);
            if (q && q + 1 < b && q[1] == '(') {
                const char* r = memchr(q, ')', b - q);
                if (r) {
                    piece(cur, p, style, &space);
                    const char* t = p + 1;
                    while (t < q) {
                        const char* w = t;
                        while (w < q && *w != ' ') w++;
                        piece(t, w, style | ST_LINK, &space);
                        while (w < q && *w == ' ') w++, space = 1;
                        t = w;
                    }
                    p = r + 1;
                    cur = p;
                    continue;
                }
            }
        }
        p++;
    }
    piece(cur, b, style, &space);
}

static const Font* style_font(int st, int heading) {
    if (st & ST_CODE) return &mono;
    if (heading) return heading <= 2 ? &font_big : &font_bold;
    if (st & ST_BOLD) return &font_bold;
    if (st & ST_ITALIC) return &font_italic;
    return &font;
}

static uint32_t style_color(const Palette* pal, int st, int heading, int quote) {
    if (st & ST_CODE) return pal->code;
    if (st & ST_LINK) return pal->link;
    if (heading) return pal->head;
    if (st & ST_BOLD) return pal->strong;
    if (st & ST_ITALIC) return pal->italic;
    return quote ? pal->quote : pal->text;
}

// Places the pieces in lines from x_first (first line) / x_cont (the others) to `right`. An optional marker
// (list bullet or number) starts the first line.
static void flow(Layout* L, int x_first, int x_cont, int right, int heading, int quote, const Run* marker) {
    const Font* base_font = heading ? style_font(0, heading) : &font;
    int lh = heading ? base_font->line + (heading <= 2 ? 14 : 10) : TEXT_LINE_H;
    int base = (lh - base_font->line) / 2 + base_font->ascent;
    int x = x_first, has = 0;
    if (marker) add_run(L, marker->f, marker->color, marker->x, marker->w, marker->s, marker->e, marker->style);
    static int pw[MAX_PIECES];
    for (int i = 0; i < n_pieces; i++) pw[i] = text_width(style_font(pieces[i].style, heading), pieces[i].s, pieces[i].e);
    for (int i = 0; i < n_pieces;) {
        int j = i + 1;
        while (j < n_pieces && !pieces[j].space) j++;
        int ww = 0;
        for (int k = i; k < j; k++) ww += pw[k];
        int sp = has && pieces[i].space ? base_font->space : 0;
        if (has && x + sp + ww > right) {
            end_line(L, lh, base, DECO_NONE, quote);
            x = x_cont, has = 0, sp = 0;
        }
        x += sp;
        for (int k = i; k < j; k++) {
            const Font* f = style_font(pieces[k].style, heading);
            uint32_t col = style_color(L->pal, pieces[k].style, heading, quote);
            if (ww <= right - x_cont || x + pw[k] <= right) {
                add_run(L, f, col, x, pw[k], pieces[k].s, pieces[k].e, pieces[k].style);
                x += pw[k];
                has = 1;
                continue;
            }
            for (const char* c = pieces[k].s; c < pieces[k].e;) {   // a word longer than the line: cut it
                const char* nx = c;
                utf8_next(&nx);
                int cw = text_width(f, c, nx);
                if (has && x + cw > right) {
                    end_line(L, lh, base, DECO_NONE, quote);
                    x = x_cont, has = 0;
                }
                add_run(L, f, col, x, cw, c, nx, pieces[k].style);
                x += cw, has = 1, c = nx;
            }
        }
        i = j;
    }
    if (has || marker || !n_pieces) end_line(L, lh, base, DECO_NONE, quote);
}

static int is_fence(const char* t, const char* e) { return e - t >= 3 && !strncmp(t, "```", 3); }

static int is_rule(const char* t, const char* e) {
    while (e > t && (e[-1] == ' ' || e[-1] == '\r')) e--;
    if (e - t < 3 || (*t != '-' && *t != '*' && *t != '_')) return 0;
    int n = 0;
    for (const char* p = t; p < e; p++) {
        if (*p == *t) n++;
        else if (*p != ' ') return 0;
    }
    return n >= 3;
}

static void layout_build(Layout* L, const char* src, size_t len, int width, const Palette* pal, int plain) {
    free(L->src), free(L->text);
    L->src = malloc(len + 1);
    memcpy(L->src, src, len + 1);
    L->src_len = len, L->width = width, L->pal = pal, L->plain = plain;
    L->text = plain ? strdup(src) : format_tables(src);
    L->n_lines = L->n_runs = L->height = L->max_w = L->line_start = 0;
    int in_code = 0, blank = 0, header = 0;
    const int code_pad = 24;
    for (const char* s = L->text; *s;) {
        const char* nl = strchr(s, '\n');
        const char* e = nl ? nl : s + strlen(s);
        const char* t = s;
        int spaces = 0;
        while (t < e && (*t == ' ' || *t == '\t')) spaces += *t == '\t' ? 4 : 1, t++;
        if (plain) {
            parse_inline(s, e, 1);
            flow(L, 0, 0, width, 0, 0, NULL);
        } else if (is_fence(t, e)) {
            if (!in_code) {
                const char* lang = t + 3;
                const char* le = e;
                while (le > lang && (le[-1] == ' ' || le[-1] == '\r')) le--;
                if (le > lang) add_run(L, &font_small, C_TEXT_MUTED, code_pad, text_width(&font_small, lang, le), lang, le, 0);
                end_line(L, le > lang ? font_small.line + 14 : 16, 10 + font_small.ascent, DECO_CODE_TOP, 0);
            } else {
                end_line(L, 16, 0, DECO_CODE_BOT, 0);
            }
            in_code = !in_code;
            blank = 0;
        } else if (in_code) {   // code keeps its spaces; long lines are cut at the panel's edge
            const char* c = s;
            int x = code_pad, lh = mono.line + 4;
            const char* run_s = c;
            int run_x = x;
            while (c < e) {
                const char* nx = c;
                utf8_next(&nx);
                int cw = text_width(&mono, c, nx);
                if (x + cw > width - code_pad && c > run_s) {
                    add_run(L, &mono, 0xC7E2FF, run_x, x - run_x, run_s, c, 0);
                    end_line(L, lh, 2 + mono.ascent, DECO_CODE, 0);
                    run_s = c, x = run_x = code_pad + 2 * mono.space;
                }
                x += cw, c = nx;
            }
            if (e > run_s) add_run(L, &mono, 0xC7E2FF, run_x, x - run_x, run_s, e, 0);
            end_line(L, lh, 2 + mono.ascent, DECO_CODE, 0);
        } else if (*s == '\x01') {   // table row
            if (s[1] == 'T') header = 1;
            if (s[1] == 'M') header = 0;
            Line* ln = end_line(L, s[1] == 'R' ? font.line + 16 : 2, 0, DECO_TABLE, 0);
            ln->a = s, ln->b = e, ln->header = (uint8_t)(header && s[1] == 'R');
            if (s[1] == 'B') L->height += 10;
            blank = 0;
        } else if (t == e || (e - t == 1 && *t == '\r')) {   // blank line: paragraph gap
            if (!blank && L->n_lines) L->height += 14;
            blank = 1;
        } else if (is_rule(t, e)) {
            end_line(L, 28, 0, DECO_HR, 0);
            blank = 0;
        } else {
            blank = 0;
            int quote = 0;
            while (t < e && *t == '>') {
                quote++, t++;
                while (t < e && *t == ' ') t++;
            }
            int heading = 0;
            if (*t == '#') {
                const char* h = t;
                while (h < e && *h == '#' && heading < 6) h++, heading++;
                if (h < e && *h == ' ') {
                    t = h + 1;
                    if (L->n_lines) L->height += 10;
                } else heading = 0;
            }
            int x0 = quote * QUOTE_INDENT;
            Run marker = {0};
            int has_marker = 0;
            if (!heading && t + 1 < e && (*t == '-' || *t == '*' || *t == '+') && t[1] == ' ') {
                int level = (spaces + 1) / 3 > 3 ? 3 : (spaces + 1) / 3;   // 2-4 spaces: second level
                static const char* dots[] = {"•", "◦", "▪", "▪"};
                const char* d = dots[level];
                marker.f = &font, marker.color = L->pal->marker, marker.s = d, marker.e = d + strlen(d);
                marker.x = x0 + level * LIST_INDENT + 6, marker.w = text_width(&font, marker.s, marker.e);
                x0 += level * LIST_INDENT + LIST_INDENT;
                t += 2;
                has_marker = 1;
            } else if (!heading && *t >= '0' && *t <= '9') {
                const char* d = t;
                while (d < e && *d >= '0' && *d <= '9' && d - t < 4) d++;
                if (d + 1 < e && (*d == '.' || *d == ')') && d[1] == ' ') {
                    int level = (spaces + 1) / 3 > 3 ? 3 : (spaces + 1) / 3;   // 2-4 spaces: second level
                    marker.f = &font_bold, marker.color = L->pal->marker, marker.s = t, marker.e = d + 1;
                    marker.w = text_width(&font_bold, t, d + 1);
                    int col = x0 + level * LIST_INDENT;
                    int tx = col + (marker.w + 12 > LIST_INDENT ? marker.w + 12 : LIST_INDENT);
                    marker.x = tx - 10 - marker.w;
                    x0 = tx;
                    t = d + 2;
                    has_marker = 1;
                }
            }
            parse_inline(t, e, 0);
            flow(L, x0, x0, width, heading, quote, has_marker ? &marker : NULL);
        }
        s = nl ? nl + 1 : e;
    }
    if (in_code) end_line(L, 16, 0, DECO_CODE_BOT, 0);   // a code block still being written
}

// The layout of text at this width, rebuilt only when something changed.
static Layout* layout_get(Layout** pl, const char* text, size_t len, int width, const Palette* pal, int plain) {
    Layout* L = *pl;
    if (!L) L = *pl = calloc(1, sizeof(Layout));
    if (!L->src || L->src_len != len || L->width != width || L->pal != pal || L->plain != plain || memcmp(L->src, text, len))
        layout_build(L, text, len, width, pal, plain);
    return L;
}

static void draw_layout(const Layout* L, int ox, int oy) {
    for (int i = 0; i < L->n_lines; i++) {
        const Line* ln = &L->lines[i];
        int ly = oy + ln->y;
        if (ly > clip_y1) break;
        if (ln->deco == DECO_CODE_TOP) {   // the whole code block's panel, even if its top is scrolled away
            int j = i;
            while (j + 1 < L->n_lines && L->lines[j].deco != DECO_CODE_BOT) j++;
            int bottom = oy + L->lines[j].y + L->lines[j].h;
            rrect(ox, ly, L->width, bottom - ly, 14, 0x061127, 255);
            rrect_line(ox, ly, L->width, bottom - ly, 14, 1, C_LINE, 255);
        }
        if (ly + ln->h < clip_y0) continue;
        if (ln->deco == DECO_HR) fill(ox, ly + ln->h / 2, L->width, 2, C_LINE_HI);
        if (ln->deco == DECO_TABLE) draw_table_line(ln->a, ln->b, ox, ly, ln->h, ln->header);
        for (int q = 0; q < ln->quote; q++) rrect(ox + q * QUOTE_INDENT + 4, ly, 4, ln->h, 2, C_ACCENT, 255);
        for (int k = 0; k < ln->nrun; k++) {
            const Run* r = &L->runs[ln->run0 + k];
            int ty = ly + ln->base - r->f->ascent;
            if (r->style & ST_CODE) rrect(ox + r->x - 5, ly + ln->base - mono.ascent - 4, r->w + 10, mono.line + 6, 8,
                                          L->pal->code_bg, 255);
            draw_text(r->f, ox + r->x, ty, r->s, r->e, r->color);
            if (r->style & ST_STRIKE) fill(ox + r->x, ly + ln->base - r->f->ascent / 3, r->w, 2, r->color);
            if (r->style & ST_LINK) fill(ox + r->x, ly + ln->base + 3, r->w, 1, r->color);
        }
    }
}

// Where the text ends (for the caret): x after the last run of the last line, and that line's top and height.
static void layout_end(const Layout* L, int* x, int* y, int* h) {
    *x = 0, *y = 0, *h = TEXT_LINE_H;
    if (!L->n_lines) return;
    const Line* ln = &L->lines[L->n_lines - 1];
    *y = ln->y, *h = ln->h;
    if (ln->nrun) {
        const Run* r = &L->runs[ln->run0 + ln->nrun - 1];
        *x = r->x + r->w;
    }
}

