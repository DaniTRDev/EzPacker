# EzPacker Web Explorer & Workbench (`web/`)

**Version:** `1.0.0-rc.1` | **Stack:** Express + TypeScript (`web/server/`, port `3001`) · React 18 + Vite + Tailwind + Zustand + Monaco (`web/client/`)

Local visual compiler workbench for inspecting `ezc` compilation pipelines, pass-by-pass MIR diffs, control-flow graphs, `DenseBitSet` liveness tables, stack-frame layouts, emitted ELF64/PE-COFF binary sections, and cross-referenced Doxygen C++ documentation.

---

## How It Connects to `ezc` & `docs/xml_web/`

```mermaid
flowchart LR
    UI["React 18 + Monaco Client (C / C++ / custom .mir syntax)"] -->|"POST /api/compile"| Srv["Express TS Server (web/server)"]
    Srv -->|"--dump-pipeline-json --time-passes --print-passes"| EZC["build/bin/ezc"]
    EZC -->|"PipelineTelemetry JSON + .o/.obj bytes"| Parser["parser.ts + objectParser.ts (ELF64 & PE/COFF)"]
    XML["docs/xml_web/ (Doxygen XML)"] -->|"fast-xml-parser"| Dox["doxygen.ts"]
    Ex["examples/*.c, *.mir"] --> Srv
    Parser --> Tabs["5 Workbench Views: Passes · Stages · Analysis · Symbols & Docs · Debug Info"]
    Dox --> Tabs
```

---

## Sub-Components

1. **Backend Server (`web/server/src/`):**
   - `index.ts` & `compiler.ts`: Spawns `build/bin/ezc` with `--dump-pipeline-json`, `--time-passes`, and `--print-passes`, capturing telemetry JSON, diagnostics, and raw `.o`/`.obj` bytes.
   - `parser.ts` & `objectParser.ts`: Extracts per-pass IR snapshots, timings, CFG edges, liveness sets, and parses emitted ELF64 / PE-COFF headers, sections (`.text`, `.data`, `.rodata`), symbol tables, and relocations.
   - `doxygen.ts` & `examples.ts`: Indexes `docs/xml_web/` via `fast-xml-parser` for inline C++ symbol lookup and serves starter files from `examples/`.
2. **Frontend Workbench (`web/client/src/`):**
   - **Monaco Source Editor (`Editor.tsx`, `grammar/mirLang.ts`):** First-class `.mir` monarch syntax highlighting alongside C/C++ editing, target triple picker (`x86_64` Win64/SysV, `riscv64`), and `-O0/-O1/-O2/-Os` controls.
   - **5 Inspector Workspaces:**
     1. **Passes:** Ordered pass timeline with microsecond timings, IR snapshot viewer, and side-by-side diffs (vs. previous pass or initial MIR).
     2. **Stages:** Direct view of Generic MIR, Legalized MIR, Lowered MIR, Assembly listing, and parsed ELF64/COFF Object bytes (`ObjectViewer.tsx`).
     3. **Analysis:** Interactive basic-block CFG (`CfgViewer.tsx`), per-block `def`/`use`/`liveIn`/`liveOut` tables (`LivenessViewer.tsx`), and `MirFunctionStackFrame` slot layout (`StackViewer.tsx`).
     4. **Symbols & Docs:** Symbol table explorer + Doxygen C++ API cross-reference (`SymbolInspector.tsx`).
     5. **Debug Info:** DWARF v5 / CodeView CV8 compile-unit, line-table, and variable-binding inspector (`DebugInfoViewer.tsx`).

---

## Quick Start

Ensure `build/bin/ezc` (or `build/bin/ezc.exe`) is built first, then run:

```bash
npm install --prefix web/client
npm install --prefix web/server

npm run build --prefix web/client
npm start --prefix web/server
# Open http://localhost:3001
```
