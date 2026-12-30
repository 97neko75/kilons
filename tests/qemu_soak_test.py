#!/usr/bin/env python3
"""Repeat real guest boots, retaining logs and a machine-readable report."""
import argparse
import datetime
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


def run_case(command, log, timeout):
    start = time.monotonic()
    with log.open("wb") as output:
        process = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT,
                                   start_new_session=True)
        try:
            status = process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            # The test runner may have QEMU children. Stop the whole group.
            os.killpg(process.pid, signal.SIGTERM)
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait()
            status = 124
    return {"exit_code": status, "seconds": round(time.monotonic() - start, 3),
            "log": str(log)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--cycles", type=int, default=3)
    parser.add_argument("--rounds", type=int, default=32, help="guest lifecycle rounds per diagnostic boot")
    parser.add_argument("--timeout", type=int, default=900, help="seconds per boot")
    args = parser.parse_args()
    if not 1 <= args.cycles <= 10000 or not 1 <= args.rounds <= 100000 or args.timeout < 1:
        parser.error("invalid cycles, rounds or timeout")
    build = args.build.resolve()
    for name in ("kilons.iso", "kilons-test.iso"):
        if not (build / name).is_file():
            parser.error(f"missing {build / name}; build iso and test-iso first")
    parent = build / "guest-logs"
    parent.mkdir(parents=True, exist_ok=True)
    logs = Path(tempfile.mkdtemp(prefix="soak-", dir=parent))
    report = {"started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
              "cycles": args.cycles, "rounds": args.rounds, "cases": []}
    report_path = logs / "report.json"
    script = Path(__file__).resolve().with_name("qemu_core_test.py")
    cases = (("rootfs", [str(build / "kilons.iso")]),
             ("initramfs", ["--initramfs", str(build / "kilons.iso")]),
             ("diagnostic", ["--diagnostic", "--soak-rounds", str(args.rounds),
                             str(build / "kilons-test.iso")]))
    for cycle in range(1, args.cycles + 1):
        for mode, options in cases:
            log = logs / f"{cycle:05d}-{mode}.log"
            result = run_case([sys.executable, str(script), *options], log, args.timeout)
            result.update(cycle=cycle, mode=mode)
            report["cases"].append(result)
            report_path.write_text(json.dumps(report, indent=2) + "\n")
            print(f"{cycle}/{args.cycles} {mode}: exit={result['exit_code']} "
                  f"{result['seconds']}s", flush=True)
            if result["exit_code"]:
                print(f"FAIL. Report: {report_path}", file=sys.stderr)
                return 1
    print(f"QEMU repeated boots PASS. Report: {report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
