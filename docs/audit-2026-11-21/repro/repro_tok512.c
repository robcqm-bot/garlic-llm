// Repro: a pre-token longer than 512 bytes loses every byte past 512 before tokenization.
// Build (from this directory, with the real chat/ headers on -I and this dir on -I):
//   copy tokenizer.c.orig  -> tokenizer.under_test.c ; gcc ... repro_tok512.c -o repro_orig.exe
//   copy tokenizer.c.fixed -> tokenizer.under_test.c ; gcc ... repro_tok512.c -o repro_fixed.exe
// Exit 0 = no byte loss (expected after the fix); 1 = bytes lost (the defect).
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tokenizer.under_test.c"

int main(void) {
    Tokenizer t;
    memset(&t, 0, sizeof(t));
    uint32_t byte_id[256];
    for (int i = 0; i < 256; i++) byte_id[i] = (uint32_t)i;
    static uint64_t keys[8];       // empty merge table: one id per byte
    static uint32_t rank[8], merged[8];
    t.n_vocab = 256;
    t.n_merges = 0;
    t.byte_id = byte_id;
    t.keys = keys;
    t.mask = 7;
    t.rank = rank;
    t.merged = merged;

    // 600 letters with no spaces: one Qwen pre-token (the [^\r\n\p{L}\p{N}]?\p{L}+ branch).
    char text[601];
    memset(text, 'a', 600);
    text[600] = 0;
    uint32_t out[2048];
    int ids = tok_encode(&t, text, out, (int)(sizeof(out) / sizeof(out[0])));
    int lost = 600 - ids;   // with no merges, one id per encoded byte
    printf("bytes=600 ids=%d lost=%d\n", ids, lost);
    if (lost) {
        printf("FAIL: %d text bytes never reached the token stream\n", lost);
        return 1;
    }
    printf("PASS: every byte reached the token stream\n");
    return 0;
}
