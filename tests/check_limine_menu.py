"""Check menu structure without QEMU, then verify the built ISO payloads on demand."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def menu():
    lines = [line.strip() for line in Path("boot/limine/limine.conf").read_text().splitlines()
             if line.strip() and not line.lstrip().startswith("#")]
    header = Path("kernel/include/kilons/version.h").read_text()
    version = re.search(r'^#define KILONS_VERSION_STRING "([^"]+)"$', header, re.M)[1]
    major, minor, patch = (int(re.search(rf"^#define KILONS_VERSION_{key} (\d+)$", header, re.M)[1])
                           for key in ("MAJOR", "MINOR", "PATCH"))
    assert version == f"v{major}.{minor}" + (f".{patch}" if patch else "")
    name = "kilons " + version
    sections = {"": {}}
    current = sections[""]
    for line in lines:
        if line.startswith("/"):
            assert line not in sections, line
            current = sections[line] = {}
        else:
            key, value = line.split(":", 1)
            assert key not in current, key
            current[key] = value.strip()
    base, advanced, recovery = "/" + name, "/Advanced options for " + name, "//" + name + " (initramfs)"
    desktop = "//" + name + " (desktop)"
    assert list(sections) == ["", base, advanced, recovery, desktop]
    assert sections[""]["timeout"] == "5" and sections[""]["default_entry"] == "1"
    assert sections[""]["interface_branding"] == name and sections[""]["serial"] == "yes"
    assert not sections[advanced]
    assert sections[desktop]["resolution"] == "800x600x32"
    for entry, module in [(base, "rootfs.kilofs"), (recovery, "initramfs.img"), (desktop, "rootfs.kilofs")]:
        settings = sections[entry]
        assert settings["protocol"] == "limine"
        assert settings["path"] == "boot():/boot/kilons/kernel.elf"
        assert settings["module_path"] == "boot():/boot/kilons/" + module
        assert settings["module_string"] == ("rootfs-desktop" if entry == desktop else "rootfs")
    assert "grub" not in Path("Makefile").read_text().lower()
    assert not Path("boot/grub/grub.cfg").exists()
    print("Limine default and advanced entries, kernel and KILOFS paths PASS")


def payload(iso, kernel, rootfs, initramfs, objcopy):
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        expected = directory / "expected-kernel"
        subprocess.run([objcopy, "--strip-debug", kernel, expected], check=True)
        files = {
            "/boot/limine/limine.conf": Path("boot/limine/limine.conf"),
            "/boot/kilons/kernel.elf": expected,
            "/boot/kilons/rootfs.kilofs": Path(rootfs),
            "/boot/kilons/initramfs.img": Path(initramfs),
            "/boot/kilons/console_font.LICENSE": Path("kernel/drivers/console_font.LICENSE"),
            "/boot/kilons/unicode.LICENSE": Path("tools/unicode/UNICODE-LICENSE.txt"),
            "/boot/limine/LICENSE": Path("build/limine/limine-binary/LICENSE"),
            "/boot/limine/3RDPARTY.md": Path("build/limine/limine-binary/3RDPARTY.md"),
            "/EFI/BOOT/BOOTX64.EFI": Path("build/limine/limine-binary/BOOTX64.EFI"),
        }
        command = ["xorriso", "-osirrox", "on", "-indev", iso]
        for path in files:
            command.extend(["-extract", path, directory / Path(path).name])
        result = subprocess.run(command, capture_output=True)
        if result.returncode:
            raise SystemExit(result.stderr.decode(errors="replace"))
        for path, source in files.items():
            actual = directory / Path(path).name
            assert actual.read_bytes() == source.read_bytes(), (iso, path, source)
    print(f"{iso} menu, kernel, rootfs, initramfs, EFI and notices match build PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", nargs=4, action="append", default=[],
                        metavar=("ISO", "KERNEL", "ROOTFS", "INITRAMFS"))
    parser.add_argument("--objcopy", default="objcopy")
    args = parser.parse_args()
    menu()
    for image in args.image:
        payload(*image, args.objcopy)
