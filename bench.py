#!/usr/bin/env python3
"""Benchmark script for fastbf (JIT vs AOT compile vs AOT run)."""

from __future__ import annotations

import argparse
import os
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path


DEFAULT_BIN_CANDIDATES = (
    Path("build/mingw/x86_64/release/fastbf.exe"),
    Path("build/windows/x64/release/fastbf.exe"),
    Path("build/linux/x86_64/release/fastbf"),
    Path("build/macosx/arm64/release/fastbf"),
)


def find_default_bin() -> Path:
    for candidate in DEFAULT_BIN_CANDIDATES:
        if candidate.is_file():
            return candidate
    return DEFAULT_BIN_CANDIDATES[0]


def time_command(cmd: list[str], stdin_data: bytes = b"") -> tuple[float, int]:
    start = time.perf_counter()
    result = subprocess.run(
        cmd,
        input=stdin_data,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        check=False,
    )
    elapsed = time.perf_counter() - start
    if result.returncode != 0:
        err = result.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(f"Command failed ({result.returncode}): {' '.join(cmd)}\n{err}")
    return elapsed, result.returncode


def capture_stdout(cmd: list[str], stdin_data: bytes = b"") -> bytes:
    result = subprocess.run(
        cmd,
        input=stdin_data,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if result.returncode != 0:
        err = result.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(f"Command failed ({result.returncode}): {' '.join(cmd)}\n{err}")
    return result.stdout


def format_stats(label: str, times: list[float]) -> str:
    return (
        f"{label:<14} "
        f"min {min(times):.3f}s | "
        f"med {statistics.median(times):.3f}s | "
        f"avg {statistics.mean(times):.3f}s | "
        f"max {max(times):.3f}s"
    )


def run_phase(
    label: str,
    cmd: list[str],
    runs: int,
    warmup: int,
    stdin_data: bytes = b"",
) -> list[float]:
    print(f"[{label}] warmup={warmup}, runs={runs}")
    for i in range(warmup):
        t, _ = time_command(cmd, stdin_data)
        print(f"  warmup {i + 1}/{warmup}: {t:.3f}s")

    times: list[float] = []
    for i in range(runs):
        t, _ = time_command(cmd, stdin_data)
        times.append(t)
        print(f"  run    {i + 1}/{runs}: {t:.3f}s")
    return times


def find_bf_files(directory: Path) -> list[Path]:
    return sorted(
        p for p in directory.iterdir()
        if p.is_file() and p.suffix.lower() in {".bf", ".b"}
    )


def run_single(
    bf_file: Path,
    bin_path: str,
    runs: int,
    warmup: int,
    extra_flags: list[str],
    verify: bool,
    no_output: bool,
    keep: bool,
    stdin_data: bytes,
) -> tuple[str, list[float], list[float], list[float], bool | None]:
    suffix = ".exe" if os.name == "nt" else ""
    temp_dir = Path(tempfile.mkdtemp(prefix="fastbf_bench_"))
    aot_exe = temp_dir / f"{bf_file.stem}{suffix}"

    bf_path = str(bf_file.resolve())
    jit_cmd = [bin_path, *extra_flags, bf_path]
    compile_cmd = [bin_path, *extra_flags, "-c", "-o", str(aot_exe), bf_path]
    aot_run_cmd = [str(aot_exe)]

    print(f"\n=== {bf_file} ===")
    try:
        jit_times = run_phase("JIT", jit_cmd, runs, warmup, stdin_data)
        compile_times = run_phase("AOT compile", compile_cmd, runs, warmup)
        aot_run_times = run_phase("AOT run", aot_run_cmd, runs, warmup, stdin_data)

        verified: bool | None = None
        if verify and not no_output:
            jit_out = capture_stdout(jit_cmd, stdin_data)
            aot_out = capture_stdout(aot_run_cmd, stdin_data)
            expected_path = bf_file.with_name(bf_file.name + ".out")
            if jit_out != aot_out:
                verified = False
                status = "MISMATCH between JIT and AOT output!"
            elif expected_path.is_file():
                expected = expected_path.read_bytes().replace(b"\r\n", b"\n")
                actual = jit_out.replace(b"\r\n", b"\n")
                verified = actual == expected
                status = "OK (JIT == AOT == .out)" if verified else f"MISMATCH against {expected_path.name}!"
            else:
                verified = True
                status = "OK (JIT == AOT stdout)"
            print(f"[VERIFY] {status}")

        print(format_stats("JIT", jit_times))
        print(format_stats("AOT compile", compile_times))
        print(format_stats("AOT run", aot_run_times))

        if keep:
            print(f"Kept AOT binary: {aot_exe}")

        return str(bf_file), jit_times, compile_times, aot_run_times, verified
    finally:
        if not keep:
            try:
                if aot_exe.exists():
                    aot_exe.unlink()
                temp_dir.rmdir()
            except OSError:
                pass


def main() -> int:
    parser = argparse.ArgumentParser(description="Benchmark fastbf JIT and AOT (-c) modes.")
    parser.add_argument(
        "bf_file",
        nargs="?",
        type=Path,
        default=None,
        help="Path to Brainfuck source file or directory (omit when using --all)",
    )
    parser.add_argument(
        "--all",
        action="store_true",
        help="Benchmark all *.bf files in samples/ (or in the given directory)",
    )
    parser.add_argument("--bin", dest="fastbf_bin", type=Path, default=find_default_bin(), help="Path to fastbf executable")
    parser.add_argument("-n", "--runs", type=int, default=5, help="Number of timed runs per phase (default: 5)")
    parser.add_argument("-w", "--warmup", type=int, default=1, help="Number of warmup runs per phase (default: 1)")
    parser.add_argument("-q", "--no-output", action="store_true", help="Pass -q to fastbf")
    parser.add_argument("--verify", action="store_true", help="Verify JIT and AOT stdout match")
    parser.add_argument("--keep", action="store_true", help="Keep compiled AOT executable")
    parser.add_argument("--stdin-file", type=Path, default=None, help="Optional file to pipe into stdin")
    args = parser.parse_args()

    if not args.fastbf_bin.is_file():
        print(f"Error: fastbf binary not found: {args.fastbf_bin}", file=sys.stderr)
        return 1

    if args.all:
        target_dir = args.bf_file if args.bf_file is not None else Path("samples")
        if not target_dir.is_dir():
            print(f"Error: directory not found: {target_dir}", file=sys.stderr)
            return 1
        bf_files = find_bf_files(target_dir)
        if not bf_files:
            print(f"Error: no *.bf or *.b files found in {target_dir}", file=sys.stderr)
            return 1
    else:
        if args.bf_file is None:
            parser.error("bf_file is required unless --all is specified")
        if args.bf_file.is_dir():
            bf_files = find_bf_files(args.bf_file)
            if not bf_files:
                print(f"Error: no *.bf or *.b files found in {args.bf_file}", file=sys.stderr)
                return 1
        elif args.bf_file.is_file():
            bf_files = [args.bf_file]
        else:
            print(f"Error: Brainfuck file not found: {args.bf_file}", file=sys.stderr)
            return 1

    explicit_stdin_data = args.stdin_file.read_bytes() if args.stdin_file else None
    bin_path = str(args.fastbf_bin.resolve())
    extra_flags = ["-q"] if args.no_output else []

    results: list[tuple[str, list[float], list[float], list[float], bool | None]] = []
    has_mismatch = False

    for bf_file in bf_files:
        if explicit_stdin_data is not None:
            stdin_data = explicit_stdin_data
        else:
            auto_in = bf_file.with_name(bf_file.name + ".in")
            stdin_data = auto_in.read_bytes() if auto_in.is_file() else b""
        res = run_single(
            bf_file=bf_file,
            bin_path=bin_path,
            runs=args.runs,
            warmup=args.warmup,
            extra_flags=extra_flags,
            verify=args.verify,
            no_output=args.no_output,
            keep=args.keep,
            stdin_data=stdin_data,
        )
        results.append(res)
        if res[4] is False:
            has_mismatch = True

    if len(results) > 1:
        print("\n=== All Summary (median) ===")
        name_width = max(len(name) for name, *_ in results)
        header = f"{'File':<{name_width}} | {'JIT':>8} | {'Compile':>8} | {'AOT run':>8}"
        if args.verify and not args.no_output:
            header += " | Verify"
        print(header)
        print("-" * len(header))
        for name, jit_t, comp_t, aot_t, verified in results:
            row = (
                f"{name:<{name_width}} | "
                f"{statistics.median(jit_t):>7.3f}s | "
                f"{statistics.median(comp_t):>7.3f}s | "
                f"{statistics.median(aot_t):>7.3f}s"
            )
            if args.verify and not args.no_output:
                row += f" | {'OK' if verified else 'FAIL'}"
            print(row)

    return 2 if has_mismatch else 0


if __name__ == "__main__":
    raise SystemExit(main())
