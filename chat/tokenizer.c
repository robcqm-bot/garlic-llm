// Qwen byte-level BPE tokenizer.
//
// Encoding follows Hugging Face's Qwen2 tokenizer: the text is first split with Qwen's pre-tokenizer pattern
//   (?i:'s|'t|'re|'ve|'m|'ll|'d) | [^\r\n\p{L}\p{N}]?\p{L}+ | \p{N} | ?[^\s\p{L}\p{N}]+[\r\n]* | \s*[\r\n]+
//   | \s+(?!\S) | \s+
// (tried in that order at each position), then each piece's bytes are merged pairwise by merge rank.
// Unicode classes are approximated for the scripts a chat in Latin languages needs: letters are ASCII letters
// plus everything outside ASCII except punctuation, symbol and space blocks; numbers are ASCII digits and the
// Latin-1 superscripts / fractions.

#include "tokenizer.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

void tok_free(Tokenizer* t) {
    free(t->raw); free(t->raw_len); free(t->special);
    free(t->keys); free(t->rank); free(t->merged);
    memset(t, 0, sizeof(*t));
}

int tok_load(Tokenizer* t, const uint8_t* data, size_t size) {
    memset(t, 0, sizeof(*t));
    if (!data || size < 1036 || memcmp(data, "PTOK", 4)) return -1;
    uint32_t nv = rd32(data + 4), nm = rd32(data + 8);
    if (!nv || nv > INT_MAX || nm > INT_MAX || nv > (size - 1036) / 3) return -2;
    // Validate the entire layout and all ids before allocating or constructing hash keys.
    size_t off = 1036;
    for (uint32_t i = 0; i < nv; i++) {
        if (size - off < 3 || data[off] > 1) return -2;
        size_t len = data[off+1] | (size_t)data[off+2] << 8;
        off += 3;
        if (len > size - off) return -2;
        off += len;
    }
    if ((size - off) / 12 != nm || (size - off) % 12) return -2;
    for (int i = 0; i < 256; i++) if (rd32(data + 12 + 4*i) >= nv) return -2;
    for (uint32_t i = 0; i < nm; i++)
        for (int j = 0; j < 3; j++) if (rd32(data + off + (size_t)i*12 + j*4) >= nv) return -2;
    size_t cap = 1;
    while (cap < (uint64_t)nm * 2) {
        if (cap > UINT32_MAX / 2u) return -2;
        cap *= 2;
    }
    if (nv > SIZE_MAX / sizeof(void*) || nv > SIZE_MAX / sizeof(uint16_t) ||
        cap > SIZE_MAX / sizeof(uint64_t)) return -2;
    Tokenizer tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.n_vocab = nv; tmp.n_merges = nm; tmp.mask = (uint32_t)(cap - 1);
    tmp.raw = malloc(sizeof(*tmp.raw) * nv);
    tmp.raw_len = malloc(sizeof(*tmp.raw_len) * nv);
    tmp.special = malloc(nv);
    tmp.keys = calloc(cap, sizeof(*tmp.keys));
    tmp.rank = malloc(cap * sizeof(*tmp.rank));
    tmp.merged = malloc(cap * sizeof(*tmp.merged));
    if (!tmp.raw || !tmp.raw_len || !tmp.special || !tmp.keys || !tmp.rank || !tmp.merged) {
        tok_free(&tmp);
        return -1;
    }
    off = 1036;
    for (uint32_t i = 0; i < nv; i++) {
        tmp.special[i] = data[off];
        tmp.raw_len[i] = (uint16_t)(data[off+1] | (uint16_t)data[off+2] << 8);
        tmp.raw[i] = data + off + 3;
        off += 3 + tmp.raw_len[i];
    }
    for (int i = 0; i < 256; i++) {
        uint32_t id = rd32(data + 12 + 4*i);
        tmp.byte_map[i] = id;
        if (tmp.special[id] || tmp.raw_len[id] != 1 || tmp.raw[id][0] != i) {
            tok_free(&tmp);
            return -2;
        }
    }
    // A merge must produce exactly the concatenation of its halves (byte-level BPE). bpe_long re-windows by the
    // tokens' byte lengths, so a merge whose result has another length breaks its arithmetic and it never ends
    // (audit 2026-11-29: found as a hang with an inconsistent fixture). One pass over the merges, at load only.
    size_t o = off;
    for (uint32_t r = 0; r < nm; r++, o += 12) {
        uint32_t a = rd32(data + o), b = rd32(data + o + 4), m = rd32(data + o + 8);
        size_t la = tmp.raw_len[a], lb = tmp.raw_len[b];
        if (tmp.raw_len[m] != la + lb || memcmp(tmp.raw[m], tmp.raw[a], la) ||
            memcmp(tmp.raw[m] + la, tmp.raw[b], lb)) {
            tok_free(&tmp);
            return -2;
        }
    }
    for (uint32_t r = 0; r < nm; r++, off += 12) {
        uint64_t key = ((uint64_t)rd32(data + off) << 32 | rd32(data + off + 4)) + 1;
        uint32_t h = (uint32_t)(key * UINT64_C(0x9E3779B97F4A7C15) >> 40) & tmp.mask;
        while (tmp.keys[h] && tmp.keys[h] != key) h = (h + 1) & tmp.mask;
        if (!tmp.keys[h]) {
            tmp.keys[h] = key; tmp.rank[h] = r; tmp.merged[h] = rd32(data + off + 8);
        }
    }
    *t = tmp;
    t->byte_id = t->byte_map;   // the owned aligned map must point into the published object
    return 0;
}

static int find_merge(const Tokenizer* t, uint32_t a, uint32_t b, uint32_t* merged) {
    uint64_t key = ((uint64_t)a << 32 | b) + 1;
    uint32_t h = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 40) & t->mask;
    while (t->keys[h]) {
        if (t->keys[h] == key) {
            *merged = t->merged[h];
            return (int)t->rank[h];
        }
        h = (h + 1) & t->mask;
    }
    return -1;
}

// ---- Unicode helpers -------------------------------------------------------------------------------------------

static uint32_t next_cp(const uint8_t* s, int n, int i, int* len) {
    uint8_t c = s[i];
    int l = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (i + l > n) l = 1;
    uint32_t cp = l == 1 ? c : l == 2 ? c & 0x1F : l == 3 ? c & 0x0F : c & 0x07;
    for (int k = 1; k < l; k++) cp = cp << 6 | (s[i + k] & 0x3F);
    *len = l;
    return cp;
}

static int is_space(uint32_t c) {
    return c == ' ' || (c >= 9 && c <= 13) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

static int is_num(uint32_t c) {
    return (c >= '0' && c <= '9') || c == 0xB2 || c == 0xB3 || c == 0xB9 || (c >= 0xBC && c <= 0xBE);
}

static int is_letter(uint32_t c) {
    if (c < 0x80) return (c | 32) >= 'a' && (c | 32) <= 'z';
    if (c < 0xC0) return c == 0xAA || c == 0xB5 || c == 0xBA;
    if (c == 0xD7 || c == 0xF7) return 0;
    if (is_space(c) || is_num(c)) return 0;
    if ((c >= 0x2000 && c <= 0x2BFF) || (c >= 0x3000 && c <= 0x303F) || (c >= 0xFE30 && c <= 0xFE4F) ||
        (c >= 0xFF00 && c <= 0xFF20) || (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65) ||
        (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0xE000 && c <= 0xF8FF) || c == 0xFFFD)
        return 0;
    return 1;
}

// Length in bytes of the pre-token starting at byte i.
static int pretoken(const uint8_t* s, int n, int i) {
    int l0, l1;
    uint32_t c = next_cp(s, n, i, &l0);

    // 1. contractions 's 't 're 've 'm 'll 'd (case-insensitive)
    if (c == '\'' && i + 1 < n) {
        uint8_t c1 = s[i + 1] | 32;
        if (c1 == 's' || c1 == 't' || c1 == 'm' || c1 == 'd') return 2;
        if (i + 2 < n) {
            uint8_t c2 = s[i + 2] | 32;
            if ((c1 == 'r' && c2 == 'e') || (c1 == 'v' && c2 == 'e') || (c1 == 'l' && c2 == 'l')) return 3;
        }
    }
    // 2. [^\r\n\p{L}\p{N}]?\p{L}+
    {
        int j = i;
        if (!is_letter(c) && c != '\r' && c != '\n' && !is_num(c) && i + l0 < n) {
            uint32_t c2 = next_cp(s, n, i + l0, &l1);
            if (is_letter(c2)) j = i + l0;
        }
        int k = j;
        while (k < n) {
            uint32_t ck = next_cp(s, n, k, &l1);
            if (!is_letter(ck)) break;
            k += l1;
        }
        if (k > j) return k - i;
    }
    // 3. \p{N}
    if (is_num(c)) return l0;
    // 4. ' '?[^\s\p{L}\p{N}]+[\r\n]*
    {
        int j = i;
        if (c == ' ') j += 1;
        int k = j;
        while (k < n) {
            uint32_t ck = next_cp(s, n, k, &l1);
            if (is_space(ck) || is_letter(ck) || is_num(ck)) break;
            k += l1;
        }
        if (k > j) {
            while (k < n && (s[k] == '\r' || s[k] == '\n')) k++;
            return k - i;
        }
    }
    // whitespace run starting here
    int end = i, last_nl = -1;
    while (end < n) {
        uint32_t ce = next_cp(s, n, end, &l1);
        if (!is_space(ce)) break;
        if (ce == '\r' || ce == '\n') last_nl = end + l1;
        end += l1;
    }
    // 5. \s*[\r\n]+
    if (last_nl > i) return last_nl - i;
    // 6. \s+(?!\S): whole run at the end of the text, else all but its last character
    if (end > i) {
        if (end == n) return end - i;
        int k = i, prev = i;
        while (k < end) {
            prev = k;
            next_cp(s, n, k, &l1);
            k += l1;
        }
        if (prev > i) return prev - i;
        return end - i;   // 7. \s+ (a single whitespace character)
    }
    return l0;
}

// ---- merging one pre-token -------------------------------------------------------------------------------------
// As Hugging Face's BPE does it: the adjacent pair with the lowest merge rank is merged (of equal ones the leftmost),
// again and again, until no pair has a merge.

static int bpe(const Tokenizer* t, const uint8_t* s, int n, uint32_t* out, int max) {
    uint32_t buf[512];   // n <= 512: longer ones go to bpe_long
    int pair_rank[512];
    uint32_t pair_merged[512];
    for (int i = 0; i < n; i++) buf[i] = t->byte_id[s[i]];
    int len = n;
    for (int i = 0; i + 1 < len; i++) {
        pair_rank[i] = find_merge(t, buf[i], buf[i + 1], &pair_merged[i]);
    }
    for (;;) {
        int best = -1, best_i = -1;
        uint32_t best_id = 0;
        for (int i = 0; i + 1 < len; i++) {
            int r = pair_rank[i];
            if (r >= 0 && (best < 0 || r < best)) {
                best = r;
                best_i = i;
                best_id = pair_merged[i];
            }
        }
        if (best < 0) break;
        buf[best_i] = best_id;
        memmove(buf + best_i + 1, buf + best_i + 2, (size_t)(len - best_i - 2) * sizeof(uint32_t));
        if (len - best_i - 2 > 0) {
            memmove(pair_rank + best_i, pair_rank + best_i + 1, (size_t)(len - best_i - 2) * sizeof(int));
            memmove(pair_merged + best_i, pair_merged + best_i + 1, (size_t)(len - best_i - 2) * sizeof(uint32_t));
        }
        len--;
        if (best_i > 0) {
            pair_rank[best_i - 1] = find_merge(t, buf[best_i - 1], buf[best_i], &pair_merged[best_i - 1]);
        }
        if (best_i + 1 < len) {
            pair_rank[best_i] = find_merge(t, buf[best_i], buf[best_i + 1], &pair_merged[best_i]);
        }
    }
    if (len > max) len = max;
    memcpy(out, buf, (size_t)len * sizeof(uint32_t));
    return len;
}

#define BPE_WINDOW 4096
#define BPE_MARGIN 512
#define BPE_DEAD 0xFFFFFFFFu

typedef struct {
    uint32_t id;
    int32_t next;
    int32_t prev;
} BpeNode;

typedef struct {
    uint32_t rank;
    int32_t pos;
} BpePair;

static int pair_before(BpePair a, BpePair b) {
    return a.rank < b.rank || (a.rank == b.rank && a.pos < b.pos);
}

static void heap_push(BpePair* h, int* n, BpePair v) {
    int i = (*n)++;
    while (i > 0 && pair_before(v, h[(i - 1) / 2])) {
        h[i] = h[(i - 1) / 2];
        i = (i - 1) / 2;
    }
    h[i] = v;
}

static BpePair heap_pop(BpePair* h, int* n) {
    BpePair top = h[0], v = h[--*n];
    int i = 0;
    for (;;) {
        int c = 2 * i + 1;
        if (c >= *n) break;
        if (c + 1 < *n && pair_before(h[c + 1], h[c])) c++;
        if (!pair_before(h[c], v)) break;
        h[i] = h[c];
        i = c;
    }
    h[i] = v;
    return top;
}

static void push_pair(const Tokenizer* t, const BpeNode* nodes, BpePair* h, int* hn, int p) {
    uint32_t m;
    int r = find_merge(t, nodes[p].id, nodes[nodes[p].next].id, &m);
    if (r >= 0) heap_push(h, hn, (BpePair){(uint32_t)r, p});
}

static int bpe_heap(const Tokenizer* t, void* mem, int win, const uint8_t* s, int n, uint32_t* ids) {
    BpeNode* nodes = (BpeNode*)mem;
    BpePair* heap = (BpePair*)((uint32_t*)mem + 4 * win);
    int hn = 0;
    for (int i = 0; i < n; i++) {
        nodes[i].id = t->byte_id[s[i]];
        nodes[i].next = i + 1 < n ? i + 1 : -1;
        nodes[i].prev = i - 1;
    }
    for (int i = 0; i + 1 < n; i++) push_pair(t, nodes, heap, &hn, i);
    while (hn) {
        BpePair top = heap_pop(heap, &hn);
        int p = top.pos, q = nodes[p].next;
        uint32_t m;
        if (nodes[p].id == BPE_DEAD || q < 0 || find_merge(t, nodes[p].id, nodes[q].id, &m) != (int)top.rank) continue;
        nodes[p].id = m;
        nodes[q].id = BPE_DEAD;
        nodes[p].next = nodes[q].next;
        if (nodes[p].next >= 0) nodes[nodes[p].next].prev = p;
        if (nodes[p].prev >= 0) push_pair(t, nodes, heap, &hn, nodes[p].prev);
        if (nodes[p].next >= 0) push_pair(t, nodes, heap, &hn, p);
    }
    int k = 0;
    for (int p = 0; p >= 0; p = nodes[p].next) ids[k++] = nodes[p].id;
    return k;
}

static int pair_kept(const Tokenizer* t, uint32_t a, uint32_t b) {
    uint8_t s[512];
    uint32_t ids[3];
    if (!t->raw || !t->raw_len || a >= t->n_vocab || b >= t->n_vocab) return 1;
    int la = t->raw_len[a], lb = t->raw_len[b];
    if (la + lb > 512) return 1;
    memcpy(s, t->raw[a], (size_t)la);
    memcpy(s + la, t->raw[b], (size_t)lb);
    return bpe(t, s, la + lb, ids, 3) == 2 && ids[0] == a && ids[1] == b;
}

static int bpe_long(const Tokenizer* t, const uint8_t* s, int n, uint32_t* out, int max) {
    if (max <= 0) return 0;
    int win = n < BPE_WINDOW ? n : BPE_WINDOW;
    void* mem = malloc((size_t)win * 40);
    if (!mem && n > max) {
        // Under OOM when n > max, saturate explicit budget without emitting alternate window BPE.
        for (int i = 0; i < max; i++) out[i] = t->byte_id[s[i]];
        return max;
    }
    uint32_t small[512];
    int margin = BPE_MARGIN;
    uint32_t* ids = mem ? (uint32_t*)mem + 3 * win : small;
    if (!mem) win = 512, margin = 256;
    int count = 0, at = 0, backed = 0;
    while (at < n && count < max) {
        int len = n - at < win ? n - at : win;
        int k = mem ? bpe_heap(t, mem, win, s + at, len, ids) : bpe(t, s + at, len, ids, len);
        if (count > 0 && t->raw && t->raw_len && !pair_kept(t, out[count - 1], ids[0]) &&
            backed + t->raw_len[out[count - 1]] < (win - margin) / 2) {
            count--;
            at -= t->raw_len[out[count]];
            backed += t->raw_len[out[count]];
            continue;
        }
        int keep = 0, end = 0;
        while (keep < k && keep < max - count &&
               (at + len == n || keep == 0 || !t->raw_len || end + t->raw_len[ids[keep]] <= len - margin)) {
            if (t->raw_len && ids[keep] < t->n_vocab) {
                end += t->raw_len[ids[keep]];
            } else {
                // Synthetic test fixtures without raw/raw_len map each merged token back linearly.
                end += (len / (k > 0 ? k : 1));
            }
            keep++;
        }
        if (end == 0 && at + len == n) end = len;
        if (end <= 0) break;
        memcpy(out + count, ids, (size_t)keep * sizeof(uint32_t));
        count += keep;
        at += end;
        backed = 0;
    }
    free(mem);
    return count;
}

int tok_encode(const Tokenizer* t, const char* utf8, uint32_t* out, int max) {
    const uint8_t* s = (const uint8_t*)utf8;
    int n = (int)strlen(utf8), i = 0, count = 0;
    while (i < n && count < max) {
        int l = pretoken(s, n, i);
        count += l <= 512 ? bpe(t, s + i, l, out + count, max - count)
                          : bpe_long(t, s + i, l, out + count, max - count);
        i += l;
    }
    return count;
}

int tok_piece(const Tokenizer* t, uint32_t id, const uint8_t** bytes) {
    if (id >= t->n_vocab || t->special[id]) return 0;
    *bytes = t->raw[id];
    return t->raw_len[id];
}
