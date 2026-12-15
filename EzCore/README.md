# EzCore

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzCore` (shared library)

Foundational utilities shared by every subproject in EzPacker. Zero dependencies on `EzMir`, `EzTriple`, or any target backend.

## What it does
- **Memory & Containers:** PMR monotonic/pool allocator helpers, `IntrusiveLinkedList`, `DenseBitSet`, flat/fast lookup structures.
- **Arbitrary-Precision Numbers:** `FlexInt` (wraps `libtommath`, arbitrary bit widths, signed/unsigned extensions) and `FlexFloat` (wraps `LibBf`).
- **Diagnostics & Source Tracking:** `DiagnosticCollector`, `DiagnosticLogger`, `SourceManager`, `SourceReference` (multi-file spans, trace/debug/warn/error levels).
- **Target Triples & ABI Metadata:** `TargetTriple` parser/query (`x86_64`, `riscv64`, `aarch64`, ELF/COFF, Linux/Windows, SysV/Win64).
- **Debug Info Model:** Target-independent `DebugCompileUnit`, `DebugType`, `DebugFunction`, `DebugVariable`, `DebugLineEntry`, and DWARF/CodeView register mappers (`EzCore/include/Debug/DebugInfo.h`).
- **Concurrency:** `EzCore::Concurrency` (`ThreadPool`, `parallelFor`, work-stealing/task dispatch).
- **RTTI & Exceptions:** `RttiDescriptor`, `RttiTypeKind`.

## Layout
- `include/` — Public headers grouped by subsystem (`Concurrency/`, `Debug/`, `Diagnostics/`, `FlexNumber/`, `Memory/`, `Rtti/`, `SourceManager/`, `Target/`).
- `src/` — Implementations.

## Tests (`EzCore` built-in test targets)
7 GoogleTest binaries:
`T_DiagnosticLogger`, `T_IntrusiveLinkedList`, `T_DenseBitSet`, `T_SourceManager`, `T_FlexNumber`, `T_DebugInfo`, `T_Concurrency`.

```bash
ctest --test-dir build -R "^T_(DiagnosticLogger|IntrusiveLinkedList|DenseBitSet|SourceManager|FlexNumber|DebugInfo|Concurrency)$" --output-on-failure
```
