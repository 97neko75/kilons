#!/usr/bin/env python3
"""Check the freestanding AMD64 kernel output for unsupported instructions."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--dir", required=True, type=Path)
parser.add_argument("--compiler", required=True)
args = parser.parse_args()

def output(*command):
    return subprocess.check_output(command, text=True)

# These files are assembled by the host toolchain, not by TinyCC's C backend.
assembly = {"boot.o", "context.o", "fpu_clear.o", "interrupt_stubs.o",
            "ring3_entry.o", "tcc_atomics.o"}
objects = sorted(p for p in args.dir.glob("*.o") if p.name not in assembly
                 and p.name != "probe.o")
if not objects:
    raise SystemExit("No kernel objects found")
errors = []
for obj in objects:
    for line in output("objdump", "-d", "--no-show-raw-insn", str(obj)).splitlines():
        instruction = re.match(r"\s*[0-9a-f]+:\s+([a-z][a-z0-9]*)\s*(.*)", line)
        if not instruction:
            continue
        mnemonic, operands = instruction.groups()
        # Explicit FPU context save/restore instructions in the kernel are intentional.
        if (re.search(r"%(?:xmm|ymm|zmm|mm)[0-9]+\b", operands)
                or (mnemonic.startswith("f") and mnemonic not in
                    {"fxsave", "fxsave64", "fxrstor", "fxrstor64"})):
            errors.append(f"{obj.name}: {line.strip()}")
for name in ("kilons.elf", "kilons-test.elf"):
    image = args.dir / name
    if output("nm", "-u", str(image)).strip():
        errors.append(f"{name}: unresolved symbols")
    header = output("readelf", "-h", str(image))
    entry = re.search(r"Entry point address:\s*(0x[0-9a-f]+)", header)
    if not entry or int(entry.group(1), 16) < 0xffffffff80000000:
        errors.append(f"{name}: entry is outside the kernel address range")
# An incorrect assertion must be rejected as well as a correct one accepted.
with tempfile.TemporaryDirectory() as directory:
    source = Path(directory) / "invalid.c"
    source.write_text('_Static_assert(0, "expected rejection");\n')
    result = subprocess.run([args.compiler, "-c", str(source), "-o",
                             str(Path(directory) / "invalid.o")],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode == 0:
        errors.append("TinyCC accepted a false static assertion")
if errors:
    raise SystemExit("\n".join(errors[:30]))
print(f"TinyCC kernel code generation: {len(objects)} objects, "
      "high-half entry, no unresolved symbols or unintended SIMD/x87 PASS")
