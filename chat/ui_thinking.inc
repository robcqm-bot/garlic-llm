
#define THINK_LINES 4
#define THINK_HEAD_H 50
#define THINK_PAD 16
#define THINK_TAIL 900   // bytes of the reasoning laid out (from the start of a line): its last lines are shown

static int think_panel_h(void) { return THINK_HEAD_H + 2 * THINK_PAD + THINK_LINES * TEXT_LINE_H; }
static int think_label_h(void) { return font_small.line + 14; }

static void draw_thinking(const ChatView* v, int x, int y, int w) {
    static Layout* lay;
    static char tail[THINK_TAIL + 3200];
    int cy = y + 24;   // level with the logo next to the reply
    float a = 0.5f + 0.5f * sinf((float)v->time * 6.0f);
    circle(x + 8, cy, 7, 0, C_ACCENT_HI, (int)(110 + 145 * a));
    draw_str(&font, x + 28, cy - font.line / 2, tr(S_THINKING), C_ACCENT_HI);
    char s[64];
    snprintf(s, sizeof(s), "%d / %d  ·  %d s", v->think_n, v->think_cap, (int)v->think_s);
    draw_str(&font_small, x + w - str_width(&font_small, s), cy - font_small.line / 2, s, C_TEXT_MUTED);
    int by = y + THINK_HEAD_H - 4, n = v->think_n < v->think_cap ? v->think_n : v->think_cap;
    rrect(x, by, w, 4, 2, 0x1B3156, 255);
    int fw = v->think_cap > 0 ? (int)((long long)w * n / v->think_cap) : 0;
    if (fw > 0) rrect(x, by, fw < 4 ? 4 : fw, 4, 2, C_ACCENT_HI, 255);
    int py = y + THINK_HEAD_H + 8, ph = 2 * THINK_PAD + THINK_LINES * TEXT_LINE_H - 8;
    rrect(x, py, w, ph, 18, C_SURFACE, 210);
    rrect_line(x, py, w, ph, 18, 1, C_LINE, 255);
    rrect(x + 14, py + 14, 4, ph - 28, 2, C_ACCENT, 170);
    const char* t = v->think_text;
    size_t len = v->think_len;
    if (!t || !len) return;
    size_t from = 0;   // the start of the line THINK_TAIL bytes from the end (or of a character, in a very long one)
    if (len > THINK_TAIL) {
        from = len - THINK_TAIL;
        while (from > 0 && t[from - 1] != '\n' && len - from < sizeof(tail) - 8) from--;
        if (from > 0 && t[from - 1] != '\n') {
            from = len - THINK_TAIL;
            while (from < len && ((uint8_t)t[from] & 0xC0) == 0x80) from++;
        }
    }
    int fences = 0;   // inside a code block there: open one, so that code stays code
    for (size_t i = 0; i + 2 < from; i++)
        if (t[i] == '`' && t[i + 1] == '`' && t[i + 2] == '`') fences++, i += 2;
    size_t k = 0;
    if (fences & 1) memcpy(tail, "```\n", 4), k = 4;
    memcpy(tail + k, t + from, len - from);
    k += len - from;
    tail[k] = 0;   // (layout_build reads up to the NUL; the buffer may still hold the end of a longer, earlier text)
    int tx = x + 34, tw = w - 34 - THINK_PAD;
    Layout* L = layout_get(&lay, tail, k, tw, &PAL_NOTE, 0);
    int cx0 = clip_x0, cy0 = clip_y0, cx1 = clip_x1, cy1 = clip_y1;
    int top = py + 10, bottom = py + ph - 10;
    // the top rows of the text fade into the panel (the line half shown there): the bare panel is kept first
    enum { FADE = 46 };
    static uint32_t band[FADE * SCREEN_W];
    int fx0 = tx - 4 > cx0 ? tx - 4 : cx0, fx1 = x + w - 4 < cx1 ? x + w - 4 : cx1;
    for (int r = 0; r < FADE && fx1 > fx0; r++)
        if (top + r >= cy0 && top + r < cy1) memcpy(band + r * SCREEN_W, back + (top + r) * SCREEN_W + fx0, (fx1 - fx0) * 4u);
    set_clip(cx0, top > cy0 ? top : cy0, cx1, bottom < cy1 ? bottom : cy1);
    draw_layout(L, tx, py + ph - THINK_PAD + 4 - L->height);
    set_clip(cx0, cy0, cx1, cy1);
    for (int r = 0; r < FADE && fx1 > fx0; r++) {
        if (top + r < cy0 || top + r >= cy1) continue;
        uint32_t a = 255 - 255u * r / FADE, *d = back + (top + r) * SCREEN_W + fx0;
        const uint32_t* b0 = band + r * SCREEN_W;
        for (int i = 0; i < fx1 - fx0; i++) blend(d + i, b0[i] & 0xFFFFFF, a);
    }
}

static void draw_thought(const Msg* m, int x, int y) {
    char s[96];
    int n = snprintf(s, sizeof(s), tr(S_THOUGHT), (int)(m->think_s + 0.5f), m->think_n);
    if (m->think_cut && n > 0 && n < (int)sizeof(s)) snprintf(s + n, sizeof(s) - n, " · %s", tr(S_THINK_CUT));
    circle(x + 6, y + font_small.line / 2, 5, 0, C_ACCENT, 255);
    draw_str(&font_small, x + 20, y, s, C_TEXT_MUTED);
}

static int msg_height(Msg* m, int typing) {
    Layout* L = layout_get(&m->lay, m->text, m->len, msg_layout_width(m->who), msg_palette(m->who), m->who == MSG_USER);
    if (m->who == MSG_USER) return L->height + 2 * BUB_PAD_Y;
    if (m->who == MSG_NOTE) return L->height + 8;
    int h = L->height + (m->think_n ? think_label_h() : 0);
    if (typing && h < 56) h = 56;
    return h < 56 ? 56 : h;
}

static void draw_empty(const ChatView* v) {
    int cx = SCREEN_W / 2, y = 250;
    circle(cx, y + logo_l.h / 2, 120, 0, C_ACCENT, 34);
    circle(cx, y + logo_l.h / 2, 92, 0, C_ACCENT_HI, 26);
    draw_image(&logo_l, cx - logo_l.w / 2, y, 255);
    y += logo_l.h + 26;
    int w1 = str_width(&font_big, "Garlic"), w2 = str_width(&font_big, "LLM");
    int x = cx - (w1 + font_big.space + w2) / 2;
    x = draw_str(&font_big, x, y, "Garlic", 0xFFFFFF);
    draw_str(&font_big, x + font_big.space, y, "LLM", C_ACCENT_HI);
    y += font_big.line + 14;
    char line_[160];
    snprintf(line_, sizeof(line_), tr(S_TAGLINE), v->model ? v->model : "");
    draw_center(&font, cx, y, line_, C_TEXT);
    y += font.line + 6;
    draw_center(&font_small, cx, y, tr(S_EMPTY_HINT), C_TEXT_MUTED);
    y += font_small.line + 44;
    // two action cards
    const Hint acts[2] = {{BTN_CROSS, S_WRITE}, {BTN_SQUARE, S_TALK_HOLD}};
    int ws[2], total = 0;
    for (int i = 0; i < 2; i++) ws[i] = 34 + 14 + str_width(&font, tr(acts[i].label)) + 56, total += ws[i];
    total += 28;
    x = cx - total / 2;
    for (int i = 0; i < 2; i++) {
        rrect(x, y, ws[i], 76, 20, C_SURFACE, 255);
        rrect_line(x, y, ws[i], 76, 20, 1, C_LINE_HI, 255);
        int bw = draw_btn(acts[i].btn, x + 28, y + 38);
        draw_str(&font, x + 28 + bw + 14, y + 38 - font.line / 2, tr(acts[i].label), 0xFFFFFF);
        x += ws[i] + 28;
    }
}

void draw_toast(const char* text, float alpha, int y) {
    if (!text || alpha <= 0) return;
    if (y <= 0) y = SCREEN_H - FOOTER_H - 36;
    text_alpha = (int)(255 * alpha);
    int tw = str_width(&font, text), w = tw + 64, h = 64, x = (SCREEN_W - w) / 2;
    rrect(x, y - h, w, h, h / 2, 0x16335F, 245);
    rrect_line(x, y - h, w, h, h / 2, 1, C_ACCENT_HI, 140);
    draw_str(&font, x + 32, y - h + (h - font.line) / 2, text, 0xFFFFFF);
    text_alpha = 255;
}

void draw_chat(ChatView* v) {
    draw_background();
    const int top = HEADER_H, bottom = SCREEN_H - FOOTER_H;
    const int area_top = top + 28, area_bottom = bottom - 24;
    if (!n_msgs) {
        draw_empty(v);
    } else {
        int typing_last = v->generating || v->reading;
        int total = 0;
        static int heights[MAX_MSGS];
        for (int i = 0; i < n_msgs; i++) {
            heights[i] = msg_height(&msgs[i], typing_last && i == n_msgs - 1);
            if (v->thinking && i == n_msgs - 1 && msgs[i].who == MSG_AI) heights[i] = think_panel_h();
            total += heights[i] + (i ? MSG_GAP : 0);
        }
        int view = area_bottom - area_top, max_scroll = total > view ? total - view : 0;
        if (v->scroll > max_scroll) v->scroll = max_scroll;
        if (v->scroll < 0) v->scroll = 0;
        int y = area_top + (total <= view ? 0 : view - total + v->scroll);
        set_clip(0, top + 1, SCREEN_W, bottom);
        for (int i = 0; i < n_msgs; i++) {
            Msg* m = &msgs[i];
            int h = heights[i];
            if (y + h >= top && y <= bottom) {
                Layout* L = m->lay;
                if (m->who == MSG_USER) {
                    int bw = L->max_w + 2 * BUB_PAD_X;
                    if (bw < 96) bw = 96;
                    int bx = COL_X + COL_W - bw;
                    int rad[4] = {26, 26, 8, 26};
                    rrect4(bx, y, bw, h, rad, 0, C_USER, 255);
                    draw_layout(L, bx + BUB_PAD_X, y + BUB_PAD_Y);
                } else if (m->who == MSG_NOTE) {
                    int nx = (SCREEN_W - L->max_w) / 2;
                    fill(COL_X + 120, y + h / 2, nx - COL_X - 150, 1, C_LINE);
                    fill(nx + L->max_w + 30, y + h / 2, COL_X + COL_W - 120 - nx - L->max_w - 30, 1, C_LINE);
                    draw_layout(L, nx, y + 4);
                } else {
                    circle(COL_X + 28, y + 28, 28, 0, 0x10244A, 255);
                    circle(COL_X + 28, y + 28, 28, 1.2f, C_LINE_HI, 255);
                    if (logo_s.px) draw_image(&logo_s, COL_X + 28 - logo_s.w / 2, y + 28 - logo_s.h / 2, 255);
                    int tx = COL_X + AI_INDENT, ty = y + 4;
                    if (v->thinking && i == n_msgs - 1) {   // still reasoning: its last lines instead
                        draw_thinking(v, tx, ty, COL_W - AI_INDENT);
                        y += h + MSG_GAP;
                        continue;
                    }
                    if (m->think_n) draw_thought(m, tx, ty), ty += think_label_h();
                    draw_layout(L, tx, ty);
                    if (typing_last && i == n_msgs - 1) {
                        if (!L->n_lines || !L->n_runs) {   // nothing written yet: three bouncing dots
                            for (int k = 0; k < 3; k++) {
                                float ph = (float)v->time * 5.0f - k * 0.7f;
                                float a = 0.35f + 0.65f * (0.5f + 0.5f * sinf(ph));
                                circle(tx + 10 + k * 26, ty + 24 - 5 * (0.5f + 0.5f * sinf(ph)), 7, 0, C_ACCENT_HI, (int)(255 * a));
                            }
                        } else {
                            int ex, ey, eh;
                            layout_end(L, &ex, &ey, &eh);
                            float a = 0.5f + 0.5f * sinf((float)v->time * 7.0f);
                            circle(tx + ex + 14, ty + ey + eh / 2, 7, 0, C_ACCENT_HI, (int)(90 + 165 * a));
                        }
                    }
                }
            }
            y += h + MSG_GAP;
        }
        no_clip();
        fade_rows(top + 1, top + 30, 0, 255);
        fade_rows(bottom - 30, bottom, 255, 0);
        if (max_scroll > 0) {   // scroll bar
            int track = area_bottom - area_top, x = COL_X + COL_W + 48;
            int th = track * view / total;
            if (th < 40) th = 40;
            int ty = area_top + (track - th) * (max_scroll - v->scroll) / max_scroll;
            rrect(x, area_top, 6, track, 3, 0x12244A, 255);
            rrect(x, ty, 6, th, 3, C_ACCENT_HI, 200);
        }
    }
    draw_header(v);
    Hint h[8];
    int n = 0;
    if (v->generating) h[n++] = (Hint){BTN_CIRCLE, S_STOP};
    else h[n++] = (Hint){BTN_CROSS, S_WRITE}, h[n++] = (Hint){BTN_SQUARE, S_TALK_HOLD};
    h[n++] = (Hint){BTN_TRIANGLE, S_NEW_CHAT};
    if (n_msgs) h[n++] = (Hint){BTN_UPDOWN, S_SCROLL};
    if (!v->generating) h[n++] = (Hint){BTN_L1, S_VOICE_MODE};
    if (v->can_run && !v->generating) h[n++] = (Hint){BTN_R1, S_PY_RUN};
    char right[64];
    if(v->keyboard_controls&&!v->generating)snprintf(right,sizeof(right),"%s %.1f | F11 %s",tr(S_TEMPERATURE),v->temperature,tr(S_KB_HELP_SHORT));
    else snprintf(right,sizeof(right),"%s %.1f",tr(S_TEMPERATURE),v->temperature);
    if (v->think_avail) {   // R3: thinking. The footer leaves room for L2 / R2; without enough (Portuguese and
        footer_extra = 140;   // Russian with R1 shown) the scroll hint goes, then this one
        if (!v->generating) h[n++] = (Hint){BTN_R3, v->think_on ? S_THINK_ON_HINT : S_THINK_OFF_HINT};
        int avail = SCREEN_W - 2 * 72 - str_width(&font_small, right) - 40 - footer_extra, total = -14;
        for (int i = 0; i < n; i++) total += hint_width(&h[i]) + 14;
        for (int i = 0; i < n && total > avail; i++)
            if (h[i].btn == BTN_UPDOWN) {
                total -= hint_width(&h[i]) + 14;
                memmove(&h[i], &h[i + 1], (n - i - 1) * sizeof(Hint));
                n--;
            }
        if (total > avail && h[n - 1].btn == BTN_R3) n--;
    }
    draw_footer(h, n, right);
    footer_extra = 0;
    int rx = SCREEN_W - 72 - str_width(&font_small, right) - 18;   // L2 / R2 next to the temperature
    int w2 = draw_btn(BTN_R2, rx - 50, SCREEN_H - FOOTER_H / 2);
    draw_btn(BTN_L2, rx - 50 - w2 - 8, SCREEN_H - FOOTER_H / 2);
    draw_toast(v->toast, v->toast_alpha, 0);
}

