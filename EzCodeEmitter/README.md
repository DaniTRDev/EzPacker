# EzCodeEmitter

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzCodeEmitter` (shared library)

Binary machine-code emitter framework, object-file writers (ELF64 & PE/COFF), and debug-info section serializers (DWARF v5 & CodeView CV8).

## Problem It Solves
Emitting assembly text and shelling out to an external assembler (`as`/`ml64`) doubles compile time, adds toolchain dependencies, and complicates cross-compilation. `EzCodeEmitter` encodes machine instructions directly to bytes in memory and serializes standard relocatable object files ready for linking.

## Sub-Components

### 1. Emission Context & Section Buffers (`CodeEmitterContext.h`, `CodeSection.h`, `GenericCodeEmitter.h`, `Encoding/EncodeResult.h`)
- **Problem:** A single object file contains multiple sections (`.text`, `.data`, `.rodata`/`.rdata`, `.bss`, `.eh_frame`/`.pdata`/`.xdata`, debug sections), local label fixups, and external symbolic relocations that must be accumulated deterministically even when functions are compiled in parallel.
- **How it works:**
  - `CodeSection`: Growable byte buffer with alignment tracking, symbol offset records, and relocation entries.
  - `CodeEmitterContext`: Aggregates sections, global/local symbols (`ObjectSymbol`), and fixups across the module.
  - `GenericCodeEmitter`: Shared base driving instruction-by-instruction encoding, label binding, and target-specific branch relaxation (invoking target relaxers in `EzTargets/*` to iteratively widen out-of-range short branches like x86 `rel8` -> `rel32` or RISC-V compressed branches until offsets converge).

### 2. Object Format Writers (`ObjectFormat/`)
- **Problem:** Linux and Windows require completely different binary container formats, section flags, symbol tables, string-table encodings, and relocation records.
- **How it works:**
  - `IObjectWriter`: Common serialization interface taking a finalized `CodeEmitterContext`.
  - `Elf64Writer`: Emits Linux/SysV ELF64 relocatable `.o` files (ELF header, section headers, `.symtab` with local-before-global ordering, `.strtab`, `.shstrtab`, `.rela.*` explicit-addend relocations, `.eh_frame`, and `.debug_*`).
  - `CoffWriter`: Emits Windows PE/COFF `.obj` files (COFF header, 8-byte / long-name string table entries, `.pdata`/`.xdata` Win64 SEH unwind tables, COFF relocations, deterministic `.str.` symbol naming across `-j1`/`-jN`, and `.debug$S`/`.debug$T`).

### 3. Debug Info Emitters (`Debug/`)
- **Problem:** Source-level debuggers (`gdb`, `lldb`, WinDbg, Visual Studio) expect binary debug sections mapping emitted `.text` offsets back to C/C++ files, line numbers, types, and stack/register variable locations.
- **How it works:**
  - `IDebugInfoEmitter`: Consumes `EzCore::DebugCompileUnit` + emitted code offsets/line addresses.
  - `Dwarf5Emitter`: Serializes DWARF v5 `.debug_info`, `.debug_abbrev`, `.debug_line` (line-number state machine), `.debug_str`, and `.debug_frame` with ULEB128/SLEB128 encoding.
  - `CodeViewEmitter`: Serializes Microsoft CodeView CV8 C13 `.debug$S` (symbols, line subsections, file checksums) and `.debug$T` (type records) for PDB linking.

## Tests (`tests/EzCodeEmitterTestSuite`)
8 GoogleTest binaries:
`T_BranchRelaxation`, `T_DebugInfoEmitters`, `T_ObjectFormatWriters`, `T_RiscV64CodeEmitter`, `T_RiscV64Encoding`, `T_StressAndSanitizers`, `T_X86_64CodeEmitter`, `T_X86_64Encoding`.

```bash
ctest --test-dir build -R "^T_(BranchRelaxation|DebugInfoEmitters|ObjectFormatWriters|RiscV64CodeEmitter|RiscV64Encoding|StressAndSanitizers|X86_64CodeEmitter|X86_64Encoding)$" --output-on-failure
```
