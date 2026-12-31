"""Verify guest log synchronization with decorated and plain prompts."""
from guest_markers import find_marker

plain = b"hello\r\n[root@kilons /tmp]# "
colored = b"hello\r\n[\x1b[1;31mroot@kilons\x1b[0m \x1b[1;34m/tmp\x1b[0m]# "
for data in (plain, colored, b"hello\r\n[kilons@kilons /]$ "):
    assert find_marker(data, b"pksh$ ") == len(data)
    assert find_marker(data, b"hello\r\npksh$ ") == len(data)
    assert find_marker(data, b"absent") == -1
    assert find_marker(data, b"pksh$ ", len(data)) == -1
assert find_marker(b"pksh$ ", b"pksh$ ") == -1
from qemu_core_test import check_boot_markers
boot = b"\n".join((
    b"physical page allocator self-test passed", b"virtual mapping self-test passed",
    b"bootstrap heap self-test passed", b"IDT/PIC/PIT initialized",
    b"boot KILOFS module mounted read-only at /mnt/disk", b"VFS regression PASS",
    b"RAMFS regression PASS", b"independent CR3 mappings selftest PASS",
    b"P0 BOOT init process selected", b"P0 BOOT init IO and VM verified",
    b"P0 BOOT entering user iret", b"P0 BOOT first user syscall nr=",
))
check_boot_markers(boot)
try:
    check_boot_markers(b"")
except RuntimeError as error:
    assert "Missing boot markers" in str(error)
else:
    raise AssertionError("incomplete boot accepted")
print("Guest prompt synchronization and boot markers PASS")
