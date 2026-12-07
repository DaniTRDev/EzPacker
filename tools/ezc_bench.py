"""Measure end-to-end ezc object compilation and print a JSON report."""

import argparse
import asyncio
import json
import math
import statistics
import sys
import tempfile
from pathlib import Path
from typing import Literal

from ezc_driver import invoke, resolve_compiler

Optimization = Literal["O0", "O1", "O2", "Os"]


async def benchmark(
    executable: str,
    workspace: Path,
    source: str,
    optimization: Optimization,
    jobs: int,
    target: str | None,
    warmups: int,
    runs: int,
    timeout: int,
) -> dict:
    if optimization not in ("O0", "O1", "O2", "Os"):
        raise ValueError("Choose O0, O1, O2 or Os for optimization.")
    if min(jobs, warmups) < 0 or min(runs, timeout) < 1:
        raise ValueError(
            "Jobs and warmups must be nonnegative. Runs and timeout must be positive."
        )
    input_file = (workspace / source).resolve(strict=True)
    with input_file.open("rb") as stream:
        lines = sum(1 for _ in stream)
    args = [str(input_file), f"-{optimization}", "-j", str(jobs)]
    if target:
        args.extend(["--target", target])
    samples = []
    with tempfile.TemporaryDirectory(prefix="ezc-bench-") as directory:
        obj = Path(directory) / "bench.o"
        for index in range(warmups + runs):
            obj.unlink(missing_ok=True)
            result = await invoke(
                executable, [*args, "-o", str(obj)], workspace, timeout
            )
            if result["exit_code"] or not obj.is_file():
                raise ValueError(
                    f"Compilation {index + 1} failed to produce an object: "
                    f"{json.dumps(result, ensure_ascii=False)}"
                )
            if index >= warmups:
                samples.append(result["elapsed_ms"])
        size = obj.stat().st_size
    median = statistics.median(samples)
    return {
        "compiler": executable,
        "arguments": args,
        "workspace": str(workspace),
        "warmups": warmups,
        "runs": runs,
        "samples_ms": samples,
        "median_ms": median,
        "p95_ms": sorted(samples)[math.ceil(0.95 * runs) - 1],
        "input_lines": lines,
        "kloc_per_second": lines / median,
        "object_bytes": size,
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", help="C or textual MIR input")
    parser.add_argument("--ezc", default="ezc")
    parser.add_argument("--opt", default="O2", choices=["O0", "O1", "O2", "Os"])
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--target")
    parser.add_argument("--warmups", type=int, default=1)
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument(
        "--timeout", type=int, default=300, help="Seconds per compilation"
    )
    opts = parser.parse_args()
    try:
        report = asyncio.run(
            benchmark(
                resolve_compiler(opts.ezc),
                Path.cwd(),
                opts.source,
                opts.opt,
                opts.jobs,
                opts.target,
                opts.warmups,
                opts.runs,
                opts.timeout,
            )
        )
    except (OSError, ValueError) as exc:
        parser.exit(1, f"Benchmark failed: {exc}\n")
    json.dump(report, sys.stdout, indent=2)
    print()


if __name__ == "__main__":
    main()
