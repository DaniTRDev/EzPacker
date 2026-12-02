#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sqlite3.h"

static double now_ms(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int fail(const char *test_name, const char *detail)
{
    fprintf(stderr, "[FAIL] %s: %s\n", test_name, detail);
    return 1;
}

static int run_correctness_checks(void)
{
    /* 1. Version & build metadata */
    const char *ver = sqlite3_libversion();
    int ver_num = sqlite3_libversion_number();
    const char *src_id = sqlite3_sourceid();
    if (!ver || ver[0] == '\0')
        return fail("libversion", "returned NULL/empty");
    if (ver_num < 3000000)
        return fail("libversion_number", "unexpected version number < 3.0.0");
    if (!src_id || src_id[0] == '\0')
        return fail("sourceid", "returned NULL/empty");

    /* 2. Case-insensitive string comparisons */
    if (sqlite3_stricmp("SELECT * FROM sqlite_master", "select * from SQLITE_MASTER") != 0)
        return fail("stricmp_eq", "expected 0 for case-insensitive match");
    if (sqlite3_stricmp("alpha", "BETA") >= 0)
        return fail("stricmp_lt", "expected < 0 for alpha vs BETA");
    if (sqlite3_stricmp("zeta", "ALPHA") <= 0)
        return fail("stricmp_gt", "expected > 0 for zeta vs ALPHA");
    if (sqlite3_stricmp(NULL, NULL) != 0)
        return fail("stricmp_null_null", "expected 0 for NULL vs NULL");
    if (sqlite3_stricmp(NULL, "a") >= 0)
        return fail("stricmp_null_lt", "expected < 0 for NULL vs non-NULL");
    if (sqlite3_stricmp("a", NULL) <= 0)
        return fail("stricmp_null_gt", "expected > 0 for non-NULL vs NULL");

    if (sqlite3_strnicmp("CREATE INDEX idx_a", "create index IDX_B", 16) != 0)
        return fail("strnicmp_eq", "expected 0 for matching 16-byte prefix");
    if (sqlite3_strnicmp("CREATE INDEX idx_a", "create index IDX_B", 18) >= 0)
        return fail("strnicmp_lt", "expected < 0 for differing 18th char");

    /* 3. GLOB pattern matching */
    if (sqlite3_strglob("sqlite_*_table_[0-9]*", "sqlite_master_table_42") != 0)
        return fail("strglob_match", "expected 0 for matching glob");
    if (sqlite3_strglob("sqlite_?_*", "sqlite_A_test") != 0)
        return fail("strglob_qmark", "expected 0 for ? wildcard match");
    if (sqlite3_strglob("sqlite_*_table_[0-9]*", "sqlite_master_index_42") == 0)
        return fail("strglob_nomatch", "expected non-zero for non-matching glob");

    /* 4. LIKE pattern matching */
    if (sqlite3_strlike("SELECT%FROM%WHERE%", "select id from items where grp=7", 0) != 0)
        return fail("strlike_match", "expected 0 for case-insensitive LIKE match");
    if (sqlite3_strlike("item_00_", "ITEM_007", 0) != 0)
        return fail("strlike_underscore", "expected 0 for _ wildcard match");
    if (sqlite3_strlike("foo\\%bar", "FOO%BAR", '\\') != 0)
        return fail("strlike_escape", "expected 0 for escaped % match");
    if (sqlite3_strlike("SELECT%ORDER%", "select id from items where grp=7", 0) == 0)
        return fail("strlike_nomatch", "expected non-zero for non-matching LIKE");

    /* 5. SQL keyword table & binary search */
    int kw_cnt = sqlite3_keyword_count();
    if (kw_cnt < 100)
        return fail("keyword_count", "expected at least 100 SQL keywords");
    if (sqlite3_keyword_check("SELECT", 6) == 0)
        return fail("keyword_check_SELECT", "SELECT must be recognized as a keyword");
    if (sqlite3_keyword_check("TRANSACTION", 11) == 0)
        return fail("keyword_check_TRANSACTION", "TRANSACTION must be recognized as a keyword");
    if (sqlite3_keyword_check("NOT_A_SQL_KEYWORD", 17) != 0)
        return fail("keyword_check_invalid", "non-keyword must return 0");

    const char *kw_name = NULL;
    int kw_len = 0;
    if (sqlite3_keyword_name(0, &kw_name, &kw_len) != SQLITE_OK || !kw_name || kw_len <= 0)
        return fail("keyword_name", "failed to fetch keyword 0");

    return 0;
}

int main(int argc, char **argv)
{
    int iters = 100000;
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (strcmp(argv[i], "--iters") == 0)
        {
            iters = atoi(argv[i + 1]);
            if (iters < 1)
                iters = 1;
        }
    }

    if (run_correctness_checks() != 0)
        return 1;

    volatile int64_t sink = 0;
    double t0 = now_ms();
    for (int i = 0; i < iters; ++i)
    {
        sink += sqlite3_stricmp("SELECT * FROM sqlite_master WHERE type='table'",
                                "select * from SQLITE_MASTER where TYPE='TABLE'");
        sink += sqlite3_strnicmp("CREATE INDEX idx_items_grp ON items(grp)",
                                 "create index IDX_ITEMS_GRP on ITEMS(GRP)",
                                 28);
        sink += sqlite3_strglob("sqlite_*_table_[0-9]*", "sqlite_master_table_42");
        sink += sqlite3_strlike("SELECT%FROM%WHERE%",
                                "select id, name from items where grp = 7",
                                0);
        sink += sqlite3_keyword_check("TRANSACTION", 11);
        sink += sqlite3_keyword_check("SELECT", 6);
    }
    double elapsed_ms = now_ms() - t0;

    if (sink != (int64_t)iters * 2)
    {
        fprintf(stderr,
                "[FAIL] benchmark checksum mismatch: expected=%lld got=%lld\n",
                (long long)iters * 2,
                (long long)sink);
        return 2;
    }

    printf("[PASS] SQLite %s (%d, kw=%d) | iters=%d | sink=%lld | time=%.2f ms\n",
           sqlite3_libversion(),
           sqlite3_libversion_number(),
           sqlite3_keyword_count(),
           iters,
           (long long)sink,
           elapsed_ms);
    return 0;
}
