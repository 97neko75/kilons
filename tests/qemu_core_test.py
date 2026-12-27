"""Drive the base, recovery and diagnostic systems through the PS/2 keyboard."""
import argparse
import pathlib
import selectors
import re
import subprocess
import tempfile
import time


def send_keys(monitor, keys):
    with selectors.DefaultSelector() as events:
        events.register(monitor.stdout, selectors.EVENT_READ)
        pending = bytearray()

        def wait_prompt():
            deadline = time.monotonic() + 5
            while True:
                end = pending.find(b"(qemu) ")
                if end >= 0:
                    response = bytes(pending[:end])
                    del pending[:end + len(b"(qemu) ")]
                    return response
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not events.select(remaining):
                    break
                chunk = monitor.stdout.read(4096)
                if not chunk:
                    break
                pending.extend(chunk)
            raise RuntimeError("QEMU monitor did not return a prompt: " +
                               pending.decode(errors="replace"))

        if not getattr(monitor, "at_prompt", False):
            wait_prompt()
            monitor.at_prompt = True
        for key in keys:
            monitor.stdin.write(f"sendkey {key} 30\n".encode())
            monitor.stdin.flush()
            response = wait_prompt()
            if b"Error" in response or b"error" in response:
                raise RuntimeError("QEMU sendkey failed: " +
                                   response.decode(errors="replace"))
            time.sleep(0.12)


def exercise(iso, initramfs=False, diagnostic=False):
    header = (pathlib.Path(__file__).resolve().parents[1] / "kernel/include/kilons/version.h").read_text()
    version = re.search(r'^#define KILONS_VERSION_STRING "([^"]+)"$', header, re.M)[1].encode()
    log_dir = pathlib.Path(iso).resolve().parent / "guest-logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    mode = "initramfs" if initramfs else "diagnostic" if diagnostic else "rootfs"
    with tempfile.NamedTemporaryFile(prefix=mode + "-", suffix=".log",
                                     dir=log_dir, delete=False) as output:
        log = pathlib.Path(output.name)
    print(f"Guest serial log: {log}", flush=True)
    args = ["qemu-system-x86_64", "-cdrom", iso, "-m", "256M", "-no-reboot",
            "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        monitor = guest
        errors = (b"kregress: FAIL", b"usercheck: FAIL", b"stress FAIL", b"CPU exception",
                  b"kilons: ERROR", b"P0 BOOT ERROR", b"regression FAIL", b"selftest FAIL",
                  b"failed: ", b"posixcheck failed", b"symlink traversal failed",
                  b"exec argv/envp failed", b"pipeline/redirection failed")
        def wait_for(marker, start=0, timeout=60):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes() if log.exists() else b""
                index = data.find(marker, start)
                if index >= 0:
                    return index + len(marker)
                if guest.poll() is not None or any(err in data for err in errors):
                    break
                time.sleep(0.1)
            raise RuntimeError(f"Guest did not reach {marker!r}; log: {log}\n" +
                               log.read_text(errors="replace"))
        def check_keyboard(offset):
            # Ctrl-U discards the original command, then the tty edits
            # a line of input to the foreground reader.
            send_keys(monitor, (*"bad", "ctrl-u", *"read", "spc", "v", "ret"))
            offset = wait_for(b"read v\r\n", offset)
            send_keys(monitor, ("a", "c", "backspace", "b", "ret"))
            offset = wait_for(b"\r\npks$ ", offset)
            send_keys(monitor, (*"echo", "spc", "shift-4", "v", "ret"))
            return wait_for(b"\nab\r\npks$ ", offset)

        try:
            if initramfs:
                # Synchronize with the actual menu on slow hosts.
                wait_for(b"Advanced options for kilons")
                send_keys(monitor, ("down", "ret", "down", "ret"))
            offset = wait_for(b"kilons " + version + b": amd64 long mode entered")
            offset = wait_for(b"started /sbin/init", offset)
            if diagnostic:
                offset = wait_for(b"P0 BOOT init process selected", offset)
            offset = wait_for(b"pks$ ", offset)
            if not diagnostic:
                # Neither compact image contains the diagnostic programs.
                # Successful exec is silent, so wait for command output.
                if initramfs:
                    send_keys(monitor, (*"echo", "spc", *"ready", "ret"))
                    offset = wait_for(b"\nready\r\npks$ ", offset)
                else:
                    send_keys(monitor, (*"uname", "spc", "minus", "a", "ret"))
                    identity = b"kilons kilons " + version + b" " + version + b" amd64"
                    offset = wait_for(b"\n" + identity + b"\r\npks$ ", offset)
                    offset = check_keyboard(offset)
                    send_keys(monitor, (*"echo", "spc", *"base", "spc",
                                        "shift-backslash", "spc", *"cat", "ret"))
                    offset = wait_for(b"\nbase\r\npks$ ", offset)
                    send_keys(monitor, (*"help", "ret"))
                    offset = wait_for(b"Run ls /bin", offset)
                    offset = wait_for(b"pks$ ", offset)
                    # Do not wait for a long-lived adopted child before respawning.
                    send_keys(monitor, (*"sleep", "spc", "6", "0", "spc", "shift-7", "ret"))
                    offset = wait_for(b"pks$ ", offset)
                    # Check init respawns a killed interactive shell and restores the TTY.
                    send_keys(monitor, (*"kill", "spc", "minus", "9", "spc", "shift-4", "shift-4", "ret"))
                    offset = wait_for(b"kilons PKS: Ring 3 interactive shell", offset, timeout=15)
                    offset = wait_for(b"pks$ ", offset)
                    offset = check_keyboard(offset)
                    send_keys(monitor, (*"shutdown", "ret"))
                    wait_for(b"ACPI: sending S5 power-off request", offset, timeout=15)
                    if guest.wait(timeout=10) != 0:
                        raise RuntimeError(f"Guest shutdown failed: {log}")
                unexpected = (b"kilons: user PID=", b"P0 BOOT", b"Checks       test19",
                              b"self-test passed", b"kregress: PASS", b"regression PASS")
                if any(item in log.read_bytes() for item in unexpected):
                    raise RuntimeError(f"Unexpected diagnostics on {mode}: {log}")
            else:
                send_keys(monitor, ("t", "e", "s", "t", "1", "9", "ret"))
                for marker in (b"forkprobe: private memory + inherited open-file offset PASS",
                               b"Ring 3 second ELF64: independent image and PID PASS",
                               b"mapprobe: mmap/mprotect/munmap + cwd PASS",
                               b"intrcheck: PASS", b"vfork/fexecve", b"posixcheck: PASS",
                               b"kregress: process/memory lifecycle PASS",
                               b"kregress: PASS", b"pks$ "):
                    offset = wait_for(marker, offset, timeout=180)
                offset = check_keyboard(offset)
                send_keys(monitor, (*"usercheck", "ret"))
                for marker in (b"fork copy-on-write and kernel copyout: PASS", b"process CPU usage: PASS",
                               b"file size limit and SIGXFSZ: PASS", b"statvfs and fstatvfs: PASS", b"timer and signal waits: PASS", b"named FIFO rendezvous and cancellation: PASS",
                               b"terminal timed read: PASS", b"shell signal and exit traps: PASS",
                               b"base utilities: PASS", b"usercheck: PASS", b"pks$ "):
                    offset = wait_for(marker, offset, timeout=180)
                send_keys(monitor, ("s", "t", "r", "e", "s", "s", "ret"))
                for marker in (b"kregress: process/memory stress PASS", b"pks$ "):
                    offset = wait_for(marker, offset)
            data = log.read_bytes()
            if any(err in data for err in errors):
                raise RuntimeError(log.read_text(errors="replace"))
            print(log.read_text(errors="replace"))
            print(f"QEMU {mode} boot and keyboard PASS", flush=True)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:
                    guest.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    guest.kill()
                    guest.wait()

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("iso")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--initramfs", action="store_true")
    modes.add_argument("--diagnostic", action="store_true")
    options = parser.parse_args()
    exercise(options.iso, options.initramfs, options.diagnostic)
