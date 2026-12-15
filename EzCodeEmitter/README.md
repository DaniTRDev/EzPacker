# EzCodeEmitter

**Version:** `1.0.0-rc.1` | **CMake Target:** `EzCodeEmitter` (shared library)

Binary machine-code emitter, branch relaxer, object-file writer (ELF64 & PE/COFF), and debug-info section serializer (DWARF v5 & CodeView CV8).

## What it does
- **Section & Buffer Management:** `CodeEmitterContext`, `CodeSection`, `BinaryBuffer`, symbol table & relocation tracking.
- **Branch Relaxation:** `BranchRelaxer` iteratively widens short relative branches (`jmp rel8` / `jcc rel8` / RISC-V compressed/short branches) when targets exceed displacement range.
- **Object Writers:**
  - `Elf64Writer` — Linux/SysV ELF64 relocatable `.o` files (`.text`, `.data`, `.rodata`, `.bss`, `.rela.*`, `.symtab`, `.strtab`, `.eh_frame`, `.debug_*`).
  - `CoffWriter` — Windows PE/COFF `.obj` files (`.text`, `.data`, `.rdata`, `.bss`, COFF relocations, `.pdata`/`.xdata`, `.debug$S`/`.debug$T`).
- **Debug Info Emitters:**
  - `Dwarf5Emitter` — `.debug_info`, `.debug_abbrev`, `.debug_line`, `.debug_str`, `.debug_frame`.
  - `CodeViewEmitter` — CV8 C13 `.debug$S` / `.debug$T` streams for PDB linking.

## How it works
1. Target-specific emitter (from `EzTargets`) encodes each `MirInstruction` into section bytes and records symbolic relocations.
2. `BranchRelaxer` converges branch offsets and patches local label displacements.
3. `Elf64Writer` or `CoffWriter` serializes sections, symbols, relocations, and optional debug sections to disk.

## Tests (`tests/EzCodeEmitterTestSuite`)
8 GoogleTest binaries:
`T_BranchRelaxation`, `T_DebugInfoEmitters`, `T_ObjectFormatWriters`, `T_RiscV64CodeEmitter`, `T_RiscV64Encoding`, `T_StressAndSanitizers`, `T_X86_64CodeEmitter`, `T_X86_64Encoding`.

```bash
ctest --test-dir build -R "^T_(BranchRelaxation|DebugInfoEmitters|ObjectFormatWriters|RiscV64CodeEmitter|RiscV64Encoding|StressAndSanitizers|X86_64CodeEmitter|X86_64Encoding)$" --output-on-failure
```
