# EzPacker Tools

**Version:** `1.0.0-rc.1`

Standalone developer utilities and automated performance benchmark harnesses.

## Sub-Components

### `ezc_bench/` — Compiler & Runtime Benchmark Harness
- **Problem:** Optimizing compiler passes without controlled measurement easily causes silent regressions (e.g., `-O2` emitting larger/slower code than `-O1` due to over-inlining or LICM register pressure, or `-j4` losing determinism).
- **How it works:**
  - **`ezc_bench.py`**: Drives `ezc` (and optionally `gcc`/`clang` via `--compare`) across a matrix of optimization levels (`--opts O0,O1,O2`) and worker thread counts (`--jobs 1,2,4,8`). Runs warm-up + hot compile/link/execute loops (`--hot-compile-runs`, `--hot-exec-runs`), parses `ezc --time-passes` for per-pass millisecond breakdowns, inspects emitted `.obj`/`.o` `.text` size and instruction counts via `objdump`, and checks runtime output correctness on every run.
  - **`bench_workload.c`**: Self-verifying freestanding/hosted C11 workload combining branch-heavy sorting (`shell_sort`), floating-point nested loops (`bench_matmul`), and bit/array memory access (`bench_sieve`) with deterministic checksum validation.

### Usage
```bash
python tools/ezc_bench/ezc_bench.py \
  --ezc-bin build/bin/ezc.exe \
  --compare --gcc-bin C:/msys64/ucrt64/bin/gcc.exe \
  --opts O0,O1,O2 --jobs 1,2,4,8 \
  --hot-compile-runs 3 --hot-exec-runs 5
```

See [tests/README.md](../tests/README.md) for the latest recorded results.
