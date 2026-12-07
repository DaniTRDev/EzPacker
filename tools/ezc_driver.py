"""Local ezc invocation shared by the MCP server and benchmark utility."""

import asyncio
import shutil
import subprocess
import tempfile
import time
from pathlib import Path
from typing import BinaryIO


def resolve_compiler(executable: str) -> str:
    path = shutil.which(executable)
    if path is None:
        raise ValueError(
            f"Cannot find executable {executable!r}. Set --ezc to the built driver."
        )
    return str(Path(path).resolve())


def preview(stream: BinaryIO) -> str:
    limit = 64 * 1024
    length = stream.seek(0, 2)
    stream.seek(0)
    if length <= limit:
        return stream.read().decode("utf-8", "replace")
    head = stream.read(limit // 2).decode("utf-8", "replace")
    stream.seek(-limit // 2, 2)
    tail = stream.read().decode("utf-8", "replace")
    return f"{head}\n[omitted {length - limit} bytes]\n{tail}"


async def invoke(
    executable: str,
    args: list[str],
    cwd: Path,
    timeout: float,
    stdout_path: Path | None = None,
) -> dict:
    """Run ezc once, preserving argument boundaries and limiting protocol output."""
    if any(
        arg.partition("=")[0] in {"--ezprot_debug", "--ezprot-profile"} for arg in args
    ):
        raise ValueError("EzProtector transformations are outside the agent interface.")
    with tempfile.TemporaryFile() as stdout, tempfile.TemporaryFile() as stderr:
        start = time.perf_counter()
        proc = await asyncio.create_subprocess_exec(
            executable,
            *args,
            cwd=cwd,
            stdin=subprocess.DEVNULL,
            stdout=stdout,
            stderr=stderr,
        )
        try:
            await asyncio.wait_for(proc.wait(), timeout)
        except asyncio.TimeoutError:
            raise TimeoutError(
                f"ezc exceeded the {timeout:g}s compilation timeout"
            ) from None
        finally:
            if proc.returncode is None:
                try:
                    proc.kill()
                except ProcessLookupError:
                    pass
                await proc.wait()
        elapsed_ms = (time.perf_counter() - start) * 1000
        if stdout_path is not None and proc.returncode == 0:
            stdout.seek(0)
            with (cwd / stdout_path).open("xb") as dest:
                shutil.copyfileobj(stdout, dest)
        return {
            "exit_code": proc.returncode,
            "elapsed_ms": elapsed_ms,
            "stdout": preview(stdout),
            "stderr": preview(stderr),
        }
