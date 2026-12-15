# EzPacker Web Explorer & Workbench

**Version:** `1.0.0-rc.1` | **Stack:** React 18 + Vite + Monaco Editor (`web/client/`) + Express (`web/server/`)

Local-first compiler developer workbench for inspecting `ezc` compilation pipelines, pass-by-pass MIR diffs, CFGs, liveness, stack frames, and emitted ELF64/COFF objects.

## What it does
- Runs `ezc --dump-pipeline-json <file> -o <obj>` once per compile and visualizes every pass snapshot in order.
- **Pass Inspector:** Snapshot view, diff vs previous pass, diff vs initial MIR, per-pass CFG & liveness.
- **Coarse Stages:** Toggle MIR -> Legalized -> Lowered -> Assembly -> Object binary (`.text`/`.data`/symbols/relocations).
- **Analysis Views:** CFG graph, register liveness table, stack frame layout, pass timing waterfall.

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
