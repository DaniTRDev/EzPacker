# EzPacker Developer Tools (`tools/`)

**Version:** `1.0.0-rc.1`

Standalone developer benchmarking and profiling utilities for `EzPacker`.

---

## `tools/ezc_bench/` — Compiler & Runtime Benchmark Harness

`ezc_bench` measures compile-time phase splits, link latency, binary `.text` density, instruction-mix histograms, multi-thread determinism, and runtime execution speed across `ezc`, `gcc`, and `clang`.

### Files
- **`ezc_bench.py`:** Automated Python runner evaluating an `(optLevel × jobs)` matrix (`--opts O0,O1,O2 --jobs 1,2,4,8`). Captures cold/hot compile and link timings, parses `ezc --time-passes` to rank slowest passes, reads PE/ELF64/COFF `.text` byte sizes directly, invokes `objdump` for instruction-count comparisons, and verifies identical checksum exit status on every run.
- **`bench_workload.c`:** Self-checking C11 benchmark combining four distinct compiler stress kernels into a single 64-bit verification checksum:
  1. `int_mix`: 64-bit FNV/xorshift bitwise & integer ALU chains.
  2. `shell_sort`: Branch- and memory-heavy sorting over 16,384 elements.
  3. `matmul`: Triple-nested 128×128 IEEE-754 `double` matrix multiplication (tests LICM, LoopRotate, IVSR, and FP register allocation).
  4. `sieve`: 200,000-element prime sieve (tests byte/array addressing modes).

### Usage
```bash
python tools/ezc_bench/ezc_bench.py \
  --ezc-bin build/bin/ezc.exe \
  --compare --gcc-bin C:/msys64/ucrt64/bin/gcc.exe \
  --opts O0,O1,O2 --jobs 1,2,4,8 \
  --hot-compile-runs 3 --hot-exec-runs 5
```

Recorded baseline tables live in **[`tests/README.md`](../tests/README.md)**.
