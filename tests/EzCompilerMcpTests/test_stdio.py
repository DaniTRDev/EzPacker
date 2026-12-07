"""Run with the MCP SDK installed and EZC_BINARY set to the built driver."""

import asyncio
import json
import os
import subprocess
import sys
import tempfile
import unittest
from contextlib import asynccontextmanager
from pathlib import Path

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

TOOLS = Path(__file__).resolve().parents[2] / "tools"


@unittest.skipUnless(os.environ.get("EZC_BINARY"), "Set EZC_BINARY to a built compiler")
class CompilerProtocolTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.binary = str(Path(os.environ["EZC_BINARY"]).resolve(strict=True))
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.source = "sample with spaces.c"
        (self.root / self.source).write_text("void sample(void) {}\n")

    @asynccontextmanager
    async def session(self):
        params = StdioServerParameters(
            command=sys.executable,
            args=[
                str(TOOLS / "ezc_mcp.py"),
                "--workspace",
                str(self.root),
                "--ezc",
                self.binary,
            ],
        )
        async with (
            stdio_client(params) as (reader, writer),
            ClientSession(reader, writer) as client,
        ):
            await client.initialize()
            yield client

    async def test_compile_and_inspect(self):
        async with self.session() as client:
            names = {tool.name for tool in (await client.list_tools()).tools}
            self.assertEqual(names, {"ezc", "ezc_benchmark"})
            for flag in ["--help", "--version"]:
                direct = await asyncio.to_thread(
                    subprocess.check_output,
                    [self.binary, flag],
                    cwd=self.root,
                    text=True,
                )
                result = await client.call_tool("ezc", {"args": [flag]})
                self.assertEqual(
                    result.structuredContent["stdout"].splitlines(), direct.splitlines()
                )

            args = [
                self.source,
                "--target",
                "x86_64-linux-gnu",
                "-O2",
                "--jobs",
                "1",
                "--freestanding",
                "--nostdlib",
                "--no-rtti",
                "-fPIC",
                "-g1",
                "--debug-format",
                "dwarf",
                "-D",
                "FIRST=1",
                "-D",
                "SECOND=2",
                "-I",
                ".",
                "--target-feature",
                "+sse2",
                "-mattr=+sse2",
                "-msse2",
                "--diag-level",
                "warning",
                "--diag-out",
                "compile.log",
                "--dump-pipeline-json",
                "passes.json",
                "--output",
                "sample.o",
            ]
            result = await client.call_tool("ezc", {"args": args})
            self.assertFalse(result.isError, result.content)
            self.assertEqual((self.root / "sample.o").read_bytes()[:4], b"\x7fELF")
            self.assertIn("passes", json.loads((self.root / "passes.json").read_text()))
            self.assertTrue((self.root / "compile.log").exists())
            for stage in [
                "--emit-mir",
                "--emit-legalized-mir",
                "--emit-lowered-mir",
                "-S",
            ]:
                name = stage + ".txt"
                result = await client.call_tool(
                    "ezc", {"args": [self.source, stage], "stdout_path": name}
                )
                self.assertFalse(result.isError, result.content)
                dump = (self.root / name).read_text()
                self.assertIn("sample", dump)
                self.assertEqual(
                    dump.splitlines(), result.structuredContent["stdout"].splitlines()
                )

            bad = await client.call_tool(
                "ezc", {"args": [self.source, "-S", "--emit-mir"]}
            )
            self.assertTrue(bad.isError)
            self.assertIn("conflicting emission stage", bad.content[0].text)

    async def test_benchmark(self):
        async with self.session() as client:
            result = await client.call_tool(
                "ezc_benchmark",
                {
                    "source": self.source,
                    "warmups": 1,
                    "runs": 2,
                    "target": "x86_64-linux-gnu",
                },
            )
            self.assertFalse(result.isError, result.content)
            report = result.structuredContent
            self.assertEqual(len(report["samples_ms"]), 2)
            self.assertEqual(report["p95_ms"], max(report["samples_ms"]))
            self.assertGreater(report["object_bytes"], 0)
            self.assertFalse(list(self.root.glob("*.o")))
            invalid = await client.call_tool(
                "ezc_benchmark", {"source": self.source, "runs": 0}
            )
            self.assertTrue(invalid.isError)


if __name__ == "__main__":
    unittest.main()
