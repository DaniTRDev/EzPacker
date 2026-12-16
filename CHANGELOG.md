# Changelog

All notable changes to **EzPacker** are documented in this file.

## `1.0.0-rc.1` (Unreleased -> `1.0.0` Candidate)

### Compiler & Frontend
- Replaced `chibicc` with in-process EDG C/C++ frontend (`EdgWrapper`, `EdgTypeMapper`, `EdgFrontendAdapter`, `EdgFunctionLowerer`).
- Production-ready ISO C11 support (freestanding + hosted `EzMusl`), including GNU statement expressions, VLAs/`__builtin_alloca` (`DALLOC`), sparse `ck_init_repeat` initializers, local-pointer aggregate initializers, small & large (`__sret`) struct returns, and full `MirDebugMetadata` emission.
- Experimental C++20 support (POD `class`, `namespace`, `constexpr`, references, default arguments, `extern "C"`).

### Middle-End, DSL & Targets
- Added DSL-generated `IMirTargetTransformInfo` wired from `.tdf` + `.lad` via `TargetTransformInfoAdapter`, removing 15 middle-end architecture quirks (`CheckTargetAbstractionLint.cmake`: 0 violations).
- Added Wave 1 compile-time & runtime optimizations (`MirBlockLayoutPass`, target peephole, LICM pure hoisting + cheap immediate pruning, tuned `-O2` inliner budgets, LPT `-j N` deterministic parallel pipeline).
- Benchmarks (`bench_workload.c`, Windows x86_64): `ezc -O2` ME+BE compile **24.0% faster than GCC** (38.0 ms vs 50.0 ms), `.text` 1.39 KB (372 instrs vs GCC 362), hot run 12.75 ms, bit-for-bit identical across `-j1/-j2/-j4/-j8`.
- Backends: `x86_64` (Win64 COFF + SysV ELF64, SSE/AVX) and `riscv64` (RV64GCV + Bitmanip + RVV 1.0, ELF64).

### Protection, Runtime, Packaging & CI
- Integrated `EzProtector` (`--ezprot-profile none|light|balanced|maximum`): non-linear MBA, hardened CFF, bi-opaque predicates, SVP anti-DSE, tiered Fast/Hardened/Ultra VM, integrity guard networks, and Windows/Linux hardening. Verified on 250k+ LOC SQLite 3.54 amalgamation (`sqlite3.c`).
- Added dual-OS GitHub Actions CI (`linux-x86_64` with QEMU RISC-V + `gdb`/`llvm`, `windows-x86_64` MSYS2 UCRT64), `install()` + `CPack` portable release archives, and `v*` tag release workflow.
- Added RISC-V ELF/QEMU E2E targets, `EzProtector` 4-profile E2E matrix, and real-debugger `-g` smoke tests (`readelf`/`objdump`/`llvm-dwarfdump`/`gdb`).
- Rewrote external documentation across root `README.md` and all 14 subproject READMEs, and added tracked project skills (`.agents/skills/git-flow`, `.agents/skills/edit-rules`).
