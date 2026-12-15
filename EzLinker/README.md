# EzLinker

**Version:** `1.0.0-rc.1` | **CMake Targets:** `EzLinkerLib`, `ez-ld` (CLI executable), `EzExceptionRuntime`

System linker driver (`ez-ld`), toolchain auto-detector, hosted `EzMusl` link orchestration, and SjLj exception runtime.

## What it does
- **Toolchain Detection (`SystemLinkerDetector`):** Automatically locates system linkers (`ld`, `lld`, `link.exe`, MinGW `gcc`/`ld`) and CRT objects across Windows (MSYS2 UCRT64 / MSVC) and Linux.
- **Linker Driver (`EzLinkerDriver`):** Links `.o`/`.obj` files emitted by `ezc` into native executables or shared libraries. Supports `--hosted`, `--musl-path`, `--no-exception-rt`, `--debug`, and pass-through linker flags.
- **Exception Runtime (`runtime/`):** Portable `setjmp`/`longjmp`-based exception handling runtime (`EzExceptionRuntime`) used by MIR `TRY`/`THROW`/`CATCH` blocks.

## Quick Usage
```bash
# Link a hosted C11 object with EzMusl
ez-ld --hosted --no-exception-rt --musl-path build/lib/libEzMusl.a app.obj -o app.exe
```

## Tests (`tests/EzLinkerTestSuite`)
3 GoogleTest binaries + hosted E2E coverage:
- `T_SystemLinkerDetector`
- `T_EzLinkerDriver`
- `T_EzExceptionRuntime`
- `EzCompilerEndToEnd_12_exceptions_*` (Win64 + SysV exception throw/catch runtime tests)
- All 21 `EzCompilerEndToEnd_Hosted_*` tests (linked via `ez-ld --hosted`).

```bash
ctest --test-dir build -R "T_(SystemLinkerDetector|EzLinkerDriver|EzExceptionRuntime)|12_exceptions" --output-on-failure
```
