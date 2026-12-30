#!/usr/bin/env python3
"""Check release reports on success, failure, missing tools and timeout."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

runner = Path("tools/verify-release.py").resolve()
with tempfile.TemporaryDirectory(prefix="kilons-release-test-") as tmp:
    root = Path(tmp)
    header = root / "kernel/include/kilons/version.h"
    header.parent.mkdir(parents=True)
    header.write_text('#define KILONS_VERSION_STRING "v0.6.10"\n')
    make = root / "make-stub"
    make.write_text("#!/bin/sh\n"
                    'if [ "${STUB_MODE:-}" = fail ]; then exit 7; fi\n'
                    'if [ "${STUB_MODE:-}" = slow ]; then sleep 5; fi\n'
                    'echo "checked $*"\n')
    make.chmod(0o755)

    def invoke(mode, expected, *options):
        result = subprocess.run([sys.executable, str(runner), "--mode", "host",
                                 "--make", str(make), *options], cwd=root,
                                env=dict(os.environ, STUB_MODE=mode), capture_output=True)
        assert (result.returncode == 0) == (expected == "passed"), result.stderr
        reports = list((root / "build/release-logs").glob("*/report.json"))
        current = [p for p in reports if str(p).encode() in result.stdout]
        assert len(current) == 1, result.stdout
        report = json.loads(current[0].read_text())
        assert report["status"] == expected and report["version"] == "v0.6.10"
        return report

    assert len(invoke("", "passed")["checks"]) == 8
    assert invoke("fail", "failed")["checks"][0]["exit_code"] == 7
    assert invoke("slow", "failed", "--timeout", "1")["checks"][0]["exit_code"] == 124
    make.unlink()
    assert str(make) in invoke("", "blocked")["missing"]
print("Release runner reports, failure, timeout and missing tools PASS")
