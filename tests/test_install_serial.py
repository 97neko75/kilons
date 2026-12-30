#!/usr/bin/env python3
"""Regression tests for the installer serial transcript parser."""
import unittest

from qemu_install_test import install_disks


class InstallSerialTest(unittest.TestCase):
    def test_installer_output(self):
        # This is the exact spacing emitted by kilons-install.c.
        serial = (b"Select a disk for installation\r\n"
                  b"1. /dev/disk0  128 MiB  table=0\r\n"
                  b"Disk number (empty to cancel): ")
        self.assertEqual(install_disks(serial), [(b"1", b"/dev/disk0")])

    def test_multiple_disks_and_whitespace(self):
        serial = (b"  1.\t/dev/disk12\t8192 MiB\ttable=2\n"
                  b"2. /dev/disk3  256 MiB  table=0\r\n")
        self.assertEqual(install_disks(serial),
                         [(b"1", b"/dev/disk12"), (b"2", b"/dev/disk3")])

    def test_unrelated_or_incomplete_output(self):
        serial = (b"warning: 1. /dev/disk0 128 MiB table=0\r\n"
                  b"1. /dev/disk0p1 128 MiB table=0\r\n"
                  b"2. /dev/disk1 128 MiB table=\r\n")
        self.assertEqual(install_disks(serial), [])


if __name__ == "__main__":
    unittest.main()
