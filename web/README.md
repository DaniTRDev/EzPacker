# EzPacker Web Explorer & Workbench

**Version:** `1.0.0-rc.1` | **Stack:** React 18 + Vite + Monaco Editor (`web/client/`) + Express/TypeScript (`web/server/`)

Local-first compiler developer workbench for inspecting `ezc` compilation pipelines, pass-by-pass MIR diffs, CFGs, liveness, stack frames, debug info, and emitted ELF64/COFF objects.

## Problem It Solves
Debugging a miscompilation or an optimization miss across 15+ middle-end and backend passes by reading raw stdout dumps is slow and error-prone. The Web Explorer turns a single `ezc --dump-pipeline-json` run into an interactive, diffable visual debugger.

## Sub-Components

### 1. Backend API Server (`web/server/src/`)
- **`index.ts`**: Express HTTP server (`http://localhost:3001`) serving the built React client and compilation/inspection API endpoints.
- **`compiler.ts`**: Invokes `build/bin/ezc` once per compile request with `--dump-pipeline-json` and captures stdout, stderr, exit code, and emitted object bytes.
- **`parser.ts`**: Parses `ezc`'s pipeline JSON into structured pass snapshots, timings, CFG edges, liveness tables, and diagnostics.
- **`objectParser.ts`**: Parses emitted ELF64 `.o` and PE/COFF `.obj` binary headers, sections (`.text`, `.data`, `.rodata`), symbol tables, and relocations for the Object Viewer.
- **`examples.ts` & `doxygen.ts`**: Serves built-in C/MIR starter snippets and optional Doxygen API cross-references.

### 2. Frontend Workbench (`web/client/src/`)
- **`store/compilerStore.ts` & `types/compiler.ts`**: Central state store holding source buffer, target/opt settings, active pass selection, and parsed pipeline response.
- **`components/Editor.tsx` & `grammar/mirLang.ts`**: Monaco editor with custom `.mir` syntax highlighting alongside C/C++ editing.
- **`components/PassPipelineNav.tsx` & `PassInspector.tsx` & `PassViewer.tsx` & `DiffViewer.tsx`**: Ordered pass list with execution times, per-pass IR snapshot viewer, diff vs previous pass, and diff vs initial MIR.
- **`components/CfgViewer.tsx`, `LivenessViewer.tsx`, `StackViewer.tsx`**: Visual basic-block CFG graph, per-block live-in/live-out register tables, and `MirFunctionStackFrame` slot layout.
- **`components/ObjectViewer.tsx`, `SymbolInspector.tsx`, `DebugInfoViewer.tsx`, `DiagnosticsDrawer.tsx`**: Binary section/relocation inspector, symbol table explorer, DWARF/CodeView metadata view, and ANSI-colored diagnostic console (`utils/ansi.ts`).

## Quick Start
```bash
# Install dependencies (first time)
npm install --prefix web/client
npm install --prefix web/server

# Build frontend and launch server on http://localhost:3001
npm run build --prefix web/client
npm start --prefix web/server
```

Ensure `build/bin/ezc` (or `build/bin/ezc.exe`) is built first so `web/server` can invoke it.
