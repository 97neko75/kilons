#!/usr/bin/env python3
"""Compile freestanding kilons AMD64 C with the in-tree TinyCC.
Assembly and driver queries are delegated to the host assembler driver.
"""
import os
import pathlib
import sys

root = pathlib.Path(__file__).resolve().parents[2]
args = sys.argv[1:]
host = os.environ.get("KILONS_HOST_CC", "gcc")
if any(a.endswith((".S", ".s")) for a in args) or any(a.startswith(("-print-", "-dump")) for a in args):
    os.execvp(host, [host, *args])
tcc = os.environ.get("KILONS_TCC")
if not tcc:
    sys.exit("KILONS_TCC must name the host-built TinyCC executable")
# TCC does not implement GCC's optimization, warning or dependency flags.
# The kernel build uses a separate directory and always rebuilds on demand.
ignored = {"-ffunction-sections", "-fdata-sections", "-g", "-fno-stack-protector",
           "-fno-pic", "-fno-pie", "-MMD", "-MP"}
args = [a for a in args if a not in ignored and not a.startswith(("-W", "-O", "-std="))]
extra = ["-nostdinc", "-ffreestanding", "-mcmodel=kernel", "-mgeneral-regs-only",
         "-mno-red-zone", "-I" + str(root / "ports/tinycc/kilons-include"),
         "-I" + str(root / "kernel/include"),
         "-I" + str(root / "include"), "-I" + str(root / "system/libc/include"),
         "-include", str(root / "kernel/include/kilons/tcc_kernel.h")]
os.execv(tcc, [tcc, *extra, *args])
