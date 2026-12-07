# Use EzCompiler from an MCP client

Build the `ezc` target in a build directory under your checkout. The server requires Python 3.10+ and the MCP Python SDK. The script declares its dependency for `uv`. [Build guide](build_guide.md)

## Connect over stdio

Add the following entry to a client that accepts `mcpServers`, replacing the three absolute paths. On Windows, point `--ezc` at the built `ezc.exe`. The workspace sets the compiler's working directory. File access uses the permissions of the account running the server.

```json
{
  "mcpServers": {
    "ezcompiler": {
      "command": "uv",
      "args": [
        "run", "--script", "/path/to/EzPacker/tools/ezc_mcp.py",
        "--ezc", "/path/to/EzPacker/build/bin/ezc",
        "--workspace", "/path/to/EzPacker"
      ]
    }
  }
}
```

With a managed virtual environment, install `mcp>=1.26,<2` and use its Python executable as the command, starting the argument list at the script path. Set `--timeout` to change the default 300-second limit per compiler invocation.

## Compile and inspect

Call `ezc` with `{"args":["--help"]}` to discover the installed driver's flags. The tool accepts the full CLI on `master`, including repeatable options, aliases and dynamic machine feature switches. On builds with EzProtector, its two transformation switches are excluded.

For a first smoke test, create `smoke.c` containing `void smoke(void) {}` in the workspace. Call `ezc` with:

```json
{"args":["smoke.c","--target","x86_64-linux-gnu","-O2","-o","smoke.o"]}
```

For assembly, use a stage gate and choose a new path for the full listing:

```json
{"args":["smoke.c","-S"],"stdout_path":"smoke.s"}
```

A successful call returns the exit code, elapsed milliseconds and stdout/stderr previews. Each preview retains up to 64 KiB. A failed compilation is an MCP tool error with the exit code and captured streams. Use `--diag-out` for the driver's diagnostic log. Object, diagnostic and telemetry paths follow the CLI's overwrite behavior. Give concurrent calls distinct destinations.

## Benchmark and use project skills

Call `ezc_benchmark` with `{"source":"smoke.c","optimization":"O2","jobs":1}` to exercise the benchmark. Use a representative input for performance comparisons. The standalone command runs the same measurement with the Python standard library. [Benchmark methodology](performance_benchmarks.md)

The checkout includes repository skills for compiling and inspecting an input and for comparing compiler performance. Clients with project skill discovery can load them from `.agents/skills`. Other clients can read the workflow files directly. [Compilation workflow](../.agents/skills/ezc-compile/SKILL.md) · [Benchmark workflow](../.agents/skills/ezc-benchmark/SKILL.md)
