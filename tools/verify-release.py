#!/usr/bin/env python3
"""Run release checks and retain logs and a machine-readable report."""
import argparse
import datetime
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

HOST = ("check-core", "check-p0-sanitize", "check-gui-sanitize",
        "check-media-sanitize", "check-v06-sanitize", "check-v064-sanitize",
        "check-deploy-sanitize", "check-storage-soak")
GUEST = ("check-core-guest", "check-desktop-guest", "check-virtio-desktop-guest",
         "check-desktop-sound-guest", "check-multimedia-guest", "check-boot-soak")


def write_report(path, report):
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(report, indent=2) + "\n")
    temporary.replace(path)


def stop(process):
    if process.poll() is not None:
        return
    os.killpg(process.pid, signal.SIGTERM)
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        process.wait()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--mode", choices=("host", "guest"), required=True)
    p.add_argument("--make", default="make")
    p.add_argument("--jobs", type=int, default=4)
    p.add_argument("--timeout", type=int, default=0, help="seconds per target, 0 means unlimited")
    args = p.parse_args()
    if not 1 <= args.jobs <= 256 or args.timeout < 0:
        p.error("invalid jobs or timeout")
    header = Path("kernel/include/kilons/version.h").read_text()
    match = re.search(r'^#define KILONS_VERSION_STRING "([^"]+)"$', header, re.M)
    if not match:
        p.error("cannot read version")
    parent = Path("build/release-logs")
    parent.mkdir(parents=True, exist_ok=True)
    logs = Path(tempfile.mkdtemp(prefix=args.mode + "-", dir=parent)).resolve()
    report_path = logs / "report.json"
    report = {"version": match[1], "mode": args.mode, "status": "running",
              "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
              "checks": []}
    write_report(report_path, report)
    print(f"Release report: {report_path}", flush=True)
    needed = [args.make]
    if args.mode == "guest":
        needed += ["qemu-system-x86_64", "xorriso", "objcopy"]
    missing = [name for name in needed if not shutil.which(name)]
    if missing:
        report.update(status="blocked", missing=missing)
        write_report(report_path, report)
        print("Missing tools: " + ", ".join(missing), file=sys.stderr)
        return 1
    env = os.environ.copy()
    # A nested make cannot inherit the parent's jobserver through Python.
    for name in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
        env.pop(name, None)
    env.setdefault("SANITIZER_CC", "gcc")
    # LeakSanitizer cannot run under some sandboxes and tracers. Address and
    # undefined-behavior checks remain enabled. Callers can opt into leaks.
    env.setdefault("ASAN_OPTIONS", "detect_leaks=0:halt_on_error=1")
    env.setdefault("UBSAN_OPTIONS", "halt_on_error=1")
    process = None
    try:
        for target in HOST if args.mode == "host" else GUEST:
            log = logs / (target + ".log")
            print(f"Running {target} (log {log})", flush=True)
            start = time.monotonic()
            with log.open("wb") as stream:
                process = subprocess.Popen([args.make, f"-j{args.jobs}", target],
                                           stdout=stream, stderr=subprocess.STDOUT,
                                           env=env, start_new_session=True)
                try:
                    code = process.wait(timeout=args.timeout or None)
                except subprocess.TimeoutExpired:
                    stop(process)
                    code = 124
            report["checks"].append({"target": target, "exit_code": code,
                                     "seconds": round(time.monotonic() - start, 3),
                                     "log": log.name})
            report["status"] = "running" if code == 0 else "failed"
            write_report(report_path, report)
            if code:
                print(f"{target} failed with exit code {code}. See {log}", file=sys.stderr)
                return 1
        report["status"] = "passed"
    except (KeyboardInterrupt, OSError) as exc:
        if process is not None:
            stop(process)
        report.update(status="interrupted" if isinstance(exc, KeyboardInterrupt) else "failed",
                      error=str(exc))
        print(f"Release checks stopped: {exc}", file=sys.stderr)
        return 1
    finally:
        write_report(report_path, report)
    print(f"Release {args.mode} checks PASS: {report_path}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
