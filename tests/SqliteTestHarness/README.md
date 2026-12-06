# SQLite Amalgamation Test & Benchmark Harness

This harness verifies that **EzCompiler (`ezc`)** cleanly compiles the official **SQLite C amalgamation** (`sqlite3.c`, 271K+ LOC), checks deterministic bit-for-bit object output across parallel worker counts (`-j 1..N`), links and executes a standalone C verification & runtime benchmark driver (`sqlite_harness_driver.c`), and optionally compares compile time, runtime, and object/section sizes against a reference compiler (`gcc` or `clang`).

## Prerequisites

1. Build `ezc` (Release or RelWithDebInfo recommended).
2. Download and extract the official SQLite amalgamation (`sqlite3.c` and `sqlite3.h`) from `https://www.sqlite.org/download.html`, e.g. into `build/sqlite/sqlite-amalgamation-<version>/` (auto-discovered) or pass `--sqlite-dir <path>`.

## Direct CLI Usage

### Linux / WSL
```bash
python3 tests/SqliteTestHarness/sqlite_harness.py \
    --ezc-bin build/linux-debug/bin/ezc \
    --opts O0,O1,O2 \
    --jobs 1,2,4,8 \
    --verify-determinism \
    --link-and-run \
    --compare \
    --json-out build/sqlite/harness_report_wsl.json
```

### Windows (PowerShell)
```powershell
python tests\SqliteTestHarness\sqlite_harness.py `
    --ezc-bin build\win-relwithdebinfo\bin\ezc.exe `
    --opts O0,O1,O2 `
    --jobs 1,2,4,8 `
    --verify-determinism `
    --compare `
    --json-out build\sqlite\harness_report_win.json
```

## CMake / CTest Integration

- `cmake --build <build-dir> --target sqlite-test-harness` — compiles SQLite at `-O0`, `-O1`, `-O2`, checks `-j 1` vs `-j 4` determinism, and links/runs `sqlite_harness_driver.c`.
- `cmake --build <build-dir> --target sqlite-benchmark` — runs the full `-O0/-O1/-O2` × `-j 1,2,4,8` comparison against the configured C compiler and writes `sqlite_harness_report.json`.
- Pass `-DSQLITE_AMALGAMATION_DIR=/path/to/sqlite-amalgamation` during CMake configure (or place `sqlite-amalgamation-*` under `build/sqlite/`) to automatically register `SqliteAmalgamation_EzCompiler` and `SqliteAmalgamation_EzProtector` with `ctest`.
- Pass `--protect-profiles light,balanced` to `sqlite_harness.py` to compile and verify SQLite with **EzProtector** (`ezc --ezprot-profile ...`).

## What `sqlite_harness_driver.c` Verifies

1. Version and source metadata (`sqlite3_libversion`, `sqlite3_libversion_number`, `sqlite3_sourceid`).
2. Case-insensitive string comparisons (`sqlite3_stricmp`, `sqlite3_strnicmp`, including `NULL` edge cases).
3. `GLOB` pattern matching (`sqlite3_strglob` with `*`, `?`, `[0-9]`, and negative matches).
4. `LIKE` pattern matching (`sqlite3_strlike` with `%`, `_`, custom escape character, and negative matches).
5. SQL keyword table integrity and binary search (`sqlite3_keyword_count`, `sqlite3_keyword_check`, `sqlite3_keyword_name`).
6. End-to-end SQL execution (`run_sql_e2e_checks`) on `:memory:`:
   - `sqlite3_initialize()`, `sqlite3_mprintf()`
   - DDL (`CREATE TABLE`, `CREATE INDEX`)
   - Prepared statements (`sqlite3_prepare_v2`, `sqlite3_bind_*`, `sqlite3_changes`, `sqlite3_last_insert_rowid`)
   - Row, column metadata (`sqlite3_column_count`, `sqlite3_column_name`), and column types (`SQLITE_INTEGER`, `SQLITE_TEXT`, `SQLITE_FLOAT`, `SQLITE_BLOB`, `SQLITE_NULL`)
   - `UPDATE` and `DELETE`
   - `INNER JOIN`, `GROUP BY`, `HAVING`, and aggregates (`COUNT`, `SUM`, `MIN`, `MAX`)
   - Transactions (`BEGIN` / `ROLLBACK` / `COMMIT`)
7. Deterministic timed microbenchmark with exact checksum validation.
