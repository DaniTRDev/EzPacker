# /// script
# requires-python = ">=3.10"
# dependencies = ["mcp>=1.26,<2"]
# ///
"""Serve a local EzCompiler installation over MCP stdio."""

import argparse
import json
from pathlib import Path

from ezc_bench import Optimization, benchmark
from ezc_driver import invoke, resolve_compiler
from mcp.server.fastmcp import FastMCP


def create_server(executable: str, workspace: Path, timeout: float) -> FastMCP:
    server = FastMCP("EzCompiler")

    @server.tool()
    async def ezc(args: list[str], stdout_path: str | None = None) -> dict[str, object]:
        """Run ezc with ordered CLI tokens relative to the configured workspace.

        Use ["--help"] for this driver's options or ["--version"] for its version.
        Pass each argument as a separate string, including repeated flags. Object,
        diagnostic and telemetry files use the driver's normal output paths.
        stdout_path saves full successful stdout to a new file, useful for MIR
        or assembly. Each stream preview is limited to 64 KiB.
        """
        result = await invoke(
            executable,
            args,
            workspace,
            timeout,
            Path(stdout_path) if stdout_path is not None else None,
        )
        if result["exit_code"]:
            raise ValueError(json.dumps(result, ensure_ascii=False))
        return result

    @server.tool()
    async def ezc_benchmark(
        source: str,
        optimization: Optimization = "O2",
        jobs: int = 1,
        target: str | None = None,
        warmups: int = 1,
        runs: int = 5,
    ) -> dict[str, object]:
        """Benchmark object compilation for one C or MIR input. Report raw samples,
        median and nearest-rank p95 in milliseconds, throughput and object size."""
        return await benchmark(
            executable,
            workspace,
            source,
            optimization,
            jobs,
            target,
            warmups,
            runs,
            timeout,
        )

    return server


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--ezc", default="ezc", help="Compiler executable path or PATH name"
    )
    parser.add_argument("--workspace", type=Path, default=Path.cwd())
    parser.add_argument(
        "--timeout", type=int, default=300, help="Seconds per compilation"
    )
    opts = parser.parse_args()
    if not opts.workspace.is_dir() or opts.timeout <= 0:
        parser.error("Provide an existing workspace directory and a positive timeout.")
    try:
        executable = resolve_compiler(opts.ezc)
    except ValueError as exc:
        parser.error(str(exc))
    create_server(executable, opts.workspace.resolve(), opts.timeout).run(
        transport="stdio"
    )


if __name__ == "__main__":
    main()
