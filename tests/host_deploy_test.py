#!/usr/bin/env python3
"""Exercise offline installation, atomic updates and refusal paths."""
import hashlib
import fcntl
import os
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
deploy = build / "kilons-deploy"
fault = build / "kilons-deploy-test"
mkroot = build / "mkrootfs.kilofs"
fsck = build / "fsck.kilofs"

def run(*args, ok=True, env=None):
    p = subprocess.run([str(x) for x in args], capture_output=True, env=env)
    if (p.returncode == 0) != ok:
        raise AssertionError(f"{args}: exit {p.returncode}\n{p.stdout.decode(errors='replace')}\n{p.stderr.decode(errors='replace')}")
    return p

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

with tempfile.TemporaryDirectory(prefix="kilons-deploy-test-") as tmp:
    d = Path(tmp)
    asm, exe = d / "fixture.S", d / "fixture"
    asm.write_text(".global _start\n.text\n_start:\n mov $60, %rax\n xor %rdi, %rdi\n syscall\n")
    run(os.environ.get("CC", "cc"), "-nostdlib", "-static", "-no-pie", "-Wl,--build-id=none", asm, "-o", exe)
    source, image = d / "source.kilofs", d / "installed.kilofs"
    run(mkroot, source, "128", f"/sbin/init={exe}", "/bin/sh=@/sbin/init")
    original = digest(source)
    run(deploy, "install", source, image)
    assert digest(image) == original
    run(deploy, "install", source, image, ok=False)
    assert digest(image) == original and digest(source) == original
    run(fsck, image)

    data = d / "data"
    data.write_bytes(bytes(range(256)) * 700)
    run(deploy, "update", image, "--file", "/etc/sample", data)
    run(fsck, image)
    out = d / "out"
    run(deploy, "extract", image, "/etc/sample", out)
    assert out.read_bytes() == data.read_bytes()
    run(deploy, "extract", image, "/etc/sample", out, ok=False)
    assert out.read_bytes() == data.read_bytes()
    # Directory creation, file installation and removal are one transaction.
    run(deploy, "update", image, "--mkdir", "/etc/package", "--file", "/etc/package/data", data)
    run(deploy, "extract", image, "/etc/package/data", d / "nested")
    assert (d / "nested").read_bytes() == data.read_bytes()
    before_directory_failure = digest(image)
    run(deploy, "update", image, "--rmdir", "/etc/package", ok=False)
    run(deploy, "update", image, "--mkdir", "/etc/temporary", "--rmdir", "/tmp", ok=False)
    assert digest(image) == before_directory_failure
    run(deploy, "update", image, "--remove", "/etc/package/data", "--rmdir", "/etc/package")
    run(deploy, "extract", image, "/etc/package/data", d / "missing", ok=False)
    # Replacing one hard link must leave the other name unchanged.
    alternate = d / "alternate"
    alternate.write_bytes(exe.read_bytes() + b"alternate")
    run(deploy, "update", image, "--exec", "/bin/sh", alternate)
    run(deploy, "extract", image, "/sbin/init", d / "init-copy")
    run(deploy, "extract", image, "/bin/sh", d / "shell-copy")
    assert (d / "init-copy").read_bytes() == exe.read_bytes()
    assert (d / "shell-copy").read_bytes() == alternate.read_bytes()
    run(deploy, "update", image, "--exec", "/bin/sh", exe)
    bad = d / "bad"
    bad.write_bytes(b"not an executable")
    before = digest(image)
    for args in [
        ("--exec", "/sbin/init", bad),
        ("--file", "/sbin/init", bad),
        ("--remove", "/bin/sh"),
        ("--file", "/etc/../oops", data),
        ("--file", "/etc//oops", data),
        ("--file", "/missing/file", data),
        ("--file", "/etc/sample", d / "missing"),
        ("--file", "/etc/sample", bad, "--remove", "/missing"),
        ("--file",),
    ]:
        run(deploy, "update", image, *args, ok=False)
        assert digest(image) == before
    for stage in ("copied", "modified", "checked", "synced"):
        env = dict(os.environ, KILONS_DEPLOY_FAIL_STAGE=stage)
        run(fault, "update", image, "--file", "/etc/sample", bad, ok=False, env=env)
        assert digest(image) == before, stage
        assert not list(d.glob("*.kilons-*"))
    symlink = d / "link"
    symlink.symlink_to(image)
    run(deploy, "update", symlink, "--file", "/etc/sample", bad, ok=False)
    assert digest(image) == before
    with image.open("rb") as locked:
        fcntl.flock(locked, fcntl.LOCK_EX | fcntl.LOCK_NB)
        run(deploy, "update", image, "--file", "/etc/sample", bad, ok=False)
        assert digest(image) == before
    filelink = d / "filelink"
    filelink.symlink_to(data)
    run(deploy, "update", image, "--file", "/etc/sample", filelink, ok=False)
    assert digest(image) == before
    corrupt = d / "corrupt"
    corrupt.write_bytes(bytes(128 * 4096))
    run(deploy, "install", corrupt, d / "refused", ok=False)
    assert not (d / "refused").exists()
    # The image is deliberately small. Partial writes on ENOSPC must never
    # modify the published image.
    huge = d / "huge"
    huge.write_bytes(b"x" * (600 * 1024))
    run(deploy, "update", image, "--file", "/etc/huge", huge, ok=False)
    assert digest(image) == before
    run(deploy, "update", image, "--file", "/etc/sample", bad, "--remove", "/etc/sample")
    run(deploy, "extract", image, "/etc/sample", d / "absent", ok=False)
    run(deploy, "extract", image, "/bin/sh", d / "shell")
    assert (d / "shell").read_bytes() == exe.read_bytes()
    run(fsck, image)
    # Upgrade validates both images, preserves a durable backup, and only
    # publishes the release after all checks have passed.
    release = d / "release.kilofs"
    run(deploy, "install", image, release)
    run(deploy, "update", release, "--file", "/etc/release", data)
    old_hash, release_hash = digest(image), digest(release)
    assert old_hash != release_hash
    for stage in ("copied", "checked", "synced", "backup"):
        backup_path = d / ("failed-backup-" + stage)
        env = dict(os.environ, KILONS_DEPLOY_FAIL_STAGE=stage)
        run(fault, "upgrade", image, release, backup_path, ok=False, env=env)
        assert digest(image) == old_hash and digest(release) == release_hash, stage
        assert backup_path.exists() == (stage == "backup"), stage
        if backup_path.exists():
            assert digest(backup_path) == old_hash
        assert not list(d.glob("*.kilons-*"))
    saved = d / "upgrade-backup.kilofs"
    run(deploy, "upgrade", image, image, saved, ok=False)
    run(deploy, "upgrade", image, release, data, ok=False)
    run(deploy, "upgrade", image, corrupt, saved, ok=False)
    assert digest(image) == old_hash and not saved.exists()
    with image.open("rb") as locked:
        fcntl.flock(locked, fcntl.LOCK_EX | fcntl.LOCK_NB)
        run(deploy, "upgrade", image, release, saved, ok=False)
    run(deploy, "upgrade", image, release, saved)
    assert digest(image) == release_hash and digest(saved) == old_hash
    run(fsck, image)
    run(fsck, saved)
    run(deploy, "restore", saved, image)
    assert digest(image) == old_hash
    # Restore a verified backup even if the target has been damaged.
    backup = d / "backup.kilofs"
    run(deploy, "install", image, backup)
    image.write_bytes(bytes(image.stat().st_size))
    damaged = digest(image)
    run(deploy, "restore", image, image, ok=False)
    run(deploy, "restore", corrupt, image, ok=False)
    assert digest(image) == damaged
    for stage in ("copied", "checked", "synced"):
        env = dict(os.environ, KILONS_DEPLOY_FAIL_STAGE=stage)
        run(fault, "restore", backup, image, ok=False, env=env)
        assert digest(image) == damaged
    image.chmod(0o640)
    run(deploy, "restore", backup, image)
    assert digest(image) == digest(backup) and image.stat().st_mode & 0o777 == 0o640
    run(deploy, "restore", backup, symlink, ok=False)
    hard = d / "hard"
    os.link(image, hard)
    run(deploy, "restore", backup, image, ok=False)
    hard.unlink()
    run(fsck, image)
    assert digest(source) == original
print("Offline install / atomic update / restore / failure checkpoints / fsck PASS")
