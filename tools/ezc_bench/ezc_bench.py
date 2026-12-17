#!/usr/bin/env python3
"""
ezc_bench - Cross-platform compiler & runtime benchmark utility for EzCompiler (ezc)
and EzProtector, with optional reference compiler comparison (GCC / LLVM Clang).

Measures:
  - Cold + hot compilation time
  - Longest compiler pass (via `ezc --time-passes`)
  - Cold + hot execution time
  - Binary size & output/checksum consistency
"""

import argparse
import json
import os
import platform
import re
import shutil
import statistics
import struct
import subprocess
import sys
import time
from collections import defaultdict
from pathlib import Path

PASS_TIME_RE = re.compile(r"^\[Time\]\s+([^:]+):\s+([0-9.]+)\s+ms(?:\s*\(.*\))?\s*$")
GCC_OPT_GEN_RE = re.compile(r"phase opt and generate\s*:\s*([0-9.]+)")
LLVM_PASS_TOTAL_RE = re.compile(r"Total Execution Time:\s*([0-9.]+)\s*seconds")
INST_STATS_RE = re.compile(r"^\[InstStats\]\s+([^:]+):\s+(\d+)\s*$")
OBJDUMP_INSN_RE = re.compile(r"^\s*[0-9a-fA-F]+:\s+(?:[0-9a-fA-F]{2}\s+)+\s*([a-zA-Z0-9_.]+)(?:\s+(.*))?$")


def format_size_kb_mb(num_bytes: int | None) -> str:
    if num_bytes is None:
        return "-"
    if num_bytes >= 1024 * 1024:
        return f"{num_bytes / (1024 * 1024):.2f} MB"
    return f"{num_bytes / 1024:.2f} KB"


def get_text_section_size(path: Path) -> int | None:
    if not path.exists():
        return None
    data = path.read_bytes()
    if len(data) < 20:
        return None

    # PE executable (MZ header)
    if data[:2] == b"MZ" and len(data) >= 0x40:
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if pe_off + 24 <= len(data) and data[pe_off : pe_off + 4] == b"PE\x00\x00":
            num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
            opt_hdr_size = struct.unpack_from("<H", data, pe_off + 20)[0]
            sec_off = pe_off + 24 + opt_hdr_size
            text_sum = 0
            found_text = False
            for i in range(num_sections):
                off = sec_off + i * 40
                if off + 40 > len(data):
                    break
                name = data[off : off + 8].split(b"\x00", 1)[0].decode("ascii", errors="ignore")
                if name == ".text" or name.startswith(".text."):
                    virt_size, _, raw_size = struct.unpack_from("<III", data, off + 8)
                    text_sum += virt_size if virt_size > 0 else raw_size
                    found_text = True
            return text_sum if found_text else None

    # ELF object / executable
    if data[:4] == b"\x7fELF" and len(data) >= 64 and data[4] == 2:  # ELF64
        e_shoff = struct.unpack_from("<Q", data, 40)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 58)
        if e_shoff and e_shstrndx < e_shnum and e_shoff + e_shnum * e_shentsize <= len(data):
            shstr_off = struct.unpack_from("<Q", data, e_shoff + e_shstrndx * e_shentsize + 24)[0]
            text_sum = 0
            found_text = False
            for i in range(e_shnum):
                off = e_shoff + i * e_shentsize
                sh_name = struct.unpack_from("<I", data, off)[0]
                sh_size = struct.unpack_from("<Q", data, off + 32)[0]
                end = data.find(b"\x00", shstr_off + sh_name)
                name = data[shstr_off + sh_name : end].decode("ascii", errors="ignore") if end != -1 else ""
                if name == ".text" or name.startswith(".text."):
                    text_sum += sh_size
                    found_text = True
            return text_sum if found_text else None

    # COFF object (.obj)
    machine, num_sections = struct.unpack_from("<HH", data, 0)
    if machine in (0x8664, 0x014C, 0xAA64) and 0 < num_sections < 256:
        opt_hdr_size = struct.unpack_from("<H", data, 16)[0]
        sec_off = 20 + opt_hdr_size
        text_sum = 0
        found_text = False
        for i in range(num_sections):
            off = sec_off + i * 40
            if off + 40 > len(data):
                break
            name = data[off : off + 8].split(b"\x00", 1)[0].decode("ascii", errors="ignore")
            if name == ".text" or name.startswith(".text."):
                _, _, raw_size = struct.unpack_from("<III", data, off + 8)
                text_sum += raw_size
                found_text = True
        return text_sum if found_text else None
    return None


def parse_inst_stats(output: str) -> dict[str, int]:
    stats: dict[str, int] = {}
    for line in output.splitlines():
        m = INST_STATS_RE.match(line.strip())
        if m:
            stats[m.group(1).strip()] = int(m.group(2))
    return stats


def collect_objdump_inst_stats(obj_path: Path) -> dict[str, int]:
    objdump = shutil.which("objdump") or shutil.which("llvm-objdump")
    if not objdump or not obj_path.exists():
        return {}
    p = subprocess.run([objdump, "-d", str(obj_path)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        return {}
    counts: dict[str, int] = defaultdict(int)
    total = 0
    for line in p.stdout.splitlines():
        m = OBJDUMP_INSN_RE.match(line)
        if not m:
            continue
        mnem = m.group(1).lower()
        ops = (m.group(2) or "").lower()
        if mnem in ("nop", "nopw", "nopl", "endbr64"):
            continue
        total += 1
        if mnem.startswith("call"):
            counts["Call"] += 1
        elif mnem.startswith("ret"):
            counts["Return"] += 1
        elif mnem == "jmp" or (mnem.startswith("j") and len(mnem) <= 5):
            counts["Branch"] += 1
        elif mnem.startswith(("cmp", "test", "ucomi", "comi")):
            counts["Compare"] += 1
        elif mnem in ("push", "pop"):
            counts["Store" if mnem == "push" else "Load"] += 1
        elif mnem.startswith(("mov", "lea", "vmov")):
            if "[" in ops or "(" in ops:
                parts = ops.split(",")
                if len(parts) >= 2 and ("[" in parts[0] or "(" in parts[0]):
                    counts["Store"] += 1
                else:
                    counts["Load"] += 1
            else:
                counts["Move"] += 1
        elif "[" in ops or "(" in ops:
            counts["Load"] += 1
        else:
            counts["ALU/Other"] += 1
    if total:
        counts["Total"] = total
    return dict(counts)


def find_ezc_bin(repo_root: Path, explicit: str | None) -> Path | None:
    if explicit:
        p = Path(explicit)
        return p if p.exists() else None
    exe_ext = ".exe" if platform.system().lower() == "windows" else ""
    candidates = [
        repo_root / "build" / "bin" / f"ezc{exe_ext}",
        repo_root / "build" / "win-relwithdebinfo" / "bin" / f"ezc{exe_ext}",
        repo_root / "build" / "linux-debug" / "bin" / f"ezc{exe_ext}",
    ]
    for c in candidates:
        if c.exists():
            return c
    which_ezc = shutil.which("ezc")
    return Path(which_ezc) if which_ezc else None


def resolve_ref_compilers(gcc_bin: str | None, clang_bin: str | None) -> tuple[list[tuple[str, str]], list[str]]:
    found: list[tuple[str, str]] = []
    missing: list[str] = []

    def _resolve(explicit: str | None, default_name: str) -> str | None:
        if explicit:
            p = Path(explicit)
            if p.exists():
                return str(p)
            w = shutil.which(explicit)
            return w
        return shutil.which(default_name)

    gcc_path = _resolve(gcc_bin, "gcc")
    if gcc_path:
        found.append(("gcc", gcc_path))
    else:
        missing.append("gcc")

    clang_path = _resolve(clang_bin, "clang")
    if clang_path:
        found.append(("clang", clang_path))
    else:
        missing.append("clang")

    return found, missing


def parse_ref_mebe_ms(compiler_name: str, output: str) -> float | None:
    if compiler_name == "gcc":
        m = GCC_OPT_GEN_RE.search(output)
        if m:
            return float(m.group(1)) * 1000.0
    elif compiler_name == "clang":
        totals = [float(m.group(1)) * 1000.0 for m in LLVM_PASS_TOTAL_RE.finditer(output)]
        if totals:
            return sum(totals)
    return None


def parse_pass_timings(output: str) -> list[dict]:
    totals: dict[str, float] = defaultdict(float)
    counts: dict[str, int] = defaultdict(int)
    for line in output.splitlines():
        m = PASS_TIME_RE.match(line.strip())
        if m:
            name = m.group(1).strip()
            ms = float(m.group(2))
            totals[name] += ms
            counts[name] += 1
    ranked = [
        {"name": name, "total_ms": round(totals[name], 3), "calls": counts[name]}
        for name in totals
    ]
    ranked.sort(key=lambda x: x["total_ms"], reverse=True)
    return ranked


def run_timed_subprocess(cmd: list[str], timeout: float = 30.0) -> tuple[int, float, str]:
    t0 = time.perf_counter()
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=timeout)
        dt_ms = (time.perf_counter() - t0) * 1000.0
        return p.returncode, dt_ms, p.stdout
    except subprocess.TimeoutExpired:
        dt_ms = (time.perf_counter() - t0) * 1000.0
        return -1, dt_ms, f"TIMEOUT after {timeout}s"


def measure_execution(exe_path: Path, hot_runs: int) -> dict:
    rc, cold_ms, cold_out = run_timed_subprocess([str(exe_path)])
    if rc != 0:
        return {
            "passed": False,
            "rc": rc,
            "cold_ms": round(cold_ms, 2),
            "error": cold_out.strip()[:300],
        }

    hot_times: list[float] = []
    last_out = cold_out.strip()
    for _ in range(hot_runs):
        rc_h, dt_ms, out_h = run_timed_subprocess([str(exe_path)])
        if rc_h != 0:
            return {
                "passed": False,
                "rc": rc_h,
                "cold_ms": round(cold_ms, 2),
                "error": out_h.strip()[:300],
            }
        hot_times.append(dt_ms)
        last_out = out_h.strip()

    return {
        "passed": True,
        "rc": 0,
        "cold_ms": round(cold_ms, 2),
        "hot_median_ms": round(statistics.median(hot_times), 2) if hot_times else round(cold_ms, 2),
        "hot_min_ms": round(min(hot_times), 2) if hot_times else round(cold_ms, 2),
        "hot_max_ms": round(max(hot_times), 2) if hot_times else round(cold_ms, 2),
        "output": last_out,
    }


def benchmark_ezc(
    ezc_bin: Path,
    source: Path,
    out_exe: Path,
    opt: str,
    jobs: int,
    protect_profile: str,
    hot_compile_runs: int,
    hot_exec_runs: int,
    top_passes_k: int,
) -> dict:
    cmd = [
        str(ezc_bin),
        "--hosted",
        f"-{opt}",
        "-j", str(jobs),
        "--time-passes",
        "--inst-stats",
        "--diag-level", "error",
    ]
    out_obj: Path | None = None
    ez_ld_bin: Path | None = None
    if protect_profile != "none":
        cmd.extend(["--ezprot-profile", protect_profile, str(source), "-o", str(out_exe)])
    else:
        out_obj = out_exe.with_suffix(".obj" if platform.system().lower() == "windows" else ".o")
        cmd.extend([str(source), "-o", str(out_obj)])
        exe_ext = ".exe" if platform.system().lower() == "windows" else ""
        cand_ld = ezc_bin.parent / f"ez-ld{exe_ext}"
        ez_ld_bin = cand_ld if cand_ld.exists() else Path(shutil.which("ez-ld") or "ez-ld")

    label = f"ezc -{opt} -j{jobs}" + (f" ({protect_profile})" if protect_profile != "none" else "")
    rc, cold_compile_ms, cold_out = run_timed_subprocess(cmd)
    if rc != 0:
        return {
            "label": label,
            "compiler": "ezc",
            "opt": f"-{opt}",
            "jobs": jobs,
            "protect": protect_profile,
            "compiled": False,
            "rc": rc,
            "cold_compile_ms": round(cold_compile_ms, 2),
            "error": cold_out.strip()[:400],
        }

    passes = parse_pass_timings(cold_out)
    cold_mebe_ms = sum(p["total_ms"] for p in passes)
    longest_pass = passes[0] if passes else None
    inst_stats = parse_inst_stats(cold_out)

    cold_link_ms = 0.0
    if out_obj is not None and ez_ld_bin is not None:
        link_cmd = [str(ez_ld_bin), "-o", str(out_exe), "--hosted", str(out_obj)]
        rc_l, cold_link_ms, link_out = run_timed_subprocess(link_cmd)
        if rc_l != 0:
            return {
                "label": label,
                "compiler": "ezc",
                "opt": f"-{opt}",
                "jobs": jobs,
                "protect": protect_profile,
                "compiled": False,
                "rc": rc_l,
                "cold_compile_ms": round(cold_compile_ms + cold_link_ms, 2),
                "error": f"ez-ld failed: {link_out.strip()[:300]}",
            }

    hot_compile_times: list[float] = []
    hot_mebe_times: list[float] = []
    hot_link_times: list[float] = []
    for _ in range(hot_compile_runs):
        rc_h, dt_h, out_h = run_timed_subprocess(cmd)
        if rc_h != 0:
            break
        hot_compile_times.append(dt_h)
        h_passes = parse_pass_timings(out_h)
        if h_passes:
            hot_mebe_times.append(sum(p["total_ms"] for p in h_passes))
        if out_obj is not None and ez_ld_bin is not None:
            rc_lh, dt_lh, _ = run_timed_subprocess([str(ez_ld_bin), "-o", str(out_exe), "--hosted", str(out_obj)])
            if rc_lh == 0:
                hot_link_times.append(dt_lh)

    hot_comp_med = statistics.median(hot_compile_times) if hot_compile_times else cold_compile_ms
    hot_mebe_med = statistics.median(hot_mebe_times) if hot_mebe_times else cold_mebe_ms
    hot_link_med = statistics.median(hot_link_times) if hot_link_times else cold_link_ms
    exe_bytes = out_exe.stat().st_size if out_exe.exists() else 0
    obj_text_bytes = get_text_section_size(out_obj) if out_obj is not None else None
    exe_text_bytes = get_text_section_size(out_exe)
    exec_res = measure_execution(out_exe, hot_exec_runs)

    return {
        "label": label,
        "compiler": "ezc",
        "opt": f"-{opt}",
        "jobs": jobs,
        "protect": protect_profile,
        "compiled": True,
        "cold_compile_ms": round(cold_compile_ms + cold_link_ms, 2),
        "hot_compile_median_ms": round(hot_comp_med + hot_link_med, 2),
        "hot_mebe_ms": round(hot_mebe_med, 2),
        "hot_ezc_ms": round(hot_comp_med, 2),
        "hot_link_ms": round(hot_link_med, 2),
        "hot_compile_min_ms": round(min(hot_compile_times), 2) if hot_compile_times else round(cold_compile_ms, 2),
        "longest_pass": longest_pass,
        "top_passes": passes[:top_passes_k],
        "inst_stats": inst_stats,
        "obj_text_bytes": obj_text_bytes,
        "exe_text_bytes": exe_text_bytes,
        "exe_bytes": exe_bytes,
        "exec": exec_res,
    }


def benchmark_ref(
    name: str,
    cc_bin: str,
    source: Path,
    out_exe: Path,
    opt: str,
    is_windows: bool,
    hot_compile_runs: int,
    hot_exec_runs: int,
) -> dict:
    out_obj = out_exe.with_suffix(".obj" if is_windows else ".o")
    compile_cmd = [cc_bin, f"-{opt}", "-ftime-report", "-c", str(source), "-o", str(out_obj)]
    link_cmd = [cc_bin, str(out_obj), "-o", str(out_exe)]
    if not is_windows:
        link_cmd.append("-lm")

    label = f"{name} -{opt}"
    rc, cold_c_ms, cold_c_out = run_timed_subprocess(compile_cmd)
    cold_mebe_ms = parse_ref_mebe_ms(name, cold_c_out) if rc == 0 else None
    if rc == 0:
        rc, cold_l_ms, link_out = run_timed_subprocess(link_cmd)
        cold_out = link_out
    else:
        cold_l_ms = 0.0
        cold_out = cold_c_out
    cold_compile_ms = cold_c_ms + cold_l_ms
    if rc != 0:
        return {
            "label": label,
            "compiler": name,
            "opt": f"-{opt}",
            "compiled": False,
            "rc": rc,
            "cold_compile_ms": round(cold_compile_ms, 2),
            "error": cold_out.strip()[:400],
        }

    hot_compile_times: list[float] = []
    hot_c_only_times: list[float] = []
    hot_mebe_times: list[float] = []
    hot_link_times: list[float] = []
    for _ in range(hot_compile_runs):
        rc_c, dt_c, out_c = run_timed_subprocess(compile_cmd)
        if rc_c != 0:
            break
        mebe = parse_ref_mebe_ms(name, out_c)
        if mebe is not None:
            hot_mebe_times.append(mebe)
        rc_l, dt_l, _ = run_timed_subprocess(link_cmd)
        if rc_l != 0:
            break
        hot_c_only_times.append(dt_c)
        hot_link_times.append(dt_l)
        hot_compile_times.append(dt_c + dt_l)

    obj_text_bytes = get_text_section_size(out_obj)
    exe_text_bytes = get_text_section_size(out_exe)
    inst_stats = collect_objdump_inst_stats(out_obj)
    exe_bytes = out_exe.stat().st_size if out_exe.exists() else 0
    exec_res = measure_execution(out_exe, hot_exec_runs)

    return {
        "label": label,
        "compiler": name,
        "opt": f"-{opt}",
        "compiled": True,
        "cold_compile_ms": round(cold_compile_ms, 2),
        "hot_compile_median_ms": round(statistics.median(hot_compile_times), 2) if hot_compile_times else round(cold_compile_ms, 2),
        "hot_mebe_ms": round(statistics.median(hot_mebe_times), 2) if hot_mebe_times else (round(cold_mebe_ms, 2) if cold_mebe_ms is not None else None),
        "hot_compile_only_ms": round(statistics.median(hot_c_only_times), 2) if hot_c_only_times else round(cold_c_ms, 2),
        "hot_link_ms": round(statistics.median(hot_link_times), 2) if hot_link_times else round(cold_l_ms, 2),
        "hot_compile_min_ms": round(min(hot_compile_times), 2) if hot_compile_times else round(cold_compile_ms, 2),
        "longest_pass": None,
        "inst_stats": inst_stats,
        "obj_text_bytes": obj_text_bytes,
        "exe_text_bytes": exe_text_bytes,
        "exe_bytes": exe_bytes,
        "exec": exec_res,
    }


def main() -> int:
    script_dir = Path(__file__).resolve().parent
    repo_root = script_dir.parent.parent
    is_windows = platform.system().lower() == "windows"
    exe_ext = ".exe" if is_windows else ""

    parser = argparse.ArgumentParser(description="EzCompiler / EzProtector Benchmark Utility")
    parser.add_argument("--source", default=str(script_dir / "bench_workload.c"), help="C source file to benchmark")
    parser.add_argument("--ezc-bin", default=None, help="Path to ezc / ezc.exe")
    parser.add_argument("--opts", default="O0,O1,O2", help="Comma-separated optimization levels (default: O0,O1,O2)")
    parser.add_argument("--protect-profiles", default="none", help="Comma-separated EzProtector profiles (default: none)")
    parser.add_argument("--jobs", default="1", help="Comma-separated -j worker counts (default: 1)")
    parser.add_argument("--hot-compile-runs", type=int, default=3, help="Hot compile runs after cold run (default: 3)")
    parser.add_argument("--hot-exec-runs", type=int, default=5, help="Hot execution runs after cold run (default: 5)")
    parser.add_argument("--compare", action="store_true", help="Compare against installed GCC and/or LLVM Clang")
    parser.add_argument("--gcc-bin", default=None, help="Explicit path to gcc")
    parser.add_argument("--clang-bin", default=None, help="Explicit path to clang")
    parser.add_argument("--top-passes", type=int, default=5, help="Number of slowest passes to display (default: 5)")
    parser.add_argument("--work-dir", default=str(repo_root / "build" / "ezc_bench"), help="Output directory")
    parser.add_argument("--json-out", default=None, help="Write JSON report to this path")
    args = parser.parse_args()

    source = Path(args.source)
    if not source.exists():
        print(f"[ERROR] Source file not found: {source}", file=sys.stderr)
        return 2

    ezc_bin = find_ezc_bin(repo_root, args.ezc_bin)
    if not ezc_bin:
        print("[ERROR] ezc binary not found. Pass --ezc-bin <path>.", file=sys.stderr)
        return 2

    ref_compilers: list[tuple[str, str]] = []
    if args.compare:
        ref_compilers, missing = resolve_ref_compilers(args.gcc_bin, args.clang_bin)
        if not ref_compilers:
            print("[ERROR] --compare requested, but neither GCC nor LLVM/Clang was found in PATH.", file=sys.stderr)
            return 2
        if missing:
            print(f"[INFO] Reference compiler(s) not found and omitted: {', '.join(missing)}")

    work_dir = Path(args.work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)

    opts = [o.strip().lstrip("-") for o in args.opts.split(",") if o.strip()]
    profiles = [p.strip() for p in args.protect_profiles.split(",") if p.strip()]
    jobs_list = [int(j.strip()) for j in args.jobs.split(",") if j.strip()]

    results: list[dict] = []
    all_passed = True

    print(f"=== ezc_bench ({platform.system()}) ===")
    print(f"Source : {source}")
    print(f"ezc    : {ezc_bin}")
    if ref_compilers:
        print("Refs   : " + ", ".join(f"{n} ({p})" for n, p in ref_compilers))
    print()

    for opt in opts:
        for jobs in jobs_list:
            for profile in profiles:
                out_exe = work_dir / f"bench_ezc_{opt}_j{jobs}_{profile}{exe_ext}"
                res = benchmark_ezc(
                    ezc_bin, source, out_exe, opt, jobs, profile,
                    args.hot_compile_runs, args.hot_exec_runs, args.top_passes,
                )
                results.append(res)
                if not res.get("compiled") or not res.get("exec", {}).get("passed"):
                    all_passed = False

    for name, cc_bin in ref_compilers:
        for opt in opts:
            out_exe = work_dir / f"bench_{name}_{opt}{exe_ext}"
            res = benchmark_ref(
                name, cc_bin, source, out_exe, opt, is_windows,
                args.hot_compile_runs, args.hot_exec_runs,
            )
            results.append(res)
            if not res.get("compiled") or not res.get("exec", {}).get("passed"):
                all_passed = False

    # Print summary table
    header = (
        f"{'Config':<22} | {'ME+BE Comp':>10} | {'Link':>8} | "
        f"{'Longest Pass':<28} | {'Cold Run':>9} | {'Hot Run':>9} | {'.text(obj)':>10} | {'.text(exe)':>10} | {'Status':<6}"
    )
    print(header)
    print("-" * len(header))
    for r in results:
        if not r.get("compiled"):
            print(f"{r['label']:<22} | {r['cold_compile_ms']:>8.1f}ms | {'-':>8} | {'-':<28} | {'-':>9} | {'-':>9} | {'-':>10} | {'-':>10} | FAIL")
            continue
        lp = r.get("longest_pass")
        lp_str = f"{lp['name']} ({lp['total_ms']:.1f}ms)" if lp else "-"
        if len(lp_str) > 28:
            lp_str = lp_str[:25] + "..."
        ex = r["exec"]
        status = "PASS" if ex.get("passed") else "FAIL"
        mebe_v = r.get("hot_mebe_ms")
        mebe_s = f"{mebe_v:.1f}ms" if mebe_v is not None else "-"
        link_s = f"{r.get('hot_link_ms', 0):.1f}ms"
        cold_r = f"{ex['cold_ms']:.2f}ms"
        hot_r = f"{ex.get('hot_median_ms', ex['cold_ms']):.2f}ms"
        obj_t = format_size_kb_mb(r.get("obj_text_bytes"))
        exe_t = format_size_kb_mb(r.get("exe_text_bytes"))
        print(
            f"{r['label']:<22} | {mebe_s:>10} | {link_s:>8} | "
            f"{lp_str:<28} | {cold_r:>9} | {hot_r:>9} | {obj_t:>10} | {exe_t:>10} | {status:<6}"
        )

    # Print compile vs link split for ezc and reference compilers
    print("\n=== Compile vs Link Split (hot median) ===")
    for r in results:
        if not r.get("compiled"):
            continue
        if r.get("compiler") == "ezc":
            print(f"  {r['label']}: ME+BE={r.get('hot_mebe_ms', 0):.1f}ms, ezc_total={r.get('hot_ezc_ms', 0):.1f}ms, ez-ld={r.get('hot_link_ms', 0):.1f}ms")
        elif "hot_compile_only_ms" in r:
            mebe_v = r.get("hot_mebe_ms")
            mebe_part = f"ME+BE={mebe_v:.1f}ms, " if mebe_v is not None else ""
            print(f"  {r['label']}: {mebe_part}{r['compiler']} -c={r.get('hot_compile_only_ms', 0):.1f}ms, link={r.get('hot_link_ms', 0):.1f}ms")

    # Print top passes per ezc config
    print("\n=== Top Slowest Passes (ezc) ===")
    for r in results:
        if r.get("compiler") == "ezc" and r.get("top_passes"):
            passes_str = ", ".join(f"{p['name']}={p['total_ms']:.2f}ms ({p['calls']}x)" for p in r["top_passes"])
            print(f"  {r['label']}: {passes_str}")

    # Print produced instruction kinds
    print("\n=== Produced Instruction Kinds ===")
    for r in results:
        stats = r.get("inst_stats")
        if stats:
            total = stats.get("Total", 0)
            parts = [f"{k}={v}" for k, v in sorted(stats.items(), key=lambda kv: (-kv[1], kv[0])) if k != "Total"]
            print(f"  {r['label']}: Total={total} | " + ", ".join(parts))

    if args.json_out:
        out_p = Path(args.json_out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps({"all_passed": all_passed, "results": results}, indent=2), encoding="utf-8")

    return 0 if all_passed else 1


if __name__ == "__main__":
    sys.exit(main())
