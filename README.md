# EzPacker

[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.wikipedia.org/wiki/C%2B%2B20)
[![CMake](https://img.shields.io/badge/CMake-3.27%2B-064F8C.svg?logo=cmake)](https://cmake.org/)
[![License](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

**EzPacker** is a modular, high-performance compiler backend, Machine Intermediate Representation (MIR) framework, and binary code generation engine written in modern ISO C++20. It embeds Rui Ueyama's C11 reference C compiler (`chibicc`) as a modular, standalone in-process frontend, enabling direct compilation of freestanding C source files (`.c`, `.i`) alongside SSA-form intermediate representation (`.mir`). It bundles all 9 ISO C11 §4.p6 freestanding headers (`<stdint.h>`, `<stddef.h>`, `<stdbool.h>`, `<limits.h>`, `<stdalign.h>`, `<stdnoreturn.h>`, `<iso646.h>`, `<float.h>`, `<stdarg.h>`) with automated include discovery and virtual in-memory fallback for zero-dependency kernel/firmware builds.

EzPacker transforms intermediate representation into native, relocatable machine code object files (**ELF64** `.o` for Linux; **PE/COFF** `.obj` for Windows) targeting x86-64 (with full SSE and AVX vector extensions) and native 64-bit RISC-V (**riscv64** with RV64GCV, Bitmanip `Zba`/`Zbb`/`Zbc`/`Zbs`, and 128/256-bit RVV 1.0 vector lowering).

---

## 📚 Documentation

All comprehensive documentation resides in the [`docs/`](docs/) directory:

- 🏠 **[Documentation Landing Page](docs/index.md)** - Global architecture, pipeline overview, and navigation hub.
- 🚀 **[First Steps & Quickstart](docs/first_steps.md)** - Writing your first MIR file, compiling, and linking with C/C++.
- 🌐 **[Web Compiler Explorer & IDE](web/)** - Local-first interactive Compiler Explorer (live Monaco editor, CFG graphs, liveness dataflow, object viewer, Doxygen hover).
- 🛠️ **[Comprehensive Build Guide](docs/build_guide.md)** - Prerequisites, CMake options, compiling on Windows and Linux, running tests, and web IDE setup.
- 💡 **[Examples & Use Cases](docs/examples.md)** - In-depth breakdown of bundled MIR and C11 modules with assembly outputs.
- 🎯 **[How to Build a Target Architecture](docs/how_to_build_a_target.md)** - Guide to adding and building new CPU targets from first principles.
- 🐛 **[Debugging Information Guide](docs/debug_information.md)** - Architecture & user guide for DWARF v5 (ELF64) and CodeView CV8 / PDB (PE/COFF) debug emission.
- 🔬 **[YARPGen Differential Testing](docs/yarpgen_differential_testing.md)** - Dual-mode differential fuzzing and stress testing engine comparing EzPacker with GCC/Clang.
- ⚡ **[Performance Benchmarks](docs/performance_benchmarks.md)** - Stage-by-stage timing breakdown, scaling analysis, and comparisons against GCC/LLVM/TCC.

### Subproject Documentation
- **[EzCore](docs/projects/EzCore.md)** - PMR memory allocators, diagnostic engine, `FlexInt`/`FlexFloat`, `DenseBitSet`, `IntrusiveLinkedList`, and `EzCore::Concurrency` (`ThreadPool`, `parallelFor`).
- **[EzMir](docs/projects/EzMir.md)** - Intermediate representation: functions, blocks, instructions, operands, SSA pass pipeline.
- **[EzDsl](docs/projects/EzDsl.md)** - Meta-compiler toolkit and `EzDslCli` driver for all 10 DSL dialects.
- **[EzCodeEmitter](docs/projects/EzCodeEmitter.md)** - Binary machine code emission, section management, ELF64, and PE/COFF writers.
- **[EzTriple](docs/projects/EzTriple.md)** - Backend lowering: Legalizer, ABI lowerer, instruction selector, register allocator, and frame lowerer.
- **[EzCompiler](docs/projects/EzCompiler.md)** - Compiler driver executable (`ezc`), options parsing, and pipeline orchestration.
- **[EzTargets](docs/projects/EzTargets.md)** - Architecture backends, featuring the x86-64 target (with vector extensions) and native RISC-V 64-bit target (`riscv64` with float, Bitmanip `Zba`/`Zbb`/`Zbc`/`Zbs`, and 128/256-bit RVV 1.0 vector lowering).
- **[EzLinker](docs/projects/EzLinker.md)** - System linker driver (`ez-ld`), automated toolchain detection, `EzMusl` hosted runtime linking, and SjLj exception runtime.
- **[EzMusl](docs/projects/EzMusl.md)** - Vendored `musl` 1.2.5 C standard library integrated via `EzCMK` with Linux ELF64 and Windows Win32 abstractions.
- **[EzProtector](docs/projects/EzProtector.md)** - Cross-platform MIR & binary protection engine (non-linear MBA, hardened CFF, bi-opaque predicates, SVP anti-DSE, tiered Fast/Hardened/Ultra VM, Windows/Linux memory hardening, indirect syscalls, and runtime integrity/anti-DBI).
- **[web](web/)** - Full-stack Web Compiler Explorer and IDE powered by React, Vite, Monaco Editor, and Express.

---

## ⚡ Quick Build

```bash
# Configure with CMake
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release

# Build compiler, tools, and test suites
cmake --build build -j

# Run the test suite
ctest --test-dir build --output-on-failure

# Run YARPGen differential test suites (against reference GCC/Clang)
cmake --build build --target bulk-ezc
cmake --build build --target stress-ezc-passes
```

### 🌐 Launch Web Compiler Explorer
```bash
npm start --prefix web/server
# Open http://localhost:3001 in your browser
```

For detailed instructions and platform-specific commands, see the **[Build Guide](docs/build_guide.md)**.
