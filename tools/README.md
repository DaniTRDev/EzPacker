# EzPacker Tools

**Version:** `1.0.0-rc.1`

Standalone developer utilities and benchmark harnesses.

## `ezc_bench/`
Automated compile-time, link-time, pass-profiling, code-size, and execution-time benchmark harness comparing `ezc` against reference compilers (`gcc`, `clang`).

- `ezc_bench.py` — Runs configurable matrix over `--opts` (`O0,O1,O2`), `--jobs` (`1,2,4,8`), `--hot-compile-runs`, `--hot-exec-runs`, and prints per-pass timings + emitted instruction breakdowns.
- `bench_workload.c` — Self-verifying C11 benchmark workload (`shell_sort`, `bench_matmul`, `bench_sieve`).

### Usage
```bash
python tools/ezc_bench/ezc_bench.py \
  --ezc-bin build/bin/ezc.exe \
  --compare --gcc-bin C:/msys64/ucrt64/bin/gcc.exe \
  --opts O0,O1,O2 --jobs 1,2,4,8 \
  --hot-compile-runs 3 --hot-exec-runs 5
```

See [tests/README.md](../tests/README.md) for the latest recorded results.
