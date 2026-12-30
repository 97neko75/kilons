#!/usr/bin/env python3
"""Build a new bootable hybrid ISO from a verified offline KILOFS root image."""
import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def check_kernel(path):
    # Validate the ELF load segments before staging a potentially unusable
    # image. Limine still performs the actual boot-time validation.
    data = path.read_bytes()
    if len(data) < 64 or data[:7] != b"\x7fELF\x02\x01\x01":
        raise ValueError(f"not a little-endian ELF64 kernel: {path}")
    kind, machine, version, entry, phoff = struct.unpack_from("<HHIQQ", data, 16)
    ehsize, phsize, count = struct.unpack_from("<HHH", data, 52)
    if (kind != 2 or machine != 62 or version != 1 or ehsize != 64 or
            phsize != 56 or not 0 < count <= 1024 or phoff > len(data) or
            count * phsize > len(data) - phoff):
        raise ValueError(f"invalid AMD64 kernel ELF headers: {path}")
    executable = False
    for i in range(count):
        kind, flags, offset, address, _, filesz, memsz, _ = struct.unpack_from(
            "<IIQQQQQQ", data, phoff + i * phsize)
        if kind != 1:
            continue
        if (offset > len(data) or filesz > len(data) - offset or filesz > memsz or
                memsz > (1 << 64) - 1 - address):
            raise ValueError(f"invalid kernel load segment: {path}")
        if flags & 1 and address <= entry < address + memsz:
            executable = True
    if not executable:
        raise ValueError(f"kernel entry is not in an executable load segment: {path}")


def build(args):
    output = args.output.absolute()
    if output.exists() or output.is_symlink():
        raise ValueError(f"output already exists: {output}")
    if not output.parent.is_dir():
        raise ValueError(f"output directory does not exist: {output.parent}")
    for _, name in args.license:
        if not name or name in (".", "..") or Path(name).name != name:
            raise ValueError(f"invalid license filename: {name}")
    check_kernel(args.kernel)
    # Stage beside the output so publishing is atomic on the same filesystem.
    with tempfile.TemporaryDirectory(prefix=".kilons-media-", dir=output.parent) as tmp:
        tmp = Path(tmp)
        tree = tmp / "iso"
        boot = tree / "boot"
        limine = boot / "limine"
        kernel = boot / "kilons"
        for directory in (limine, kernel, tree / "EFI" / "BOOT"):
            directory.mkdir(parents=True, exist_ok=True)
        # The deployment tool checks KILOFS consistency and init/shell ELF
        # structure. It refuses devices and never overwrites existing files.
        run(args.deploy, "install", args.rootfs, kernel / "rootfs.kilofs")
        if args.install_payload:
            size=args.install_payload.stat().st_size
            if not 0<size<=128*1024*1024 or size%512:
                raise ValueError("installation payload exceeds Limine module limit or is unaligned")
            shutil.copyfile(args.install_payload, kernel / "install.img")
        run(args.deploy, "install", args.initramfs, kernel / "initramfs.img")
        run(args.objcopy, "--strip-debug", args.kernel, kernel / "kernel.elf")
        shutil.copyfile(args.config, limine / "limine.conf")
        for name in ("limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin",
                     "LICENSE", "3RDPARTY.md"):
            shutil.copyfile(args.limine_dir / name, limine / name)
        shutil.copyfile(args.limine_dir / "BOOTX64.EFI", tree / "EFI/BOOT/BOOTX64.EFI")
        for source, name in args.license:
            shutil.copyfile(source, kernel / name)
        image = tmp / "media.iso"
        run(args.xorriso, "-as", "mkisofs", "-R", "-r", "-J",
            "-b", "boot/limine/limine-bios-cd.bin", "-no-emul-boot",
            "-boot-load-size", "4", "-boot-info-table", "-hfsplus",
            "-apm-block-size", "2048", "--efi-boot",
            "boot/limine/limine-uefi-cd.bin", "-efi-boot-part",
            "--efi-boot-image", "--protective-msdos-label", tree, "-o", image)
        run(args.limine_dir / "limine", "bios-install", image)
        with image.open("rb") as f:
            os.fsync(f.fileno())
        # link() refuses to replace a file created after the initial check.
        os.link(image, output)
        directory = os.open(output.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory)
        finally:
            os.close(directory)
    print(f"Created {output}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("rootfs", "initramfs", "kernel", "config", "limine-dir", "deploy", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--install-payload", type=Path)
    p.add_argument("--objcopy", default="objcopy")
    p.add_argument("--xorriso", default="xorriso")
    p.add_argument("--license", nargs=2, action="append", default=[], metavar=("SOURCE", "NAME"))
    args = p.parse_args()
    # Resolve executable paths supplied as relative paths before invoking them.
    args.deploy = args.deploy.resolve()
    args.limine_dir = args.limine_dir.resolve()
    try:
        build(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        print(f"make-boot-media: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
