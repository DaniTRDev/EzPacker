#!/usr/bin/env python3
"""
Cross-platform SQLite Amalgamation Compilation, Verification & Benchmark Harness for EzCompiler (ezc).

Verifies that `ezc` cleanly compiles the SQLite C amalgamation (`sqlite3.c`) across optimization
levels (-O0, -O1, -O2) and worker thread counts (-j 1..N), checks deterministic bit-for-bit object
equality across parallel worker counts, optionally links & executes `sqlite_harness_driver.c` to
verify runtime correctness, and compares compile time, runtime, and binary size against GCC/Clang.
"""

import argparse
import glob
import hashlib
import json
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def measure_sections(obj_path: Path, size_bin: str | None) -> dict:
    if not size_bin or not obj_path.exists():
        return {}
    p = subprocess.run([size_bin, str(obj_path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode != 0:
        return {}
    lines = p.stdout.strip().splitlines()
    if len(lines) < 2:
        return {}
    parts = lines[1].split()
    if len(parts) < 4:
        return {}
    return {
        "text": int(parts[0]),
        "data": int(parts[1]),
        "bss": int(parts[2]),
        "dec": int(parts[3]),
    }


def find_sqlite_dir(repo_root: Path, explicit: str | None) -> Path | None:
    if explicit:
        p = Path(explicit)
        if (p / "sqlite3.c").exists() and (p / "sqlite3.h").exists():
            return p
        return None
    candidates = sorted(glob.glob(str(repo_root / "build" / "sqlite" / "sqlite-amalgamation-*")), reverse=True)
    for c in candidates:
        p = Path(c)
        if (p / "sqlite3.c").exists() and (p / "sqlite3.h").exists():
            return p
    return None


def get_sqlite_defines(is_windows: bool) -> list[str]:
    defs = ["SQLITE_THREADSAFE=0", "SQLITE_OMIT_LOAD_EXTENSION"]
    if is_windows:
        defs = ["SQLITE_OS_OTHER=1", "SQLITE_DISABLE_INTRINSIC=1"] + defs
    return defs


def compile_with_ezc(ezc_bin: Path, sqlite_c: Path, out_obj: Path, opt: str, jobs: int, is_windows: bool) -> tuple[int, float, str]:
    cmd = [
        str(ezc_bin),
        "--hosted",
        f"-{opt}",
        "-j", str(jobs),
        "--diag-level", "error",
    ]
    for d in get_sqlite_defines(is_windows):
        cmd.extend(["-D", d])
    cmd.extend([str(sqlite_c), "-o", str(out_obj)])
    t0 = time.perf_counter()
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    dt = time.perf_counter() - t0
    return p.returncode, dt, p.stdout


def compile_with_ref(ref_cc: str, sqlite_c: Path, out_obj: Path, opt: str, is_windows: bool) -> tuple[int, float, str]:
    cmd = [ref_cc, f"-{opt}", "-c"]
    for d in get_sqlite_defines(is_windows):
        cmd.append(f"-D{d}")
    cmd.extend([str(sqlite_c), "-o", str(out_obj)])
    t0 = time.perf_counter()
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    dt = time.perf_counter() - t0
    return p.returncode, dt, p.stdout


def link_and_run_driver(
    ref_cc: str,
    driver_c: Path,
    sqlite_dir: Path,
    sqlite_obj: Path,
    out_exe: Path,
    is_windows: bool,
    iters: int,
    trials: int,
) -> dict:
    cmd = [ref_cc, "-O2", "-I", str(sqlite_dir), str(driver_c), str(sqlite_obj), "-o", str(out_exe)]
    if not is_windows:
        cmd.extend(["-lm", "-ldl"])
    lp = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if lp.returncode != 0:
        return {"linked": False, "passed": False, "error": lp.stdout[:400]}

    exe_bytes = out_exe.stat().st_size if out_exe.exists() else 0
    # Warmup
    wp = subprocess.run([str(out_exe), "--iters", str(iters)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if wp.returncode != 0:
        return {"linked": True, "passed": False, "exe_bytes": exe_bytes, "error": wp.stdout.strip()}

    times_ms = []
    last_out = wp.stdout.strip()
    for _ in range(trials):
        rp = subprocess.run([str(out_exe), "--iters", str(iters)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        last_out = rp.stdout.strip()
        if rp.returncode != 0:
            return {"linked": True, "passed": False, "exe_bytes": exe_bytes, "error": last_out}
        m = re.search(r"time=([0-9.]+)\s+ms", last_out)
        if m:
            times_ms.append(float(m.group(1)))

    return {
        "linked": True,
        "passed": True,
        "exe_bytes": exe_bytes,
        "median_ms": round(statistics.median(times_ms), 2) if times_ms else None,
        "min_ms": round(min(times_ms), 2) if times_ms else None,
        "output": last_out,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="EzCompiler SQLite Amalgamation Test & Benchmark Harness")
    parser.add_argument("--ezc-bin", required=True, help="Path to ezc / ezc.exe")
    parser.add_argument("--sqlite-dir", default=None, help="Directory containing sqlite3.c and sqlite3.h")
    parser.add_argument("--work-dir", default=None, help="Output directory for compiled objects and binaries")
    parser.add_argument("--opts", default="O0,O1,O2", help="Comma-separated optimization levels (default: O0,O1,O2)")
    parser.add_argument("--jobs", default="1,4", help="Comma-separated -j worker counts (default: 1,4)")
    parser.add_argument("--ref-compiler", default=None, help="Reference C compiler (gcc/clang) for linking and comparison")
    parser.add_argument("--size-bin", default=None, help="Path to GNU/LLVM size utility")
    parser.add_argument("--link-and-run", action="store_true", help="Link sqlite_harness_driver.c and run verification + timing")
    parser.add_argument("--compare", action="store_true", help="Also compile and benchmark with --ref-compiler")
    parser.add_argument("--verify-determinism", action="store_true", help="Assert bit-for-bit identical objects across -j counts")
    parser.add_argument("--iters", type=int, default=100000, help="Driver benchmark iterations (default: 100000)")
    parser.add_argument("--trials", type=int, default=3, help="Number of timed runtime trials (default: 3)")
    parser.add_argument("--json-out", default=None, help="Write full JSON report to this path")
    args = parser.parse_args()

    script_dir = Path(__file__).resolve().parent
    repo_root = script_dir.parent.parent
    is_windows = platform.system().lower() == "windows"
    ext = "obj" if is_windows else "o"
    exe_ext = ".exe" if is_windows else ""

    ezc_bin = Path(args.ezc_bin)
    if not ezc_bin.exists():
        print(f"[ERROR] ezc binary not found: {ezc_bin}", file=sys.stderr)
        return 2

    sqlite_dir = find_sqlite_dir(repo_root, args.sqlite_dir)
    if not sqlite_dir:
        print("[ERROR] SQLite amalgamation (sqlite3.c / sqlite3.h) not found. Pass --sqlite-dir <path>.", file=sys.stderr)
        return 2

    sqlite_c = sqlite_dir / "sqlite3.c"
    driver_c = script_dir / "sqlite_harness_driver.c"
    work_dir = Path(args.work_dir) if args.work_dir else (repo_root / "build" / "sqlite_harness")
    work_dir.mkdir(parents=True, exist_ok=True)

    ref_cc = args.ref_compiler or shutil.which("gcc") or shutil.which("clang")
    size_bin = args.size_bin or shutil.which("size")
    opts = [o.strip().lstrip("-") for o in args.opts.split(",") if o.strip()]
    jobs_list = [int(j.strip()) for j in args.jobs.split(",") if j.strip()]

    report = {
        "host": platform.platform(),
        "ezc_bin": str(ezc_bin),
        "sqlite_c": str(sqlite_c),
        "ref_compiler": ref_cc,
        "ezc_results": [],
        "ref_results": [],
        "determinism_ok": True,
        "all_passed": True,
    }

    print(f"=== SQLite Amalgamation Harness ({platform.system()}) ===")
    print(f"ezc    : {ezc_bin}")
    print(f"sqlite : {sqlite_c}")
    print(f"opts   : {opts} | jobs: {jobs_list}")
    print()

    for opt in opts:
        hashes = {}
        best_obj = None
        for jobs in jobs_list:
            out_obj = work_dir / f"sqlite3_ezc_{opt}_j{jobs}.{ext}"
            rc, dt, out = compile_with_ezc(ezc_bin, sqlite_c, out_obj, opt, jobs, is_windows)
            obj_bytes = out_obj.stat().st_size if rc == 0 and out_obj.exists() else 0
            secs = measure_sections(out_obj, size_bin) if rc == 0 else {}
            digest = sha256_file(out_obj) if rc == 0 and obj_bytes > 0 else ""
            if rc == 0:
                hashes[jobs] = digest
                best_obj = out_obj
            else:
                report["all_passed"] = False

            entry = {
                "compiler": "ezc",
                "opt": f"-{opt}",
                "jobs": jobs,
                "rc": rc,
                "compile_s": round(dt, 3),
                "obj_bytes": obj_bytes,
                "sections": secs,
                "sha256": digest,
            }
            report["ezc_results"].append(entry)
            status = "OK" if rc == 0 else f"FAIL({rc})"
            text_b = secs.get("text", 0)
            print(f"ezc -{opt} -j{jobs}: {status:7s} | compile={dt:6.3f}s | obj={obj_bytes:10,d}B | .text={text_b:10,d}B", flush=True)
            if rc != 0 and out.strip():
                print("  " + "\n  ".join(out.strip().splitlines()[:8]), flush=True)

        if args.verify_determinism and len(hashes) >= 2:
            unique = set(hashes.values())
            if len(unique) != 1:
                report["determinism_ok"] = False
                report["all_passed"] = False
                print(f"[FAIL] Determinism mismatch for -{opt}: {hashes}", file=sys.stderr)
            else:
                print(f"[OK]   Determinism verified for -{opt} across -j {list(hashes.keys())} (sha256={next(iter(unique))[:16]}...)")

        if args.link_and_run and best_obj and ref_cc:
            exe = work_dir / f"sqlite_driver_ezc_{opt}{exe_ext}"
            rt = link_and_run_driver(ref_cc, driver_c, sqlite_dir, best_obj, exe, is_windows, args.iters, args.trials)
            report["ezc_results"][-1]["runtime"] = rt
            if rt.get("passed"):
                print(f"  [RUN] ezc -{opt}: PASS | exe={rt['exe_bytes']:,}B | median={rt['median_ms']} ms (min={rt['min_ms']} ms)", flush=True)
            else:
                report["all_passed"] = False
                print(f"  [RUN] ezc -{opt}: FAIL | {rt.get('error', '')}", flush=True)

    if args.compare and ref_cc:
        print()
        for opt in opts:
            out_obj = work_dir / f"sqlite3_ref_{opt}.{ext}"
            rc, dt, out = compile_with_ref(ref_cc, sqlite_c, out_obj, opt, is_windows)
            obj_bytes = out_obj.stat().st_size if rc == 0 and out_obj.exists() else 0
            secs = measure_sections(out_obj, size_bin) if rc == 0 else {}
            entry = {
                "compiler": os.path.basename(ref_cc),
                "opt": f"-{opt}",
                "jobs": 1,
                "rc": rc,
                "compile_s": round(dt, 3),
                "obj_bytes": obj_bytes,
                "sections": secs,
            }
            if args.link_and_run and rc == 0:
                exe = work_dir / f"sqlite_driver_ref_{opt}{exe_ext}"
                rt = link_and_run_driver(ref_cc, driver_c, sqlite_dir, out_obj, exe, is_windows, args.iters, args.trials)
                entry["runtime"] = rt
            report["ref_results"].append(entry)
            text_b = secs.get("text", 0)
            rt_str = ""
            if "runtime" in entry and entry["runtime"].get("passed"):
                rt_str = f" | median={entry['runtime']['median_ms']} ms"
            print(f"{os.path.basename(ref_cc)} -{opt}: {'OK' if rc == 0 else 'FAIL':7s} | compile={dt:6.3f}s | obj={obj_bytes:10,d}B | .text={text_b:10,d}B{rt_str}", flush=True)

    if args.json_out:
        out_p = Path(args.json_out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(report, indent=2), encoding="utf-8")

    print()
    print("RESULT:", "PASS" if report["all_passed"] else "FAIL")
    return 0 if report["all_passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
