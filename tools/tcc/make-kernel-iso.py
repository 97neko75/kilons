#!/usr/bin/env python3
"""Replace the kernel in a normal or diagnostic ISO staging tree."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--build", required=True, type=Path)
parser.add_argument("--kernel", required=True, type=Path)
parser.add_argument("--output", required=True, type=Path)
parser.add_argument("--stage", choices=("iso", "iso-test"), default="iso-test")
args = parser.parse_args()
build = args.build.resolve()
output = args.output.resolve()
with tempfile.TemporaryDirectory(prefix="tcc-iso-", dir=build) as directory:
    stage = Path(directory) / "iso"
    shutil.copytree(build / args.stage, stage)
    subprocess.run([os.environ.get("OBJCOPY", "objcopy"), "--strip-debug",
                    str(args.kernel.resolve()), str(stage / "boot/kilons/kernel.elf")], check=True)
    image = Path(directory) / "image.iso"
    subprocess.run(["xorriso", "-as", "mkisofs", "-R", "-r", "-J",
                    "-b", "boot/limine/limine-bios-cd.bin", "-no-emul-boot",
                    "-boot-load-size", "4", "-boot-info-table", "-hfsplus",
                    "-apm-block-size", "2048", "--efi-boot", "boot/limine/limine-uefi-cd.bin",
                    "-efi-boot-part", "--efi-boot-image", "--protective-msdos-label",
                    str(stage), "-o", str(image)], check=True)
    subprocess.run([str(build / "limine/limine-binary/limine"), "bios-install", str(image)], check=True)
    image.replace(output)
