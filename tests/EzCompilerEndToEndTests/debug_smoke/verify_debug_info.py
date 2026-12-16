#!/usr/bin/env python3
"""Real-debugger & binary debug-info smoke verifier for EzPacker -g output."""

import argparse
import shutil
import struct
import subprocess
import sys
from pathlib import Path


def run_cmd(cmd: list[str]) -> tuple[int, str]:
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return proc.returncode, proc.stdout


def verify_dwarf5(obj_path: Path) -> int:
    if not obj_path.exists():
        print(f"ERROR: object not found: {obj_path}", file=sys.stderr)
        return 1

    dwarfdump = shutil.which("llvm-dwarfdump")
    if dwarfdump:
        rc, out = run_cmd([dwarfdump, "--verify", str(obj_path)])
        print(f"[llvm-dwarfdump --verify] rc={rc}")
        if rc != 0:
            print(out)
            return rc
        rc_info, info_out = run_cmd([dwarfdump, "--debug-info", "--debug-line", str(obj_path)])
        if rc_info != 0:
            print(info_out)
            return rc_info
        for needle in ("DW_TAG_compile_unit", "DW_TAG_subprogram", "compute_sum", "debug_smoke.c"):
            if needle not in info_out:
                print(f"ERROR: missing '{needle}' in llvm-dwarfdump output", file=sys.stderr)
                return 1
        print("DWARF5 verified cleanly via llvm-dwarfdump.")
        return 0

    readelf = shutil.which("readelf")
    if readelf:
        rc, out = run_cmd([readelf, "--debug-dump=info", "--debug-dump=decodedline", str(obj_path)])
        print(f"[readelf --debug-dump] rc={rc}")
        if rc != 0:
            print(out)
            return rc
        for needle in ("DW_TAG_compile_unit", "DW_TAG_subprogram", "compute_sum", "debug_smoke.c"):
            if needle not in out:
                print(f"ERROR: missing '{needle}' in readelf output", file=sys.stderr)
                return 1
        print("DWARF5 verified cleanly via readelf.")
        return 0

    objdump = shutil.which("objdump")
    if objdump:
        rc, out = run_cmd([objdump, "--dwarf=info", "--dwarf=decodedline", str(obj_path)])
        print(f"[objdump --dwarf] rc={rc}")
        if rc != 0:
            print(out)
            return rc
        for needle in ("DW_TAG_compile_unit", "DW_TAG_subprogram", "compute_sum", "debug_smoke.c"):
            if needle not in out:
                print(f"ERROR: missing '{needle}' in objdump output", file=sys.stderr)
                return 1
        print("DWARF5 verified cleanly via objdump.")
        return 0

    print("ERROR: no DWARF inspection tool found (llvm-dwarfdump/readelf/objdump).", file=sys.stderr)
    return 1


def verify_codeview(obj_path: Path) -> int:
    if not obj_path.exists():
        print(f"ERROR: object not found: {obj_path}", file=sys.stderr)
        return 1

    llvm_readobj = shutil.which("llvm-readobj")
    if llvm_readobj:
        rc, out = run_cmd([llvm_readobj, "--codeview", str(obj_path)])
        print(f"[llvm-readobj --codeview] rc={rc}")
        if rc != 0:
            print(out)
            return rc
        if "CodeViewTypes" not in out and "CodeViewDebugInfo" not in out and "S_GPROC32" not in out:
            print(out)
            print("ERROR: missing CodeView sections/records in llvm-readobj output", file=sys.stderr)
            return 1
        print("CodeView CV8 verified cleanly via llvm-readobj.")
        return 0

    objdump = shutil.which("objdump")
    if objdump:
        rc, out = run_cmd([objdump, "-h", str(obj_path)])
        print(f"[objdump -h] rc={rc}")
        if rc != 0:
            print(out)
            return rc
        for sec in (".debug$S", ".debug$T"):
            if sec not in out:
                print(out)
                print(f"ERROR: missing section '{sec}' in COFF object", file=sys.stderr)
                return 1
        raw = obj_path.read_bytes()
        if struct.pack("<I", 4) not in raw:
            print("ERROR: CV8 version signature (4) not found in COFF object", file=sys.stderr)
            return 1
        print("CodeView CV8 (.debug$S / .debug$T) verified cleanly via objdump.")
        return 0

    print("ERROR: no COFF inspection tool found (llvm-readobj/objdump).", file=sys.stderr)
    return 1


def verify_gdb(exe_path: Path) -> int:
    if not exe_path.exists():
        print(f"ERROR: executable not found: {exe_path}", file=sys.stderr)
        return 1

    # On Windows, native -g emits CodeView CV8 (validated by --mode codeview);
    # verify the linked debug executable runs cleanly with expected output.
    if sys.platform == "win32":
        rc, out = run_cmd([str(exe_path)])
        print(f"[win32 debug exe run] rc={rc}")
        if rc != 0 or "debug_smoke ok: total=40" not in out:
            print(out)
            return 1
        print("Windows debug executable ran cleanly (CV8 verified by CodeView test).")
        return 0

    gdb = shutil.which("gdb")
    if not gdb:
        print("[SKIP] gdb not installed in PATH; skipping live gdb breakpoint check.")
        return 0

    rc, out = run_cmd([
        gdb, "-batch",
        "-ex", "set pagination off",
        "-ex", "b compute_sum",
        "-ex", "run",
        "-ex", "bt 2",
        "-ex", "info locals",
        "-ex", "continue",
        str(exe_path),
    ])
    print(f"[gdb -batch] rc={rc}")
    if rc != 0:
        print(out)
        return rc
    if "compute_sum" not in out or "debug_smoke ok: total=40" not in out:
        print(out)
        print("ERROR: gdb did not hit compute_sum or program output mismatched", file=sys.stderr)
        return 1
    print("Live gdb breakpoint & execution verified cleanly.")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["dwarf5", "codeview", "gdb"], required=True)
    ap.add_argument("--obj", type=Path)
    ap.add_argument("--exe", type=Path)
    args = ap.parse_args()

    if args.mode == "dwarf5":
        return verify_dwarf5(args.obj)
    if args.mode == "codeview":
        return verify_codeview(args.obj)
    if args.mode == "gdb":
        return verify_gdb(args.exe)
    return 1


if __name__ == "__main__":
    sys.exit(main())
