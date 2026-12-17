# `ezc_bench` — Compiler & Runtime Benchmark Utility

`ezc_bench.py` compiles and executes a C program across optimization levels (`-O0`, `-O1`, `-O2`, etc.) and **EzProtector** profiles (`none`, `light`, `balanced`, `maximum`), measuring:
- **Cold + Hot compilation time**
- **Longest compiler pass** (via `ezc --time-passes`)
- **Cold + Hot execution time**
- **Reference compiler comparison** against **GCC** and/or **LLVM (Clang)** (`--compare`)

## Usage

```powershell
python tools/ezc_bench/ezc_bench.py `
    --opts O0,O1,O2 `
    --protect-profiles none,light `
    --compare `
    --hot-compile-runs 3 `
    --hot-exec-runs 5 `
    --json-out build/ezc_bench/report.json
```

### Reference Compiler Behavior (`--compare`)
- If both `gcc` and `clang` are installed, both are benchmarked.
- If only one is installed, the installed compiler is benchmarked and the missing one is omitted.
- If **neither** `gcc` nor `clang` is found, `ezc_bench.py` exits with an error.
