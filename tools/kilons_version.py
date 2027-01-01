"""Read the release version shared by host-side build tools."""
from pathlib import Path
import re


def release_version():
    header = Path(__file__).resolve().parents[1] / "kernel/include/kilons/version.h"
    text = header.read_text(encoding="ascii")
    match = re.search(r'^#define KILONS_VERSION_STRING "(v[0-9]+\.[0-9]+\.[0-9]+(?:-[a-z][a-z0-9]*)?)"$', text, re.M)
    if not match:
        raise ValueError(f"Invalid release version in {header}")
    return match[1]
