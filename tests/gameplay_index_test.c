/* tests/gameplay_index_test.c - Host tests for P3-02 gate-guarded gameplay index. */
#include <stdio.h>
#include <string.h>

#include "gameplay_index.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static GameplayIndex g_idx;
static GidxEntry g_hits[8];

static void test_d_gate_offline_and_isolation(void)
{
    GidxQuery q;
    uint64_t id1 = 0u, id2 = 0u, id3 = 0u;
    size_t n = 0u;
    int s;

    for (s = 0; s >= -7; s--) {
        CHECK(strcmp(gidx_status_str(s), "unknown-status") != 0);
    }
    CHECK(strcmp(gidx_status_str(-99), "unknown-status") == 0);

    /* Fail-closed Experimento D gate until capture route is verified */
    CHECK(gidx_init(&g_idx, 0) == GIDX_OK);
    CHECK(gidx_ingest_live_capture(&g_idx, "alice", "CUSA0001", "boss", "defeated boss", 100u, 1, &id1) == GIDX_ERR_CAPTURE_GATE);
    CHECK(id1 == 0u && g_idx.count == 0u);

    /* Offline metadata works without hardware capture */
    CHECK(gidx_record_offline(&g_idx, "alice", "CUSA0001", "boss", "Defeated Valkyrie", 100u, 1, &id1) == GIDX_OK);
    CHECK(gidx_record_offline(&g_idx, "alice", "CUSA0001", "loot", "Found Axe", 150u, 0, &id2) == GIDX_OK);
    CHECK(gidx_record_offline(&g_idx, "bob", "CUSA0002", "boss", "Bob Private Secret", 160u, 1, &id3) == GIDX_OK);
    CHECK(gidx_record_offline(&g_idx, "alice", "CUSA0001", "boss", "backwards clock", 120u, 0, NULL) == GIDX_ERR_CLOCK);

    /* Query isolates private entries and orders newest first */
    memset(&q, 0, sizeof(q));
    q.principal = "alice";
    q.include_shared = 1;
    q.max_hits = 8u;
    CHECK(gidx_query(&g_idx, &q, g_hits, &n) == GIDX_OK);
    CHECK(n == 2u && g_hits[0].id == id2 && g_hits[1].id == id1);

    /* Bob cannot see Alice's private entry, can see Alice's shared entry if include_shared */
    q.principal = "bob";
    q.opt_text = "valkyrie";
    CHECK(gidx_query(&g_idx, &q, g_hits, &n) == GIDX_OK && n == 0u);
    q.opt_text = "axe";
    CHECK(gidx_query(&g_idx, &q, g_hits, &n) == GIDX_OK && n == 1u && g_hits[0].id == id2);

    /* Unlock Experimento D gate -> live capture succeeds */
    CHECK(gidx_set_capture_verified(&g_idx, 1) == GIDX_OK);
    CHECK(gidx_ingest_live_capture(&g_idx, "alice", "CUSA0001", "combo", "Parry combo", 200u, 0, &id3) == GIDX_OK);
    CHECK(id3 > 0u);

    /* Cross-principal delete rejected; owner delete zeroes slot */
    CHECK(gidx_delete(&g_idx, "bob", id1) == GIDX_ERR_AUTH);
    CHECK(gidx_delete(&g_idx, "alice", id1) == GIDX_OK);
    CHECK(gidx_delete(&g_idx, "alice", id1) == GIDX_ERR_NOT_FOUND);
}

int main(void)
{
    test_d_gate_offline_and_isolation();
    printf("gameplay_index_test: %d checks, %d failed\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
