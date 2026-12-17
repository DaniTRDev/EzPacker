#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "sqlite3.h"

#ifdef SQLITE_OS_OTHER
static int mem_open(sqlite3_vfs *vfs, const char *name, sqlite3_file *file, int flags, int *out_flags)
{
    (void)vfs; (void)name; (void)file; (void)flags; (void)out_flags;
    return SQLITE_CANTOPEN;
}
static int mem_access(sqlite3_vfs *vfs, const char *name, int flags, int *res)
{
    (void)vfs; (void)name; (void)flags;
    *res = 0;
    return SQLITE_OK;
}
static int mem_fullpathname(sqlite3_vfs *vfs, const char *name, int nOut, char *zOut)
{
    (void)vfs;
    strncpy(zOut, name, (size_t)(nOut - 1));
    zOut[nOut - 1] = '\0';
    return SQLITE_OK;
}
static int mem_randomness(sqlite3_vfs *vfs, int nByte, char *zOut)
{
    (void)vfs;
    for (int i = 0; i < nByte; ++i)
        zOut[i] = (char)(i * 31 + 7);
    return nByte;
}
static int mem_sleep(sqlite3_vfs *vfs, int microseconds)
{
    (void)vfs; (void)microseconds;
    return 0;
}
static int mem_current_time(sqlite3_vfs *vfs, double *prNow)
{
    (void)vfs;
    *prNow = 2460000.0;
    return SQLITE_OK;
}

static sqlite3_vfs dummy_vfs = {
    1,
    sizeof(sqlite3_file),
    260,
    NULL,
    "dummy",
    NULL,
    mem_open,
    NULL,
    mem_access,
    mem_fullpathname,
    NULL, NULL, NULL, NULL,
    mem_randomness,
    mem_sleep,
    mem_current_time,
    NULL
};

int sqlite3_os_init(void)
{
    return sqlite3_vfs_register(&dummy_vfs, 1);
}
int sqlite3_os_end(void)
{
    return SQLITE_OK;
}
#endif

static double now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return (double)cnt.QuadPart * 1000.0 / (double)freq.QuadPart;
#else
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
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

static int fail_db(sqlite3 *db, const char *test_name, const char *detail)
{
    fprintf(stderr, "[FAIL] %s: %s (sqlite: %s)\n",
            test_name, detail, db ? sqlite3_errmsg(db) : "no db");
    if (db)
        sqlite3_close(db);
    return 1;
}

static int run_sql_e2e_checks(void)
{
    if (sqlite3_initialize() != SQLITE_OK)
        return fail("sqlite3_initialize", "failed");

    /* 1. sqlite3_mprintf formatting */
    char *s_int = sqlite3_mprintf("a %d b", 42);
    char *s_str = sqlite3_mprintf("a %s b", "world");
    char *s_pct = sqlite3_mprintf("a %% b");
    if (!s_int || strcmp(s_int, "a 42 b") != 0 ||
        !s_str || strcmp(s_str, "a world b") != 0 ||
        !s_pct || strcmp(s_pct, "a % b") != 0)
    {
        sqlite3_free(s_int);
        sqlite3_free(s_str);
        sqlite3_free(s_pct);
        return fail("mprintf", "unexpected formatted output");
    }
    sqlite3_free(s_int);
    sqlite3_free(s_str);
    sqlite3_free(s_pct);

    sqlite3 *db = NULL;
    if (sqlite3_open(":memory:", &db) != SQLITE_OK || !db)
        return fail_db(db, "sqlite3_open", "cannot open :memory:");

    /* 2. DDL & Schema */
    const char *ddl =
        "CREATE TABLE items ("
        "  id INTEGER PRIMARY KEY,"
        "  name TEXT NOT NULL,"
        "  category TEXT,"
        "  price INTEGER,"
        "  weight REAL,"
        "  tag BLOB,"
        "  note TEXT"
        ");"
        "CREATE TABLE orders ("
        "  order_id INTEGER PRIMARY KEY,"
        "  item_id INTEGER,"
        "  qty INTEGER"
        ");"
        "CREATE INDEX idx_items_cat ON items(category);";

    char *err_msg = NULL;
    if (sqlite3_exec(db, ddl, NULL, NULL, &err_msg) != SQLITE_OK)
    {
        fprintf(stderr, "[FAIL] ddl: %s\n", err_msg ? err_msg : "(null)");
        sqlite3_free(err_msg);
        sqlite3_close(db);
        return 1;
    }

    /* 3. Prepared statements & parameter binding */
    const char *ins_sql =
        "INSERT INTO items (name, category, price, weight, tag, note) VALUES (?, ?, ?, ?, ?, ?);";
    sqlite3_stmt *ins = NULL;
    if (sqlite3_prepare_v2(db, ins_sql, -1, &ins, NULL) != SQLITE_OK)
        return fail_db(db, "prepare_insert", "failed");

    struct ItemRow {
        const char *name;
        const char *category;
        int price;
        double weight;
        const unsigned char tag[3];
        const char *note;
    } seed_items[] = {
        { "Apple",  "fruit", 100, 0.25, { 0x41, 0x50, 0x01 }, "fresh" },
        { "Banana", "fruit", 250, 0.50, { 0x42, 0x4E, 0x02 }, NULL },
        { "Carrot", "veg",   150, 0.30, { 0x43, 0x52, 0x03 }, "organic" },
        { "Dates",  "fruit", 500, 0.75, { 0x44, 0x54, 0x04 }, "dried" }
    };

    for (int i = 0; i < 4; ++i)
    {
        sqlite3_reset(ins);
        sqlite3_clear_bindings(ins);
        sqlite3_bind_text(ins, 1, seed_items[i].name, -1, SQLITE_STATIC);
        sqlite3_bind_text(ins, 2, seed_items[i].category, -1, SQLITE_STATIC);
        sqlite3_bind_int(ins, 3, seed_items[i].price);
        sqlite3_bind_double(ins, 4, seed_items[i].weight);
        sqlite3_bind_blob(ins, 5, seed_items[i].tag, 3, SQLITE_STATIC);
        if (seed_items[i].note)
            sqlite3_bind_text(ins, 6, seed_items[i].note, -1, SQLITE_STATIC);
        else
            sqlite3_bind_null(ins, 6);

        if (sqlite3_step(ins) != SQLITE_DONE)
        {
            sqlite3_finalize(ins);
            return fail_db(db, "step_insert", "expected SQLITE_DONE");
        }
        if (sqlite3_changes(db) != 1 || sqlite3_last_insert_rowid(db) != (sqlite3_int64)(i + 1))
        {
            sqlite3_finalize(ins);
            return fail_db(db, "insert_meta", "unexpected changes or last_insert_rowid");
        }
    }
    sqlite3_finalize(ins);

    /* 4. Row, column metadata, and type verification */
    const char *sel_sql =
        "SELECT id, name, price, weight, tag, note FROM items WHERE price >= 150 ORDER BY price ASC;";
    sqlite3_stmt *sel = NULL;
    if (sqlite3_prepare_v2(db, sel_sql, -1, &sel, NULL) != SQLITE_OK)
        return fail_db(db, "prepare_select", "failed");

    if (sqlite3_column_count(sel) != 6)
    {
        sqlite3_finalize(sel);
        return fail_db(db, "column_count", "expected 6 columns");
    }

    const char *expected_cols[] = { "id", "name", "price", "weight", "tag", "note" };
    for (int c = 0; c < 6; ++c)
    {
        const char *cname = sqlite3_column_name(sel, c);
        if (!cname || strcmp(cname, expected_cols[c]) != 0)
        {
            sqlite3_finalize(sel);
            return fail_db(db, "column_name", "column name mismatch");
        }
    }

    const char *exp_names[] = { "Carrot", "Banana", "Dates" };
    int exp_prices[] = { 150, 250, 500 };
    double exp_weights[] = { 0.30, 0.50, 0.75 };
    const unsigned char exp_tags[][3] = {
        { 0x43, 0x52, 0x03 },
        { 0x42, 0x4E, 0x02 },
        { 0x44, 0x54, 0x04 }
    };
    const char *exp_notes[] = { "organic", NULL, "dried" };

    int row_idx = 0;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(sel)) == SQLITE_ROW)
    {
        if (row_idx >= 3)
        {
            sqlite3_finalize(sel);
            return fail_db(db, "row_count", "too many rows returned");
        }

        if (sqlite3_column_type(sel, 0) != SQLITE_INTEGER ||
            sqlite3_column_type(sel, 1) != SQLITE_TEXT ||
            sqlite3_column_type(sel, 2) != SQLITE_INTEGER ||
            sqlite3_column_type(sel, 3) != SQLITE_FLOAT ||
            sqlite3_column_type(sel, 4) != SQLITE_BLOB)
        {
            sqlite3_finalize(sel);
            return fail_db(db, "column_type", "unexpected column type");
        }

        int expected_note_type = exp_notes[row_idx] ? SQLITE_TEXT : SQLITE_NULL;
        if (sqlite3_column_type(sel, 5) != expected_note_type)
        {
            sqlite3_finalize(sel);
            return fail_db(db, "column_type_note", "unexpected note column type");
        }

        const char *name = (const char *)sqlite3_column_text(sel, 1);
        int price = sqlite3_column_int(sel, 2);
        double weight = sqlite3_column_double(sel, 3);
        const unsigned char *blob = (const unsigned char *)sqlite3_column_blob(sel, 4);
        int blob_len = sqlite3_column_bytes(sel, 4);
        const char *note = (const char *)sqlite3_column_text(sel, 5);

        if (!name || strcmp(name, exp_names[row_idx]) != 0 ||
            price != exp_prices[row_idx] ||
            fabs(weight - exp_weights[row_idx]) > 1e-6 ||
            blob_len != 3 || !blob || memcmp(blob, exp_tags[row_idx], 3) != 0)
        {
            sqlite3_finalize(sel);
            return fail_db(db, "row_values", "row value mismatch");
        }

        if (exp_notes[row_idx])
        {
            if (!note || strcmp(note, exp_notes[row_idx]) != 0)
            {
                sqlite3_finalize(sel);
                return fail_db(db, "note_value", "note text mismatch");
            }
        }
        else if (note != NULL)
        {
            sqlite3_finalize(sel);
            return fail_db(db, "note_null", "expected NULL note");
        }

        row_idx++;
    }
    sqlite3_finalize(sel);
    if (rc != SQLITE_DONE || row_idx != 3)
        return fail_db(db, "select_done", "unexpected row count or step status");

    /* 5. UPDATE & DELETE */
    if (sqlite3_exec(db, "UPDATE items SET price = 300 WHERE name = 'Banana';", NULL, NULL, &err_msg) != SQLITE_OK)
    {
        sqlite3_free(err_msg);
        return fail_db(db, "update", "UPDATE failed");
    }
    if (sqlite3_changes(db) != 1)
        return fail_db(db, "update_changes", "expected 1 updated row");

    if (sqlite3_exec(db, "DELETE FROM items WHERE name = 'Apple';", NULL, NULL, &err_msg) != SQLITE_OK)
    {
        sqlite3_free(err_msg);
        return fail_db(db, "delete", "DELETE failed");
    }
    if (sqlite3_changes(db) != 1)
        return fail_db(db, "delete_changes", "expected 1 deleted row");

    /* 6. JOIN, GROUP BY, HAVING, and Aggregates */
    const char *orders_sql =
        "INSERT INTO orders (item_id, qty) VALUES (2, 2), (2, 1), (3, 4), (4, 1);";
    if (sqlite3_exec(db, orders_sql, NULL, NULL, &err_msg) != SQLITE_OK)
    {
        sqlite3_free(err_msg);
        return fail_db(db, "insert_orders", "failed");
    }

    const char *agg_sql =
        "SELECT i.category, COUNT(*), SUM(o.qty * i.price), MIN(i.price), MAX(i.price) "
        "FROM orders o INNER JOIN items i ON o.item_id = i.id "
        "GROUP BY i.category HAVING SUM(o.qty * i.price) >= 600 ORDER BY i.category ASC;";
    sqlite3_stmt *agg = NULL;
    if (sqlite3_prepare_v2(db, agg_sql, -1, &agg, NULL) != SQLITE_OK)
        return fail_db(db, "prepare_agg", "failed");

    /* Expected: ('fruit', 3, 2*300 + 1*300 + 1*500 = 1400, 300, 500), ('veg', 1, 4*150 = 600, 150, 150) */
    const char *exp_cats[] = { "fruit", "veg" };
    int exp_cnts[] = { 3, 1 };
    sqlite3_int64 exp_sums[] = { 1400, 600 };
    int exp_mins[] = { 300, 150 };
    int exp_maxs[] = { 500, 150 };

    int agg_idx = 0;
    while ((rc = sqlite3_step(agg)) == SQLITE_ROW)
    {
        if (agg_idx >= 2)
        {
            sqlite3_finalize(agg);
            return fail_db(db, "agg_rows", "too many aggregate rows");
        }
        const char *cat = (const char *)sqlite3_column_text(agg, 0);
        int cnt = sqlite3_column_int(agg, 1);
        sqlite3_int64 sum = sqlite3_column_int64(agg, 2);
        int mn = sqlite3_column_int(agg, 3);
        int mx = sqlite3_column_int(agg, 4);
        if (!cat || strcmp(cat, exp_cats[agg_idx]) != 0 ||
            cnt != exp_cnts[agg_idx] || sum != exp_sums[agg_idx] ||
            mn != exp_mins[agg_idx] || mx != exp_maxs[agg_idx])
        {
            sqlite3_finalize(agg);
            return fail_db(db, "agg_values", "aggregate value mismatch");
        }
        agg_idx++;
    }
    sqlite3_finalize(agg);
    if (rc != SQLITE_DONE || agg_idx != 2)
        return fail_db(db, "agg_done", "unexpected aggregate row count");

    /* 7. Transactions: ROLLBACK and COMMIT */
    if (sqlite3_exec(db, "BEGIN; INSERT INTO items (name, category, price) VALUES ('Temp', 'veg', 99); ROLLBACK;", NULL, NULL, &err_msg) != SQLITE_OK)
    {
        sqlite3_free(err_msg);
        return fail_db(db, "tx_rollback", "rollback sequence failed");
    }
    if (sqlite3_exec(db, "BEGIN; INSERT INTO items (name, category, price) VALUES ('Fig', 'fruit', 400); COMMIT;", NULL, NULL, &err_msg) != SQLITE_OK)
    {
        sqlite3_free(err_msg);
        return fail_db(db, "tx_commit", "commit sequence failed");
    }

    sqlite3_stmt *cnt_stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM items;", -1, &cnt_stmt, NULL) != SQLITE_OK)
        return fail_db(db, "prepare_count", "failed");
    if (sqlite3_step(cnt_stmt) != SQLITE_ROW || sqlite3_column_int(cnt_stmt, 0) != 4)
    {
        sqlite3_finalize(cnt_stmt);
        return fail_db(db, "tx_count", "expected 4 items after rollback + commit");
    }
    sqlite3_finalize(cnt_stmt);

    sqlite3_close(db);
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

    if (run_sql_e2e_checks() != 0)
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
