#!/usr/bin/env python3
"""Compile with the GNU cross tools and run the resulting programs in QEMU."""
from guest_markers import find_marker
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from qemu_core_test import send_keys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    build = args.build.resolve()
    prefix = Path(os.environ.get("KILONS_GNU_PREFIX", build / "gnu-toolchain")).resolve()
    for name in ("gcc", "g++"):
        if not (prefix / "bin" / ("x86_64-elf-" + name)).is_file():
            parser.error("GNU cross tools missing; run make gnu-toolchain first")
    logs = build / "guest-logs"
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kilons-gnu-guest-") as tmp:
        tmp = Path(tmp)
        env = os.environ.copy()
        env["KILONS_SYSROOT"] = str(build / "sysroot")
        for compiler, source, output in (
            ("gcc", "gnu_toolchain_smoke.c", "crossc.elf"),
            ("g++", "cxx_smoke.cpp", "crosscxx.elf"),
        ):
            env["KILONS_HOST_CC"] = str(prefix / "bin" / ("x86_64-elf-" + compiler))
            subprocess.run([str(root / "tools/kilons-cc.py"), str(root / "tests" / source),
                            "-o", str(tmp / output)], env=env, check=True)
        disk = tmp / "root.kilofs"
        shutil.copyfile(build / "rootfs.kilofs", disk)
        subprocess.run([str(build / "kilons-deploy"), "update", str(disk),
                        "--exec", "/bin/crossc", str(tmp / "crossc.elf"),
                        "--exec", "/bin/crosscxx", str(tmp / "crosscxx.elf")], check=True)
        with tempfile.NamedTemporaryFile(prefix="gnu-", suffix=".log", dir=logs, delete=False) as f:
            log = Path(f.name)
        print(f"GNU guest serial log: {log}", flush=True)
        command = ["qemu-system-x86_64", "-m", "512M", "-boot", "d", "-cdrom",
                   str(build / "kilons-ahci.iso"), "-display", "none", "-no-reboot",
                   "-serial", f"file:{log}", "-monitor", "stdio",
                   "-device", "ich9-ahci,id=ahci", "-drive",
                   f"file={disk},format=raw,if=none,id=storage",
                   "-device", "ide-hd,drive=storage,bus=ahci.0"]
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
            def wait_for(marker, offset=0):
                deadline = time.monotonic() + 90
                while time.monotonic() < deadline:
                    data = log.read_bytes()
                    pos = find_marker(data, marker, offset)
                    if pos >= 0:
                        return pos
                    if guest.poll() is not None or b"kilons: ERROR" in data:
                        break
                    time.sleep(.1)
                raise RuntimeError(f"Missing {marker!r} in {log}\n" + log.read_text(errors="replace"))
            try:
                offset = wait_for(b"pksh$ ")
                for command_name, marker in (
                    ("crossc", b"GNU cross C arithmetic and libc PASS"),
                    ("crosscxx", b"C++ constructors, local guards, allocation and alignment PASS"),
                ):
                    send_keys(guest, (*command_name, "ret"))
                    offset = wait_for(marker, offset)
                    if command_name == "crosscxx":
                        offset = wait_for(b"C++ static destructors PASS", offset)
                    offset = wait_for(b"pksh$ ", offset)
                send_keys(guest, (*"shutdown", "ret"))
                guest.wait(timeout=20)
                if guest.returncode:
                    raise RuntimeError(f"QEMU exited with {guest.returncode}")
            finally:
                if guest.poll() is None:
                    guest.kill()
                    guest.wait()
    print("GNU cross C and C++ guest execution PASS")


if __name__ == "__main__":
    main()
