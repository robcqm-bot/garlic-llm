// Regresion del fallback OOM de bpe(): con malloc fallando, el buffer debe volver a la pila
// (el parche original dejaba buf=NULL y desreferenciaba). Debe devolver 512 ids sin crash.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_malloc = 1;
static void* test_malloc(size_t n) {
    (void)n;
    return fail_malloc ? NULL : malloc(n);
}
#define malloc test_malloc
#include "tokenizer.under_test.c"
#undef malloc

int main(void) {
    Tokenizer t;
    memset(&t, 0, sizeof(t));
    uint32_t byte_id[256];
    for (int i = 0; i < 256; i++) byte_id[i] = (uint32_t)i;
    static uint64_t keys[8];
    static uint32_t rank[8], merged[8];
    t.n_vocab = 256;
    t.n_merges = 0;
    t.byte_id = byte_id;
    t.keys = keys;
    t.mask = 7;
    t.rank = rank;
    t.merged = merged;
    char text[601];
    memset(text, 'a', 600);
    text[600] = 0;
    uint32_t out[2048];
    int ids = tok_encode(&t, text, out, (int)(sizeof(out) / sizeof(out[0])));
    printf("malloc-failing: ids=%d (debe ser 512, sin crash)\n", ids);
    return ids == 512 ? 0 : 1;
}
