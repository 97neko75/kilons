#!/usr/bin/env python3
"""Compile each musl PIC C translation unit with the bundled host TinyCC.

This is a compiler diagnostic, not a link or self-bootstrap test. The musl
makefile supplies the exact include paths and preprocessor definitions.
"""
import argparse
import csv
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--compiler", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--strict", action="store_true",
                        help="exit unsuccessfully if any translation unit fails")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    musl_build = (args.build / "musl").resolve()
    compiler = args.compiler.resolve()
    cmd = ["make", "--no-print-directory", "-n", "-B",
           "-f", str(root / "vendor/musl/Makefile"),
           "-f", str(root / "ports/musl-kilons/shared.mk"), "kilons-pic"]
    lines = subprocess.check_output(cmd, cwd=musl_build, text=True).splitlines()
    jobs = {}
    discard = {"-O2", "-fno-pie", "-fno-stack-protector", "-mno-red-zone",
               "-mno-avx", "-mno-mmx", "-ffunction-sections", "-fdata-sections", "-fPIC"}
    for line in lines:
        if " -c -o obj/src/" not in line or ".lo " not in line:
            continue
        words = shlex.split(line)
        source = Path(words[-1])
        if source.suffix != ".c":
            continue
        words = [word for word in words[1:] if word not in discard]
        words[words.index("-o") + 1] = ""  # set a private output in each job
        words.append("-I" + str(root / "system/libc/include"))
        jobs[str(source)] = words
    if not jobs:
        raise SystemExit("No musl C compilation commands found; build musl PIC objects first.")
    out = (args.build / "tcc-musl-audit").resolve()
    out.mkdir(parents=True, exist_ok=True)

    def compile_one(item):
        index, (source, words) = item
        words = words.copy()
        obj = out / f"{index}.o"
        words[words.index("-o") + 1] = str(obj)
        try:
            proc = subprocess.run([str(compiler), *words], cwd=musl_build,
                                  capture_output=True, text=True, timeout=60)
            diagnostic = (proc.stderr + proc.stdout).replace(str(root) + "/", "")
            status = "PASS" if proc.returncode == 0 else "FAIL"
        except subprocess.TimeoutExpired:
            status, diagnostic = "TIMEOUT", "Compilation exceeded 60 seconds"
        finally:
            obj.unlink(missing_ok=True)
        try:
            source = str(Path(source).relative_to(root))
        except ValueError:
            pass
        errors = [line.strip() for line in diagnostic.splitlines() if "error:" in line]
        return source, status, errors[0] if errors else diagnostic.strip()[:500]

    with ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        results = list(pool.map(compile_one, enumerate(sorted(jobs.items()))))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", newline="") as file:
        writer = csv.writer(file)
        writer.writerow(["source", "status", "diagnostic"])
        writer.writerows(results)
    passed = sum(status == "PASS" for _, status, _ in results)
    print(f"musl C translation units: {len(results)}, compiled: {passed}, failed: {len(results)-passed}")
    print(f"Report: {args.output}")
    if args.strict and passed != len(results):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
