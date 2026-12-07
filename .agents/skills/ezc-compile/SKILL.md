---
name: ezc-compile
description: Compile C or textual MIR with the EzCompiler MCP, select a target, or locate the first compiler stage that changes a function.
---

Use the `ezc` tool. Call it with `{"args":["--version"]}` and `{"args":["--help"]}` when the installed build is unknown. Pass one token per array element. Resolve relative paths against the server's configured workspace. Keep paths containing spaces in one element.

For an object, choose an explicit `-o` path and the consumer's target triple. Use `--hosted` for C inputs that need hosted headers. Supply one `-I` per include directory and one `-D` per macro. Object emission is the last step performed by this driver. Linking is a separate project step.

For unexpected generated code, hold the input, target, features and optimization level constant. Inspect the same function in successive calls with one gate per call:

| Flag | Inspect |
| --- | --- |
| `--emit-mir` | Generic MIR and middle-end transformations |
| `--emit-legalized-mir` | Operations rewritten for the target |
| `--emit-lowered-mir` | Instruction selection, allocation and frame lowering |
| `-S` | Final assembly text |

Stage output arrives on stdout. Set the tool's `stdout_path` to a new filename to retain a full dump. For a failing compilation, record the exact token list, exit code and diagnostics. Supply `--diag-out` with a fresh log path if stderr is empty. For a pass-level investigation, collect `--dump-pipeline-json` in a separate invocation, then inspect the affected function and its pass records. Use the first divergent stage to narrow the investigation.
