
#define KB_ROWS 6
#define KB_COLS 12
// Special keys: ⇧ shift, ⌫ delete, ␣ space, ⏎ send, [emoji], [lang] (next layout); dead keys (accents) are
// listed per layout in kb_dead. A key repeated in neighbouring columns is one wide key.
static const char* kb_layouts[N_KB_LAYOUTS][KB_ROWS][KB_COLS] = {
    [KB_ES] = {{"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "¿", "?"},
               {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "´", "⌫"},
               {"a", "s", "d", "f", "g", "h", "j", "k", "l", "ñ", "¡", "!"},
               {"⇧", "z", "x", "c", "v", "b", "n", "m", ",", ".", ":", "-"},
               {";", "_", "+", "=", "*", "/", "%", "&", "<", ">", "(", ")"},
               {"[lang]", "\"", "'", "@", "#", "␣", "␣", "␣", "[emoji]", "[emoji]", "⏎", "⏎"}},
    [KB_EN] = {{"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "?", "!"},
               {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "'", "⌫"},
               {"a", "s", "d", "f", "g", "h", "j", "k", "l", ":", ";", "\""},
               {"⇧", "z", "x", "c", "v", "b", "n", "m", ",", ".", "-", "/"},
               {"_", "+", "=", "*", "%", "&", "<", ">", "(", ")", "[", "]"},
               {"[lang]", "@", "#", "$", "~", "␣", "␣", "␣", "[emoji]", "[emoji]", "⏎", "⏎"}},
    [KB_PT] = {{"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "?", "!"},
               {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "´", "⌫"},
               {"a", "s", "d", "f", "g", "h", "j", "k", "l", "ç", "~", "^"},
               {"⇧", "z", "x", "c", "v", "b", "n", "m", ",", ".", ":", "-"},
               {";", "_", "+", "=", "*", "/", "%", "&", "(", ")", "\"", "'"},
               {"[lang]", "@", "#", "`", "$", "␣", "␣", "␣", "[emoji]", "[emoji]", "⏎", "⏎"}},
    [KB_RU] = {{"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "?", "!"},
               {"й", "ц", "у", "к", "е", "н", "г", "ш", "щ", "з", "х", "⌫"},
               {"ф", "ы", "в", "а", "п", "р", "о", "л", "д", "ж", "э", "ъ"},
               {"⇧", "я", "ч", "с", "м", "и", "т", "ь", "б", "ю", "ё", ","},
               {".", ":", ";", "-", "_", "+", "=", "*", "/", "(", ")", "\""},
               {"[lang]", "@", "#", "%", "'", "␣", "␣", "␣", "[emoji]", "[emoji]", "⏎", "⏎"}},
};
static const char* kb_names[N_KB_LAYOUTS] = {"ES", "EN", "PT", "RU"};
static const char* kb_dead[N_KB_LAYOUTS][4] = {[KB_ES] = {"´"}, [KB_PT] = {"´", "~", "^", "`"}};

static int is_dead(int layout, const char* key) {
    for (int i = 0; i < 4 && kb_dead[layout][i]; i++)
        if (!strcmp(kb_dead[layout][i], key)) return 1;
    return 0;
}

#include "emoji_pages.h"
static const char* kb_emoji_bar[KB_COLS] = {"[abc]", "[abc]", "[t0]", "[t1]", "[t2]", "[t3]", "[t4]",
                                            "[t5]", "[t6]", "⌫", "⏎", "⏎"};
_Static_assert(EMOJI_ROWS == KB_ROWS - 1 && EMOJI_COLS == KB_COLS && EMOJI_PAGES == 7, "emoji layout");
static const char* emoji_titles[N_LANGS][EMOJI_PAGES] = {
    {"Caras", "Gestos y personas", "Animales y naturaleza", "Comida y bebida", "Actividades y viajes", "Objetos",
     "Corazones y símbolos"},
    {"Smileys", "Gestures & people", "Animals & nature", "Food & drink", "Activities & travel", "Objects",
     "Hearts & symbols"},
    {"Carinhas", "Gestos e pessoas", "Animais e natureza", "Comida e bebida", "Atividades e viagens", "Objetos",
     "Corações e símbolos"},
    {"Смайлики", "Жесты и люди", "Животные и природа", "Еда и напитки", "Занятия и путешествия", "Предметы",
     "Сердца и символы"},
};

static const char* kb_key(const Kb* kb, int row, int col) {
    if (kb->page == 0) return kb_layouts[kb->layout][row][col];
    if (row < EMOJI_ROWS) return emoji_keys[kb->page - 1][row * EMOJI_COLS + col];
    return kb_emoji_bar[col];
}

static int kb_span(const Kb* kb, int row, int col) {
    int span = 1;
    while (col + span < KB_COLS && !strcmp(kb_key(kb, row, col + span), kb_key(kb, row, col))) span++;
    return span;
}

void kb_init(Kb* kb, int layout) {
    memset(kb, 0, sizeof(*kb));
    kb->layout = layout, kb->row = 1, kb->last_emoji_page = 1;
}

void kb_move(Kb* kb, int dx, int dy) {
    if (dy) kb->row = (kb->row + KB_ROWS + dy) % KB_ROWS;
    if (dx < 0) {
        while (kb->col > 0 && !strcmp(kb_key(kb, kb->row, kb->col - 1), kb_key(kb, kb->row, kb->col))) kb->col--;
        kb->col = (kb->col + KB_COLS - 1) % KB_COLS;
    }
    if (dx > 0) {
        while (kb->col < KB_COLS - 1 && !strcmp(kb_key(kb, kb->row, kb->col + 1), kb_key(kb, kb->row, kb->col))) kb->col++;
        kb->col = (kb->col + 1) % KB_COLS;
    }
}

void kb_toggle_emoji(Kb* kb) { kb->page = kb->page ? 0 : kb->last_emoji_page; }

void kb_append(char* out, int max, const char* s) {
    size_t n = strlen(out), m = strlen(s);
    if (n + m < (size_t)max) memcpy(out + n, s, m + 1);
}

void kb_backspace(char* out) {
    size_t n = strlen(out);
    while (n > 0) {
        n--;
        if (((uint8_t)out[n] & 0xC0) != 0x80) break;
    }
    out[n] = 0;
}

static uint32_t upper_cp(uint32_t c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}

// A key's text given shift and a pending accent ("´" + "a" = "á").
static void kb_compose(const char* key, int shift, const char* dead, char* out, int max) {
    static const char* table[][3] = {{"´", "a", "á"}, {"´", "e", "é"}, {"´", "i", "í"}, {"´", "o", "ó"}, {"´", "u", "ú"},
                                     {"~", "a", "ã"}, {"~", "o", "õ"}, {"~", "n", "ñ"}, {"^", "a", "â"}, {"^", "e", "ê"},
                                     {"^", "o", "ô"}, {"`", "a", "à"}};
    const char* base = key;
    if (dead)
        for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
            if (!strcmp(table[i][0], dead) && !strcmp(table[i][1], key)) base = table[i][2];
    int n = 0;
    for (const char* p = base; *p && n < max - 5;) {
        uint32_t c = utf8_next(&p);
        n += utf8_put(shift ? upper_cp(c) : c, out + n);
    }
    out[n] = 0;
}

int kb_press(Kb* kb, char* out, int max) {
    const char* key = kb_key(kb, kb->row, kb->col);
    if (!strcmp(key, "⏎")) return 1;
    if (!strcmp(key, "⌫")) kb_backspace(out);
    else if (!strcmp(key, "⇧")) kb->shift = !kb->shift;
    else if (!strcmp(key, "␣")) kb_append(out, max, " "), kb->dead = NULL;
    else if (!strcmp(key, "[emoji]")) kb->page = kb->last_emoji_page;
    else if (!strcmp(key, "[abc]")) kb->page = 0;
    else if (!strcmp(key, "[lang]")) kb->layout = (kb->layout + 1) % N_KB_LAYOUTS, kb->shift = 0, kb->dead = NULL;
    else if (!strncmp(key, "[t", 2)) kb->page = kb->last_emoji_page = 1 + (key[2] - '0');
    else if (kb->page == 0 && is_dead(kb->layout, key)) {
        if (kb->dead && !strcmp(kb->dead, key)) kb_append(out, max, key), kb->dead = NULL;   // twice: the accent itself
        else kb->dead = key;
    } else {
        char s[32];
        kb_compose(key, kb->shift, kb->dead, s, sizeof(s));
        if (kb->dead && !strcmp(s, key)) kb_append(out, max, kb->dead);   // accent that does not combine: keep it
        kb_append(out, max, s);
        kb->dead = NULL, kb->shift = 0;   // shift applies to one letter, like a phone keyboard
    }
    if (kb->page) kb->last_emoji_page = kb->page;
    return 0;
}

#define KEY_W 112
#define KEY_H 64
#define KEY_GAP 10
#define KEYS_W (KB_COLS * (KEY_W + KEY_GAP) - KEY_GAP)
#define FIELD_H 116
#define PANEL_PAD 30
#define PANEL_H (PANEL_PAD + FIELD_H + 24 + KB_ROWS * (KEY_H + KEY_GAP) - KEY_GAP + PANEL_PAD)
#define PANEL_Y (SCREEN_H - FOOTER_H - PANEL_H)

int kb_pointer(Kb* kb,int x,int y) {
    int x0=(SCREEN_W-KEYS_W)/2;
    int y0=PANEL_Y+PANEL_PAD+FIELD_H+24;
    x-=x0;y-=y0;
    if(x<0 || y<0 || x>=KEYS_W || y>=KB_ROWS*(KEY_H+KEY_GAP)-KEY_GAP) return 0;
    if(x%(KEY_W+KEY_GAP)>=KEY_W || y%(KEY_H+KEY_GAP)>=KEY_H) return 0;
    kb->col=x/(KEY_W+KEY_GAP);kb->row=y/(KEY_H+KEY_GAP);return 1;
}

static void draw_field(int x, int y, int w, const char* text, double time) {
    rrect(x, y, w, FIELD_H, 20, 0x050E22, 255);
    rrect_line(x, y, w, FIELD_H, 20, 2, C_ACCENT_HI, 170);
    int pad = 28, inner_w = w - 2 * pad;
    int caret_x, caret_y, caret_h;
    int blink = fmod(time, 1.0) < 0.6;
    if (!text[0]) {
        draw_str(&font, x + pad, y + (FIELD_H - font.line) / 2, tr(S_PLACEHOLDER), C_TEXT_MUTED);
        if (blink) rrect(x + pad - 4, y + (FIELD_H - 36) / 2, 3, 36, 1, C_ACCENT_HI, 255);
        return;
    }
    static Layout* L;
    Layout* l = layout_get(&L, text, strlen(text), inner_w, &PAL_FIELD, 1);
    int area = FIELD_H - 20;
    int oy = y + 10 + (l->height <= area ? (area - l->height) / 2 : area - l->height);   // keep the end in view
    set_clip(x + 4, y + 4, x + w - 4, y + FIELD_H - 4);
    draw_layout(l, x + pad, oy);
    layout_end(l, &caret_x, &caret_y, &caret_h);
    size_t n = strlen(text);
    for (size_t i = n; i > 0 && text[i - 1] == ' '; i--) caret_x += font.space;   // trailing spaces
    if (blink) rrect(x + pad + caret_x + 2, oy + caret_y + (caret_h - 36) / 2, 3, 36, 1, C_ACCENT_HI, 255);
    no_clip();
}

static void key_label(const Kb* kb, const char* key, char* out, int max, const Font** f) {
    *f = &font;
    if (!strcmp(key, "␣")) snprintf(out, max, "%s", tr(S_SPACE_KEY)), *f = &font_small;
    else if (!strcmp(key, "⏎")) snprintf(out, max, "%s", tr(S_SEND_KEY)), *f = &font_bold;
    else if (!strcmp(key, "[emoji]")) snprintf(out, max, "😀");
    else if (!strcmp(key, "[abc]")) snprintf(out, max, "%s", kb_layouts[kb->layout][1][0][0] & 0x80 ? "АБВ" : "ABC"), *f = &font_bold;
    else if (!strcmp(key, "[lang]")) snprintf(out, max, "🌐 %s", kb_names[kb->layout]), *f = &font_small;
    else if (!strncmp(key, "[t", 2)) snprintf(out, max, "%s", emoji_tab[key[2] - '0']), *f = &font_big;
    else if (kb->page > 0) snprintf(out, max, "%s", key), *f = &font_big;   // emoji at ~25 px
    else if (is_dead(kb->layout, key)) snprintf(out, max, "%s", key), *f = &font_big;   // accents are tiny: bigger
    else if (!strcmp(key, "⇧") || !strcmp(key, "⌫")) snprintf(out, max, "%s", key);
    else kb_compose(key, kb->shift, kb->dead, out, max);
}

// One key (its first column k), plain or selected.
static void kb_draw_key(const Kb* kb, int r, int k, int x0, int y0, int sel) {
    const char* key = kb_key(kb, r, k);
    int span = kb_span(kb, r, k);
    int x = x0 + k * (KEY_W + KEY_GAP), ky = y0 + r * (KEY_H + KEY_GAP), w = span * (KEY_W + KEY_GAP) - KEY_GAP;
    int special = key[0] == '[' || !strcmp(key, "⇧") || !strcmp(key, "⌫") || !strcmp(key, "␣") ||
                  (kb->page == 0 && is_dead(kb->layout, key));
    int enter = !strcmp(key, "⏎");
    int on = (!strcmp(key, "⇧") && kb->shift) || (kb->dead && !strcmp(key, kb->dead)) ||
             (kb->page > 0 && !strncmp(key, "[t", 2) && key[2] - '0' == kb->page - 1);
    if (sel) {
        rrect(x - 7, ky - 7, w + 14, KEY_H + 14, 20, C_ACCENT_HI, 40);
        rrect(x - 3, ky - 3, w + 6, KEY_H + 6, 16, C_ACCENT_HI, 90);
        rrect(x, ky, w, KEY_H, 13, 0x1C86EA, 255);
    } else {
        rrect(x, ky, w, KEY_H, 13, enter ? C_ACCENT : special ? C_KEY_SPECIAL : C_KEY, 255);
        if (on) rrect_line(x, ky, w, KEY_H, 13, 2, C_ACCENT_HI, 255);
    }
    char label[48];
    const Font* f;
    key_label(kb, key, label, sizeof(label), &f);
    int tw = str_width(f, label);
    uint32_t col = sel || enter ? 0xFFFFFF : on ? C_ACCENT_HI : special ? C_TEXT_DIM : 0xEEF4FF;
    draw_str(f, x + (w - tw) / 2, ky + (KEY_H - f->line) / 2, label, col);
}

// The keyboard is drawn in two layers: everything that only changes with the layout, page, shift or accent
// (backdrop, panel, every key, footer) is kept in kb_cache; each frame copies it and draws only the selected
// key and the text field on top. So moving around costs almost nothing, whatever is behind. (kb_cache is declared
// with the backdrop; without memory for it, every frame draws the whole keyboard.)

void draw_keyboard(const Kb* kb, const char* text, double time) {
    int px = (SCREEN_W - KEYS_W) / 2 - PANEL_PAD;
    int x0 = px + PANEL_PAD, y = PANEL_Y + PANEL_PAD, y0 = y + FIELD_H + 24;
    int sig = kb->layout | kb->page << 3 | kb->shift << 7 | ui_lang << 8 |
              (kb->dead ? 1 + (int)((uintptr_t)kb->dead % 4093) : 0) << 12;
    if (!kb_cache) kb_cache = ui_screen_buf();
    if (sig != kb_cache_sig || !kb_cache) {
        ui_backdrop_draw();
        int rad[4] = {30, 30, 0, 0};
        rrect4(px, PANEL_Y, KEYS_W + 2 * PANEL_PAD, PANEL_H + 1, rad, 0, C_PANEL, 255);
        rrect4(px, PANEL_Y, KEYS_W + 2 * PANEL_PAD, PANEL_H + 1, rad, 1, C_LINE_HI, 255);
        for (int r = 0; r < KB_ROWS; r++)
            for (int k = 0; k < KB_COLS; k++)
                if (k == 0 || strcmp(kb_key(kb, r, k), kb_key(kb, r, k - 1))) kb_draw_key(kb, r, k, x0, y0, 0);
        const Hint h_letters[] = {{BTN_CROSS, S_KB_TYPE}, {BTN_SQUARE, S_KB_DELETE}, {BTN_TRIANGLE, S_KB_SPACE},
                                  {BTN_L1, S_KB_SHIFT},   {BTN_R1, S_KB_EMOJI},      {BTN_L2, S_KB_DICTATE},
                                  {BTN_R2, S_KB_SEND},    {BTN_CIRCLE, S_KB_CLOSE}};
        const Hint h_emoji[] = {{BTN_CROSS, S_KB_TYPE}, {BTN_SQUARE, S_KB_DELETE}, {BTN_TRIANGLE, S_KB_SPACE},
                                {BTN_R1, S_KB_LETTERS}, {BTN_R2, S_KB_SEND},      {BTN_CIRCLE, S_KB_CLOSE}};
        if (kb->page) draw_footer(h_emoji, 6, emoji_titles[ui_lang][kb->page - 1]);
        else draw_footer(h_letters, 8, NULL);
        if (kb_cache) {
            memcpy(kb_cache, back, SCREEN_W * SCREEN_H * 4);
            kb_cache_sig = sig;
        }
    } else {
        memcpy(back, kb_cache, SCREEN_W * SCREEN_H * 4);
    }
    int k = kb->col;
    while (k > 0 && !strcmp(kb_key(kb, kb->row, k - 1), kb_key(kb, kb->row, k))) k--;   // first column of a wide key
    kb_draw_key(kb, kb->row, k, x0, y0, 1);
    draw_field(x0, y, KEYS_W, text, time);
}

