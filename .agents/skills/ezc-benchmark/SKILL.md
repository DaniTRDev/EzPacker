---
name: ezc-benchmark
description: Measure EzCompiler object compilation throughput or compare changes to optimization level, target or worker count using the MCP or standalone benchmark.
---

Use `ezc_benchmark` with a representative C or MIR input. Confirm that it compiles to an object for the chosen target first. Use a Release build and record the compiler revision, host, target and input revision. The local equivalent is `python tools/ezc_bench.py SOURCE --ezc PATH`.

For a worker-scaling comparison, use the same source, optimization and target. Run one configuration at a time, beginning with `jobs: 1`. Change only the job count for the second measurement. The default sampling protocol discards one warmup and retains five samples per configuration.

Compare median wall times, raw samples and object sizes. Divide baseline median by candidate median for speedup. The nearest-rank p95 is the slowest sample when using five runs. Report the sample count with it. KLOC/s uses physical source lines, so comparisons are most meaningful for the same input.

If timings diverge, collect a separate `ezc` run with `--time-passes` or `--dump-pipeline-json` for attribution. A failed compilation produces a tool error. Resolve its diagnostic before including the configuration in a comparison.
