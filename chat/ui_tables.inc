// Complete table lines ("| a | b |") become grid rows:
//   '\x01' + kind (T top, R row, M separator, B bottom) + column widths in pixels ("120,80,") + ';' + cells
// separated by '\x02'.

#define MAX_COLS 12
#define CELL_PAD 18

static int split_cells(const char* a, const char* b, const char** cs, const char** ce) {
    while (a < b && *a == ' ') a++;
    if (a < b && *a == '|') a++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\r')) b--;
    if (b > a && b[-1] == '|') b--;
    int n = 0;
    while (a <= b && n < MAX_COLS) {
        const char* p = a;
        while (p < b && *p != '|') p++;
        const char* s = a, * e = p;
        while (s < e && *s == ' ') s++;
        while (e > s && e[-1] == ' ') e--;
        cs[n] = s, ce[n] = e, n++;
        if (p >= b) break;
        a = p + 1;
    }
    return n;
}

static int is_separator(const char** cs, const char** ce, int n) {
    for (int i = 0; i < n; i++) {
        if (cs[i] == ce[i]) return 0;
        for (const char* p = cs[i]; p < ce[i]; p++)
            if (*p != '-' && *p != ':' && *p != ' ') return 0;
    }
    return n > 0;
}

static int clean_cell(const char* s, const char* e, char* out, int max) {   // drops ** and ` markers
    int n = 0;
    while (s < e && n < max - 1) {
        if (s + 1 < e && s[0] == '*' && s[1] == '*') {
            s += 2;
            continue;
        }
        if (*s == '`') {
            s++;
            continue;
        }
        out[n++] = *s++;
    }
    out[n] = 0;
    return n;
}

static void put_row(char** o, char kind, const int* widths, int ncols) {
    *(*o)++ = '\x01';
    *(*o)++ = kind;
    for (int i = 0; i < ncols; i++) *o += sprintf(*o, "%d,", widths[i]);
    *(*o)++ = ';';
}

static char* format_tables(const char* text) {
    size_t len = strlen(text);
    char* out = malloc(len * 2 + 4096);
    char* o = out;
    const char* s = text;
    char cell[512];
    while (*s) {
        const char* nl = strchr(s, '\n');
        const char* t = s;
        while (*t == ' ') t++;
        if (!nl || *t != '|') {
            const char* e = nl ? nl + 1 : s + strlen(s);
            memcpy(o, s, e - s);
            o += e - s;
            s = e;
            continue;
        }
        int rows = 0, widths[MAX_COLS] = {0}, ncols = 0;
        const char* cs[MAX_COLS], * ce[MAX_COLS];
        const char* p = s;
        while (*p) {
            const char* q = p;
            while (*q == ' ') q++;
            const char* e = strchr(p, '\n');
            if (*q != '|' || !e) break;
            int n = split_cells(p, e, cs, ce);
            if (!is_separator(cs, ce, n))
                for (int i = 0; i < n; i++) {
                    int cl = clean_cell(cs[i], ce[i], cell, sizeof(cell));
                    int w = text_width(&font_bold, cell, cell + cl);
                    if (w > widths[i]) widths[i] = w;
                }
            if (n > ncols) ncols = n;
            rows++;
            p = e + 1;
        }
        if (rows < 2) {
            memcpy(o, s, nl + 1 - s);
            o += nl + 1 - s;
            s = nl + 1;
            continue;
        }
        put_row(&o, 'T', widths, ncols);
        *o++ = '\n';
        for (const char* r = s; r < p;) {
            const char* e = strchr(r, '\n');
            int n = split_cells(r, e, cs, ce);
            if (is_separator(cs, ce, n)) {
                put_row(&o, 'M', widths, ncols);
            } else {
                put_row(&o, 'R', widths, ncols);
                for (int i = 0; i < n && i < ncols; i++) {
                    if (i) *o++ = '\x02';
                    o += clean_cell(cs[i], ce[i], o, (int)(ce[i] - cs[i]) + 1);
                }
            }
            *o++ = '\n';
            r = e + 1;
        }
        put_row(&o, 'B', widths, ncols);
        *o++ = '\n';
        s = p;
    }
    *o = 0;
    return out;
}

static void draw_table_line(const char* a, const char* b, int x, int top, int h, int header) {
    char kind = a[1];
    int widths[MAX_COLS], n = 0;
    const char* p = a + 2;
    while (p < b && *p != ';' && n < MAX_COLS) {
        widths[n++] = atoi(p);
        while (p < b && *p != ',') p++;
        p++;
    }
    p++;
    int xs[MAX_COLS + 1];
    xs[0] = x;
    for (int i = 0; i < n; i++) xs[i + 1] = xs[i] + widths[i] + 2 * CELL_PAD;
    if (kind != 'R') {
        fill(xs[0], top, xs[n] - xs[0] + 2, 2, kind == 'M' ? C_ACCENT : C_LINE_HI);
        return;
    }
    if (header) fill(xs[0], top, xs[n] - xs[0], h, 0x12274C);
    for (int i = 0; i <= n; i++) fill(xs[i], top, 2, h, C_LINE_HI);
    const Font* f = header ? &font_bold : &font;
    for (int i = 0; i < n && p <= b; i++) {
        const char* e = p;
        while (e < b && *e != '\x02') e++;
        draw_text(f, xs[i] + CELL_PAD, top + (h - f->line) / 2, p, e, header ? 0xFFFFFF : C_TEXT);
        p = e + 1;
    }
}

