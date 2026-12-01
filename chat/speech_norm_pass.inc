typedef struct {
    const char* s;
    int n;
    int L;
    Buf* b;
    char prev[32];      // the previous word, lower case (for "в" before a year, "am" before "1. Mai", ...)
    int prev_cap;       // ... and whether it was capitalised (regnal numbers: Felipe II)
    int century;        // a century word was just read (siglo, século, secolo): Roman numerals follow
    int num_end;        // where the last number ended in s (units after it: 5 kg), and its value
    uint64_t num_v;
} St;

static const char* dec_word(int L, char sepc) {
    if (sepc == ',') {
        static const char* w[NL_] = {"coma", "point", "vírgula", "virgule", "Komma", "virgola", "запятая"};
        return w[L];
    }
    static const char* w[NL_] = {"punto", "point", "ponto", "point", "Punkt", "punto", "точка"};
    return w[L];
}
static const char* pct_word(int L) {
    static const char* w[NL_] = {"por ciento", "percent", "por cento", "pour cent", "Prozent", "per cento", ""};
    return w[L];
}

// a number written as digits, at s[i] (a digit); returns the index after what it consumed
static int number(St* st, int i) {
    const char* s = st->s;
    int n = st->n, L = st->L;
    Buf* b = st->b;
    int a = i;
    while (i < n && is_digit(s[i])) i++;
    int int_end = i;
    uint64_t v = 0;
    int nd = int_end - a, big = nd > 12;
    for (int k = a; k < int_end && !big; k++) v = v * 10 + (uint64_t)(s[k] - '0');
    // thousands groups: 1.250.000 / 1,250,000 / 25 000 (fr, ru, de, or a narrow no-break space)
    char tsep = 0;
    int grouped = 0;
    if (nd <= 3 && !big)
        for (;;) {
            int sl = 1;
            char c = i < n ? s[i] : 0;
            int nbsp = i + 1 < n && (uint8_t)s[i] == 0xC2 && (uint8_t)s[i + 1] == 0xA0;
            int thin = i + 2 < n && (uint8_t)s[i] == 0xE2 && (uint8_t)s[i + 1] == 0x80 && (uint8_t)s[i + 2] == 0xAF;
            if (nbsp) sl = 2, c = ' ';
            if (thin) sl = 3, c = ' ';
            if (!(c == '.' || c == ',' || c == ' ')) break;
            if (c == ' ' && !(nbsp || thin || L == FR || L == RU || L == DE)) break;
            if (tsep && c != tsep) break;
            int j = i + sl;
            if (!(j + 2 < n && is_digit(s[j]) && is_digit(s[j + 1]) && is_digit(s[j + 2])) || (j + 3 < n && is_digit(s[j + 3])))
                break;
            // one group after a single separator: thousands only where the language writes them so
            // (es / pt / it / de / fr / ru "3.500", en / es "3,500"; "3,141" in de, pt, it, fr, ru is a decimal)
            if (!tsep) {
                int more = j + 4 < n && s[j + 3] == c && is_digit(s[j + 4]);
                if (!more && c == '.' && L == EN) break;
                if (!more && c == ',' && L != EN && L != ES) break;
            }
            tsep = c, grouped = 1;
            v = v * 1000 + (uint64_t)((s[j] - '0') * 100 + (s[j + 1] - '0') * 10 + (s[j + 2] - '0'));
            i = j + 3;
        }
    // time: 10:30 (hours up to 24, two-digit minutes)
    if (!grouped && v <= 24 && nd <= 2 && i + 2 < n && s[i] == ':' && is_digit(s[i + 1]) && is_digit(s[i + 2]) &&
        !(i + 3 < n && is_digit(s[i + 3])) && (s[i + 1] - '0') * 10 + (s[i + 2] - '0') < 60) {
        int mm = (s[i + 1] - '0') * 10 + (s[i + 2] - '0');
        i += 3;
        switch (L) {
        case ES: case PT: case IT:
            card(b, L, v, G_F);
            if (mm) word(b, L == PT || L == IT ? "e" : "y"), card(b, L, (uint64_t)mm, G_F);
            break;
        case FR:
            card(b, L, v, G_F), word(b, v == 1 ? "heure" : "heures");
            if (mm) card(b, L, (uint64_t)mm, G_F);
            break;
        case DE:
            card(b, L, v, G_M), word(b, "Uhr");
            if (mm) card(b, L, (uint64_t)mm, G_ALONE);
            {   // "10:30 Uhr": Uhr is said already
                int k = i;
                while (k < n && s[k] == ' ') k++;
                if (k + 3 <= n && !strncmp(s + k, "Uhr", 3) && !alnum_at(s, k + 3, n)) i = k + 3;
            }
            break;
        case RU:
            card(b, L, v, G_M);
            if (mm) {
                if (mm < 10) word(b, "ноль");
                card(b, L, (uint64_t)mm, G_F);
            } else word(b, ru_plural(v, "час", "часа", "часов"));
            break;
        default:
            en_card(b, v);
            if (mm && mm < 10) word(b, "oh");
            if (mm) en_card(b, (uint64_t)mm);
            else word(b, "o'clock");
        }
        return i;
    }
    // French hours: 10h30, 10 h 30, 10h
    if (L == FR && !grouped && v <= 24 && nd <= 2) {
        int k = i;
        if (k < n && s[k] == ' ') k++;
        if (k < n && s[k] == 'h' && !(k + 1 < n && is_letter((uint8_t)s[k + 1]))) {
            int m = k + 1, mm = -1;
            if (m < n && s[m] == ' ') m++;
            if (m + 1 < n && is_digit(s[m]) && is_digit(s[m + 1]) && !(m + 2 < n && is_digit(s[m + 2])))
                mm = (s[m] - '0') * 10 + (s[m + 1] - '0'), k = m + 2;
            else k++;
            card(b, L, v, G_F), word(b, v == 1 ? "heure" : "heures");
            if (mm > 0) card(b, L, (uint64_t)mm, G_F);
            return k;
        }
    }
    // decimal part
    int frac_a = 0, frac_n = 0;
    char dsep = 0;
    if (i + 1 < n && (s[i] == ',' || s[i] == '.') && is_digit(s[i + 1]) && !(grouped && s[i] == tsep)) {
        dsep = s[i];
        frac_a = i + 1;
        int j = frac_a;
        while (j < n && is_digit(s[j])) j++;
        frac_n = j - frac_a;
        i = j;
    }
    // what follows: ordinal marks, %, °, currency, a range, the next word
    int L2 = L < 0 ? EN : L;
    int is_ord = 0, ord_fem = 0, ru_cs = -1, de_ord = 0;
    if (!dsep && !grouped) {
        const uint8_t* q = (const uint8_t*)s + i;
        int left = n - i;
        if (left >= 2 && q[0] == 0xC2 && (q[1] == 0xBA || q[1] == 0xAA)) is_ord = 1, ord_fem = q[1] == 0xAA, i += 2;
        else if (left >= 3 && q[0] == '.' && q[1] == 0xC2 && (q[2] == 0xBA || q[2] == 0xAA))
            is_ord = 1, ord_fem = q[2] == 0xAA, i += 3;
        else if ((L == IT || L == PT) && left >= 3 && q[0] == 0xC2 && q[1] == 0xB0 && q[2] == ' ') {
            char w[32];   // "1° posto": an ordinal when a lower-case word follows (not C / F, degrees)
            int ws = next_word(s, n, i + 2, w, sizeof(w));
            if (ws >= 0 && is_lower((uint8_t)s[ws]) && strcmp(w, "c") && strcmp(w, "f")) is_ord = 1, i += 2;
        } else if (L == EN && left >= 2) {
            char x = (char)(q[0] | 32), y = (char)(q[1] | 32);
            if (((x == 's' && y == 't') || (x == 'n' && y == 'd') || (x == 'r' && y == 'd') || (x == 't' && y == 'h')) &&
                !alnum_at(s, i + 2, n))
                is_ord = 1, i += 2;
        } else if (L == FR && left >= 1) {
            static const char* const suf[] = {"ère", "ème", "ers", "res", "er", "re", "nde", "nd", "e", 0};
            for (int k = 0; suf[k]; k++) {
                int l = (int)strlen(suf[k]);
                if (left >= l && !strncmp((const char*)q, suf[k], l) && !alnum_at(s, i + l, n)) {
                    is_ord = 1, ord_fem = suf[k][0] == 'r' || !strcmp(suf[k], "ère") || !strcmp(suf[k], "nde");
                    i += l;
                    break;
                }
            }
        } else if (L == RU && left >= 3 && q[0] == '-') {
            static const char* const suf[] = {"ого", "ому", "ый", "ий", "ой", "ом", "ым", "ая", "ое", "ых", "ые", "го",
                                              "му", "й", "м", "я", "е", "х", 0};
            static const int cs[] = {2, 4, 0, 0, 0, 1, 3, 5, 6, 7, 8, 2, 4, 0, 1, 5, 6, 7};
            for (int k = 0; suf[k]; k++) {
                int l = (int)strlen(suf[k]);
                if (left >= 1 + l && !strncmp((const char*)q + 1, suf[k], l) && !alnum_at(s, i + 1 + l, n)) {
                    ru_cs = cs[k], is_ord = 1, i += 1 + l;
                    break;
                }
            }
            if (ru_cs == 6) {   // "1990-е годы": plural
                char w[32];
                if (next_word(s, n, i, w, sizeof(w)) >= 0 && !strncmp(w, "год", 6) && strcmp(w, "год")) ru_cs = 8;
            }
        } else if (L == DE && left >= 2 && q[0] == '.' && q[1] == ' ') {
            char w[32];   // am 1. Mai, der 2. Weltkrieg (the period is not a sentence end: speech_text.c)
            int ws = next_word(s, n, i + 1, w, sizeof(w));
            static const char* const months[] = {"januar", "februar", "märz", "april", "mai", "juni", "juli", "august",
                                                 "september", "oktober", "november", "dezember", 0};
            static const char* const art[] = {"der", "die", "das", "den", "dem", "des", "am", "im", "zum", "vom", "beim", "zur", 0};
            if (ws >= 0 && (in_list(w, months) || in_list(st->prev, art))) {
                is_ord = 1, de_ord = 1, i += 1;
                ord_fem = !strcmp(st->prev, "der") || !strcmp(st->prev, "die") || !strcmp(st->prev, "das") ? 0 : 1;
            }
        }
    }
    if (big || (nd > 1 && s[a] == '0' && !dsep)) {   // 0800, long numbers: digit by digit
        digits(b, L2, s + a, i - a);
        return i;
    }
    char nw[48];
    int nws = next_word(s, n, i, nw, sizeof(nw));
    if (nws < 0) nw[0] = 0;
    if (is_ord) {
        if (L == RU) ru_ord(b, v, ru_cs < 0 ? 0 : ru_cs);
        else if (L == DE) {
            ord(b, L, v, 0, 0);
            put(b, de_ord && ord_fem ? "en" : "e");
        } else {
            int fem = ord_fem || (L != EN && L != FR && noun_gender(L, nw, v) == G_F && L != ES);
            static const char* const not_noun[] = {"de", "del", "y", "e", "o", "en", "a", 0};
            ord(b, L2, v, fem, nws >= 0 && !in_list(nw, not_noun));
        }
        return i;
    }
    // Russian years: в 1985 году -> в тысяча девятьсот восемьдесят пятом году
    if (L == RU && !dsep && !grouped) {
        int cs = -1, skip = 0;
        if (!strcmp(nw, "году")) cs = 1;
        else if (v >= 1000 && v <= 2100) {
            if (!strcmp(nw, "год")) cs = 0;
            else if (!strcmp(nw, "года")) cs = 2;
            else if (!strcmp(nw, "годом")) cs = 3;
            else if (!strcmp(nw, "г.")) {
                cs = !strcmp(st->prev, "в") || !strcmp(st->prev, "во") ? 1 : 2;
                skip = 1;
            }
        }
        if (cs >= 0) {
            ru_ord(b, v, cs);
            if (skip) {
                word(b, cs == 1 ? "году" : "года");
                i = nws + (int)strlen("г.");
            }
            return i;
        }
    }
    // percent
    {
        int k = i;
        if (k < n && s[k] == ' ') k++;
        if (k < n && s[k] == '%') {
            if (dsep || (L == RU && in_list(st->prev, (const char* const[]){"около", "более", "менее", "до", "от",
                                                                             "из", "свыше", "порядка", 0})))
                goto say_decimal;   // (said below, then the word)
            card(b, L2, v, L == RU ? G_M : G_ALONE);
            if (L == RU) word(b, ru_plural(v, "процент", "процента", "процентов"));
            else word(b, pct_word(L2));
            return k + 1;
        }
    }
say_decimal:;
    // currency after the number (25 €, 2,50 euros) or before it (handled by the caller: it passes cur)
    int k = i;
    if (k < n && s[k] == ' ') k++;
    const char* cur = NULL;
    int cur_end = k;
    {
        const uint8_t* q = (const uint8_t*)s + k;
        if (k + 2 < n && q[0] == 0xE2 && q[1] == 0x82 && q[2] == 0xAC) cur = "€", cur_end = k + 3;
        else if (k < n && q[0] == '$') cur = "$", cur_end = k + 1;
        else if (k + 1 < n && q[0] == 0xC2 && q[1] == 0xA3) cur = "£", cur_end = k + 2;
    }
    if (st->prev[0] == '$' || !strcmp(st->prev, "€") || !strcmp(st->prev, "£")) cur = st->prev, cur_end = i;
    // the integer part
    int g = noun_gender(L2, nw, v);
    if (cur) g = !strcmp(cur, "£") && (L == ES || L == PT || L == IT || L == FR) ? G_F : G_M;
    if (dsep) g = L == RU ? G_F : G_ALONE;
    // "2,50 euros": said as a price (dos euros con cincuenta)
    static const char* const money[] = {"euros", "euro", "dólares", "dólar", "pesos", "soles", "reais", "libras",
                                        "dollars", "dollar", "pounds", "dollari", 0};
    int money_w = !cur && dsep && frac_n == 2 && L != RU && nws >= 0 && nws <= i + 1 && in_list(nw, money);
    if (money_w) g = noun_gender(L2, nw, v);
    // Russian after около, более, до, от ...: the genitive (около пятнадцати процентов)
    static const char* const ru_gen[] = {"около", "более", "менее", "до", "от", "из", "свыше", "после", "для", "без",
                                         "кроме", "больше", "меньше", "порядка", 0};
    int gen = L == RU && !dsep && v < 1000000 && in_list(st->prev, ru_gen);
    int k2 = i;
    while (k2 < n && s[k2] == ' ') k2++;
    int pct = k2 < n && s[k2] == '%';
    if (L == EN && !dsep && !grouped && !cur && nd == 4 && ((v >= 1100 && v <= 1999) || (v >= 2010 && v <= 2099)))
        en_year(b, (int)v);
    else if (L == DE && !dsep && !grouped && !cur && nd == 4 && v >= 1100 && v <= 1999) {
        sp(b);
        de_lt100(b, (int)(v / 100), 0);
        put(b, "hundert");
        if (v % 100) de_lt100(b, (int)(v % 100), 1);
    } else if (gen) ru_card_gen(b, v, g);
    else card(b, L2, v, g);
    if (money_w) {
        char tmp[48];
        int we = lower_word(s, n, nws, tmp, sizeof(tmp));
        sp(b);
        putn(b, s + nws, we - nws);
        static const char* conj[NL_] = {"con", "", "e", "", "", "e", ""};
        if (*conj[L2]) word(b, conj[L2]);
        card(b, L2, (uint64_t)((s[frac_a] - '0') * 10 + (s[frac_a + 1] - '0')), G_ALONE);
        return we;
    }
    // the decimals
    int cents = cur && dsep && frac_n == 2;
    if (dsep && !cents) {
        if (L == RU && frac_n <= 3) {
            word(b, ru_plural(v, "целая", "целых", "целых"));
            uint64_t f = 0;
            for (int j = 0; j < frac_n; j++) f = f * 10 + (uint64_t)(s[frac_a + j] - '0');
            card(b, L, f, G_F);
            static const char* d1[3][2] = {{"десятая", "десятых"}, {"сотая", "сотых"}, {"тысячная", "тысячных"}};
            word(b, ru_plural(f, d1[frac_n - 1][0], d1[frac_n - 1][1], d1[frac_n - 1][1]));
        } else {
            word(b, dec_word(L2, L == EN ? '.' : dsep));
            if (frac_n <= 2 && s[frac_a] != '0' && L != EN && L != DE) {
                uint64_t f = 0;
                for (int j = 0; j < frac_n; j++) f = f * 10 + (uint64_t)(s[frac_a + j] - '0');
                card(b, L2, f, G_ALONE);
            } else digits(b, L2, s + frac_a, frac_n);
        }
    }
    if (pct) {
        if (gen) word(b, v % 10 == 1 && v % 100 != 11 ? "процента" : "процентов");
        else if (L == RU) word(b, dsep ? "процента" : ru_plural(v, "процент", "процента", "процентов"));
        else word(b, pct_word(L2));
        return k2 + 1;
    }
    if (cur) {
        static const char* eur[NL_][2] = {{"euro", "euros"}, {"euro", "euros"}, {"euro", "euros"}, {"euro", "euros"},
                                          {"Euro", "Euro"}, {"euro", "euro"}, {"евро", "евро"}};
        static const char* usd[NL_][2] = {{"dólar", "dólares"}, {"dollar", "dollars"}, {"dólar", "dólares"},
                                          {"dollar", "dollars"}, {"Dollar", "Dollar"}, {"dollaro", "dollari"}, {"доллар", "долларов"}};
        static const char* gbp[NL_][2] = {{"libra", "libras"}, {"pound", "pounds"}, {"libra", "libras"},
                                          {"livre", "livres"}, {"Pfund", "Pfund"}, {"sterlina", "sterline"}, {"фунт", "фунтов"}};
        const char* (*t)[2] = cur[0] == '$' ? usd : !strcmp(cur, "£") ? gbp : eur;
        if (L == RU && t != eur) word(b, ru_plural(v, t[L][0], cur[0] == '$' ? "доллара" : "фунта", t[L][1]));
        else word(b, v == 1 && !dsep ? t[L2][0] : t[L2][1]);
        if (cents) {
            static const char* conj[NL_] = {"con", "", "e", "", "", "e", ""};
            if (*conj[L2]) word(b, conj[L2]);
            uint64_t f = (uint64_t)((s[frac_a] - '0') * 10 + (s[frac_a + 1] - '0'));
            card(b, L2, f, G_ALONE);
        }
        return cur_end > i ? cur_end : i;
    }
    // degrees: 120°C, 20 °C, 5°
    {
        int d = i;
        if (d < n && s[d] == ' ') d++;
        if (d + 1 < n && (uint8_t)s[d] == 0xC2 && (uint8_t)s[d + 1] == 0xB0) {
            static const char* deg[NL_][2] = {{"grado", "grados"}, {"degree", "degrees"}, {"grau", "graus"},
                                              {"degré", "degrés"}, {"Grad", "Grad"}, {"grado", "gradi"}, {"градус", "градусов"}};
            if (L == RU) word(b, ru_plural(v, "градус", "градуса", "градусов"));
            else word(b, v == 1 && !dsep ? deg[L2][0] : deg[L2][1]);
            d += 2;
            if (d < n && (s[d] == 'C' || s[d] == 'F') && !alnum_at(s, d + 1, n)) {
                word(b, L == RU ? (s[d] == 'C' ? "по Цельсию" : "по Фаренгейту") : s[d] == 'C' ? "Celsius" : "Fahrenheit");
                d++;
            }
            return d;
        }
    }
    // a range: 5-7, 1914-1918 (not 2023-10-12)
    if (i + 1 < n && s[i] == '-' && is_digit(s[i + 1])) {
        int j = i + 1;
        while (j < n && is_digit(s[j])) j++;
        if (!(j < n && s[j] == '-' && j + 1 < n && is_digit(s[j + 1])) && !(j < n && is_letter((uint8_t)s[j]))) {
            static const char* to[NL_] = {"a", "to", "a", "à", "bis", "a", ""};
            if (*to[L2]) word(b, to[L2]);
            return i + 1;   // the second number is read next, as a number of its own
        }
    }
    return i;
}

// units after a number: 5 kg, 20 km, 30 min (singular after 1; Russian by its plural rule)
static int unit(St* st, int i, int j) {
    static const char* const u[] = {"kg", "g", "km", "m", "cm", "mm", "ml", "h", "min", 0};
    static const char* w[9][NL_][2] = {
        {{"kilo", "kilos"}, {"kilo", "kilos"}, {"quilo", "quilos"}, {"kilo", "kilos"}, {"Kilo", "Kilo"}, {"chilo", "chili"}, {0, 0}},
        {{"gramo", "gramos"}, {"gram", "grams"}, {"grama", "gramas"}, {"gramme", "grammes"}, {"Gramm", "Gramm"}, {"grammo", "grammi"}, {0, 0}},
        {{"kilómetro", "kilómetros"}, {"kilometer", "kilometers"}, {"quilômetro", "quilômetros"}, {"kilomètre", "kilomètres"},
         {"Kilometer", "Kilometer"}, {"chilometro", "chilometri"}, {0, 0}},
        {{"metro", "metros"}, {"meter", "meters"}, {"metro", "metros"}, {"mètre", "mètres"}, {"Meter", "Meter"}, {"metro", "metri"}, {0, 0}},
        {{"centímetro", "centímetros"}, {"centimeter", "centimeters"}, {"centímetro", "centímetros"}, {"centimètre", "centimètres"},
         {"Zentimeter", "Zentimeter"}, {"centimetro", "centimetri"}, {0, 0}},
        {{"milímetro", "milímetros"}, {"millimeter", "millimeters"}, {"milímetro", "milímetros"}, {"millimètre", "millimètres"},
         {"Millimeter", "Millimeter"}, {"millimetro", "millimetri"}, {0, 0}},
        {{"mililitro", "mililitros"}, {"milliliter", "milliliters"}, {"mililitro", "mililitros"}, {"millilitre", "millilitres"},
         {"Milliliter", "Milliliter"}, {"millilitro", "millilitri"}, {0, 0}},
        {{"hora", "horas"}, {"hour", "hours"}, {"hora", "horas"}, {"heure", "heures"}, {"Stunde", "Stunden"}, {"ora", "ore"}, {0, 0}},
        {{"minuto", "minutos"}, {"minute", "minutes"}, {"minuto", "minutos"}, {"minute", "minutes"}, {"Minute", "Minuten"},
         {"minuto", "minuti"}, {0, 0}}};
    static const char* ru[9][3] = {{"килограмм", "килограмма", "килограммов"}, {"грамм", "грамма", "граммов"},
                                   {"километр", "километра", "километров"}, {"метр", "метра", "метров"},
                                   {"сантиметр", "сантиметра", "сантиметров"}, {"миллиметр", "миллиметра", "миллиметров"},
                                   {"миллилитр", "миллилитра", "миллилитров"}, {"час", "часа", "часов"}, {"минута", "минуты", "минут"}};
    if (!(st->num_end == i || (st->num_end == i - 1 && st->s[i - 1] == ' '))) return 0;
    for (int k = 0; u[k]; k++) {
        int l = (int)strlen(u[k]);
        if (j - i != l || strncmp(st->s + i, u[k], l)) continue;
        // km/h
        if (k == 2 && j + 1 < st->n && st->s[j] == '/' && st->s[j + 1] == 'h' && !alnum_at(st->s, j + 2, st->n)) {
            static const char* kmh[NL_] = {"kilómetros por hora", "kilometers per hour", "quilômetros por hora",
                                           "kilomètres heure", "Kilometer pro Stunde", "chilometri orari", "километров в час"};
            word(st->b, kmh[st->L]);
            return j + 2;
        }
        if (st->L == RU) word(st->b, ru_plural(st->num_v, ru[k][0], ru[k][1], ru[k][2]));
        else word(st->b, w[k][st->L][st->num_v == 1 ? 0 : 1]);
        return j;
    }
    return 0;
}

// a word of letters at s[i] (possibly followed by digits: PS4, MP3, Qwen3): returns the index after the letters
static int letters(St* st, int i) {
    const char* s = st->s;
    int n = st->n, L = st->L;
    Buf* b = st->b;
    uint32_t c[64];
    int nc = 0, j = i, upper = 1;
    while (j < n && nc < 64) {
        int l;
        uint32_t x = cp(s + j, &l);
        if (!is_letter(x)) break;
        if (!is_upper(x)) upper = 0;
        c[nc++] = x;
        j += l;
    }
    char low[48];
    lower_word(s, n, i, low, sizeof(low));
    int u = unit(st, i, j);
    if (u) return u;
    // Roman numerals: siglo XIX, Felipe II, XIXe siècle, XIX век
    int core = j, fr_e = 0;   // French "XIXe", "Ier": the capitals before the ordinal mark
    if (!upper && L == FR && nc >= 2 && c[nc - 1] == 'e') core = j - 1, fr_e = 1;
    if (!upper && L == FR && nc >= 3 && c[nc - 2] == 'e' && c[nc - 1] == 'r') core = j - 2, fr_e = 2;
    int all_up = 1;
    for (int k = i; k < core; k++) all_up &= s[k] >= 'A' && s[k] <= 'Z';
    int r = all_up && core > i ? roman(s + i, core - i) : 0;
    if (fr_e && !r) core = j, fr_e = 0;
    if (r) {
        char nw[32];
        if (next_word(s, n, j, nw, sizeof(nw)) < 0) nw[0] = 0;
        int ru_cs = -1;
        if (L == RU) ru_cs = !strcmp(nw, "век") ? 0 : !strcmp(nw, "века") ? 2 : !strcmp(nw, "веке") ? 1 : !strcmp(nw, "веков") ? 7 : -1;
        int ctx = st->century || ru_cs >= 0 || fr_e || !strcmp(nw, "siècle") || !strcmp(nw, "siècles");
        // after a ruler's name: Felipe II -> Felipe segundo (a game or a war: Diablo III, World War II -> three, two)
        static const char* const rulers[] = {"felipe", "carlos", "luis", "juan", "pablo", "enrique", "isabel", "fernando",
                                             "alfonso", "pedro", "jaime", "benedicto", "pío", "león", "gregorio", "juana",
                                             "ricardo", "eduardo", "jorge", "guillermo", "federico", "nicolás", "iván",
                                             "catalina", "alejandro", "constantino", "ramsés", "ptolomeo", "napoleón",
                                             "henry", "charles", "louis", "elizabeth", "edward", "george", "william",
                                             "richard", "james", "mary", "philip", "john", "paul", "leo", "pius", "henri",
                                             "françois", "philippe", "jean", "léon", "felipe", "joão", "dom", "manuel",
                                             "afonso", "luís", "carlo", "vittorio", "umberto", "giovanni", "paolo",
                                             "enrico", "luigi", "federico", "ludwig", "wilhelm", "friedrich", "karl",
                                             "heinrich", "otto", "пётр", "петр", "иван", "николай", "александр",
                                             "екатерина", "павел", "елизавета", "анна", "мария", "людовик", "карл", 0};
        int regnal = core - i >= 2 && in_list(st->prev, rulers);
        if (ctx || core - i >= 2) {
            if (L == RU) ru_ord(b, (uint64_t)r, ru_cs >= 0 ? ru_cs : 0);
            else if (L == FR) {
                if (ctx || r == 1) ord(b, L, (uint64_t)r, 0, 0);
                else fr_card(b, (uint64_t)r, G_M);
            } else if ((L == ES || L == PT) && (ctx || regnal) && r <= 10) ord(b, L, (uint64_t)r, 0, 0);
            else if (L == IT && (ctx || regnal)) ord(b, L, (uint64_t)r, 0, 0);
            else if (L == EN && regnal) word(b, "the"), ord(b, L, (uint64_t)r, 0, 0);
            else if (L == DE && regnal) word(b, "der"), ord(b, L, (uint64_t)r, 0, 0), put(b, "e");
            else card(b, L, (uint64_t)r, G_M);
            if (st->century) st->century = 2;   // (siglos XV y XVI)
            return j;
        }
    }
    static const char* const cent[] = {"siglo", "siglos", "século", "séculos", "secolo", "secoli", 0};
    int is_cent = in_list(low, cent);
    // abbreviations with their periods
    static const char* const ab[][3] = {
        // lang, as written (from here, with the periods), said
        {"es", "a.C.", "antes de Cristo"}, {"es", "a. C.", "antes de Cristo"}, {"es", "d.C.", "después de Cristo"},
        {"es", "d. C.", "después de Cristo"}, {"pt", "a.C.", "antes de Cristo"}, {"pt", "d.C.", "depois de Cristo"},
        {"pt", "a. C.", "antes de Cristo"}, {"pt", "d. C.", "depois de Cristo"},
        {"it", "a.C.", "avanti Cristo"}, {"it", "d.C.", "dopo Cristo"}, {"it", "a. C.", "avanti Cristo"},
        {"it", "d. C.", "dopo Cristo"}, {"fr", "av. J.-C.", "avant Jésus-Christ"}, {"fr", "apr. J.-C.", "après Jésus-Christ"},
        {"fr", "av. J-C", "avant Jésus-Christ"}, {"fr", "apr. J-C", "après Jésus-Christ"},
        {"de", "v. Chr.", "vor Christus"}, {"de", "n. Chr.", "nach Christus"}, {"de", "v.Chr.", "vor Christus"},
        {"de", "n.Chr.", "nach Christus"}, {"ru", "до н. э.", "до нашей эры"}, {"ru", "до н.э.", "до нашей эры"},
        {"ru", "н. э.", "нашей эры"}, {"ru", "н.э.", "нашей эры"}, {"ru", "т. е.", "то есть"}, {"ru", "т.е.", "то есть"},
        {"ru", "т. д.", "так далее"}, {"ru", "т.д.", "так далее"}, {"ru", "т. п.", "тому подобное"},
        {"es", "EE. UU.", "Estados Unidos"}, {"es", "EE.UU.", "Estados Unidos"}, {"es", "p. ej.", "por ejemplo"},
        {"es", "etc.", "etcétera"}, {"pt", "p. ex.", "por exemplo"}, {"fr", "p. ex.", "par exemple"},
        {"en", "e.g.", "for example"}, {"en", "i.e.", "that is"}, {"en", "etc.", "et cetera"},
        {"de", "z. B.", "zum Beispiel"}, {"de", "z.B.", "zum Beispiel"}, {"de", "d. h.", "das heißt"},
        {"de", "usw.", "und so weiter"}, {"de", "bzw.", "beziehungsweise"}, {"it", "ecc.", "eccetera"},
        {"fr", "etc.", "et cetera"}, {"pt", "etc.", "et cetera"}, {"it", "etc.", "eccetera"}, {0, 0, 0}};
    static const char* names[NL_] = {"es", "en", "pt", "fr", "de", "it", "ru"};
    for (int k = 0; ab[k][0]; k++) {
        int l = (int)strlen(ab[k][1]);
        if (strcmp(ab[k][0], names[L])) continue;
        if (n - i >= l && !strncmp(s + i, ab[k][1], l) && !alnum_at(s, i + l, n)) {
            word(b, ab[k][2]);
            // its period also ended the sentence ("753 a.C. Luego ..."): keep one
            int q = i + l;
            while (q < n && s[q] == ' ') q++;
            int lc;
            if (ab[k][1][l - 1] == '.' && (q >= n || is_upper(cp(s + q, &lc)))) put(b, ".");
            return i + l;
        }
    }
    // dotted capitals: B.C., U.S.A.
    {
        int k = i, cnt = 0;
        while (k + 1 < n && s[k] >= 'A' && s[k] <= 'Z' && s[k + 1] == '.') k += 2, cnt++;
        if (cnt >= 2 && !alnum_at(s, k, n)) {
            sp(b);
            for (int m = 0; m < cnt; m++) {
                if (m) put(b, " ");
                put(b, letter_name(L, (uint8_t)s[i + 2 * m]));
            }
            return k;
        }
    }
    // all-caps acronyms (with digits after: PS4, MP3; a plural s after: GPUs)
    int plural_s = !upper && nc >= 3 && c[nc - 1] == 's';
    for (int k = 0; plural_s && k < nc - 1; k++) plural_s &= is_upper(c[k]);
    // (part of an identifier in code read as prose: pygame.KEYDOWN, K_LEFT, CONFIG.value: as written)
    int ident = (i >= 2 && s[i - 1] == '.' && alnum_at(s, i - 2, n)) || (j + 1 < n && s[j] == '.' && alnum_at(s, j + 1, n)) ||
                (j < n && s[j] == '_') || (i >= 1 && s[i - 1] == '_');
    if (((upper && nc >= 2) || plural_s) && !ident) {
        if (acronym(b, L, c, plural_s ? nc - 1 : nc)) {
            if (plural_s && L == EN) put(b, "s");
            return j;
        }
    }
    // a single letter glued to digits: 9B, 4K, x86, i7, 1080p
    if (nc == 1 && ((j < n && is_digit(s[j])) || (i > 0 && is_digit(s[i - 1])))) {
        word(b, letter_name(L, c[0]) ? letter_name(L, c[0]) : "");
        return j;
    }
    // a plain word: copied (Garlic's own name in Cyrillic for Russian: T3 misreads the Latin letters)
    if (L == RU && j - i == 6 && !strncmp(s + i, "Garlic", 6)) put(b, "Гарлик");
    else putn(b, s + i, j - i);
    st->century = is_cent;
    return j;
}

int st_speak(char* s, int n, int max, const char* lang) {
    static char out[4096];
    Buf b = {out, 0, (int)sizeof(out) < max ? (int)sizeof(out) : max};
    out[0] = 0;
    St st = {s, n, lang_of(lang), &b, {0}, 0, 0, -1, 0};
    if (st.L < 0) return n;   // (Greek and the rest: as written)
    for (int i = 0; i < n;) {
        int l;
        uint32_t c = cp(s + i, &l);
        int j;
        if (is_digit(s[i])) {
            // a minus sign before it: "-5 °C" (copied just before)
            if (i >= 1 && s[i - 1] == '-' && (i == 1 || s[i - 2] == ' ') && b.n && b.p[b.n - 1] == '-') {
                static const char* minus[NL_] = {"menos", "minus", "menos", "moins", "minus", "meno", "минус"};
                b.p[--b.n] = 0;
                word(&b, minus[st.L]);
            }
            if (b.n && b.p[b.n - 1] != ' ' && prev_alnum(s, i)) put(&b, " ");   // PS4 -> pe ese cuatro
            uint64_t v = 0;
            for (int k = i; k < n && is_digit(s[k]) && k < i + 18; k++) v = v * 10 + (uint64_t)(s[k] - '0');
            j = number(&st, i);
            if (j <= i) j = i + 1, putn(&b, s + i, 1);
            st.num_end = j, st.num_v = v;
            st.prev[0] = 0, st.prev_cap = 0;
        } else if (is_letter(c) && (!prev_alnum(s, i) || is_digit(s[i - 1]))) {
            if (i > 0 && is_digit(s[i - 1]) && b.n && b.p[b.n - 1] != ' ') put(&b, " ");   // 5kg, 9B
            char w[32];
            lower_word(s, n, i, w, sizeof(w));
            int cen = st.century;
            j = letters(&st, i);
            if (st.century == 2) st.century = cen;
            snprintf(st.prev, sizeof(st.prev), "%s", w);
            st.prev_cap = is_upper(c);
        } else if ((c == '$' || c == 0x20AC || c == 0xA3) && i + l < n &&
                   (is_digit(s[i + l]) || (s[i + l] == ' ' && i + l + 1 < n && is_digit(s[i + l + 1])))) {
            // currency before a number: $25, € 30
            snprintf(st.prev, sizeof(st.prev), "%s", c == '$' ? "$" : c == 0xA3 ? "£" : "€");
            j = i + l;
            if (s[j] == ' ') j++;
            sp(&b);
            int jj = number(&st, j);
            st.prev[0] = 0;
            j = jj > j ? jj : j + 1;
        } else if (c == 0xBA || c == 0xAA) {   // a lone º ª: Nº 5, n.º 5 -> número; else dropped
            j = i + l;
            int k = b.n;
            if (k >= 2 && b.p[k - 1] == '.' && (b.p[k - 2] | 32) == 'n' && (k == 2 || b.p[k - 3] == ' ')) k -= 2;
            else if (k >= 1 && (b.p[k - 1] | 32) == 'n' && (k == 1 || b.p[k - 2] == ' ')) k -= 1;
            if (k != b.n) {
                static const char* num[NL_] = {"número", "number", "número", "numéro", "Nummer", "numero", "номер"};
                b.n = k, b.p[k] = 0;
                word(&b, num[st.L]);
            }
        } else if (c == '$') {   // a dollar sign not before a number (u$s): dropped
            j = i + 1;
        } else {
            if (st.century && c != ' ' && c != ',' && c != '-') st.century = 0;
            if (!(c == ' ' && b.n && b.p[b.n - 1] == ' ')) putn(&b, s + i, l);
            j = i + l;
        }
        i = j;
    }
    // tidy: single spaces, none at the ends
    int o = 0;
    for (int k = 0; k < b.n; k++) {
        char ch = out[k];
        if (ch == ' ' && (o == 0 || out[o - 1] == ' ')) continue;
        out[o++] = ch;
    }
    while (o && out[o - 1] == ' ') o--;
    if (o >= max) o = max - 1;
    memcpy(s, out, o);
    s[o] = 0;
    return o;
}
