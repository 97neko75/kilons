#!/usr/bin/env python3
"""Link the musl PIC objects with native ABI overrides taking precedence."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def definitions(path):
    text = subprocess.check_output(
        ["nm", "-g", "--defined-only", str(path)], text=True
    )
    return {
        fields[-1] for line in text.splitlines()
        if len(fields := line.split()) >= 3 and fields[-2] in "TDBRSG"
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", required=True)
    parser.add_argument("--musl", type=Path, required=True)
    parser.add_argument("--port", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    port = sorted(args.port.glob("*.o"))
    upstream = sorted((args.musl / "obj/src").rglob("*.lo"))
    if not port or not upstream:
        parser.error("missing PIC objects")
    provided = set().union(*(definitions(p) for p in port))
    with tempfile.TemporaryDirectory(prefix="kilons-pic-") as tmp:
        selected = []
        for index, obj in enumerate(upstream):
            names = definitions(obj)
            overlap = names & provided
            if overlap and not names - provided:
                continue
            if overlap:
                # Preserve the upstream object's other helpers while directing
                # public calls to the native implementation.
                copy = Path(tmp) / f"{index}.o"
                subprocess.run(["objcopy", *(f"--localize-symbol={s}" for s in sorted(overlap)),
                                str(obj), str(copy)], check=True)
                selected.append(copy)
            else:
                selected.append(obj)
        subprocess.run([
            args.cc, "-shared", "-nostdlib",
            "-Wl,--hash-style=both,-z,now,-z,relro,-z,max-page-size=0x1000",
            "-Wl,-soname,libc.so,--no-undefined",
            "-o", str(args.output), *map(str, port), *map(str, selected), "-lgcc",
        ], check=True)


if __name__ == "__main__":
    main()
