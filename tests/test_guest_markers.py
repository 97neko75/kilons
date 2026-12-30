"""Verify guest log synchronization with decorated and plain prompts."""
from guest_markers import find_marker

plain = b"hello\r\n[root@kilons /tmp]# "
colored = b"hello\r\n[\x1b[1;31mroot@kilons\x1b[0m \x1b[1;34m/tmp\x1b[0m]# "
for data in (plain, colored, b"hello\r\n[kilons@kilons /]$ "):
    assert find_marker(data, b"pks$ ") == len(data)
    assert find_marker(data, b"hello\r\npks$ ") == len(data)
    assert find_marker(data, b"absent") == -1
    assert find_marker(data, b"pks$ ", len(data)) == -1
assert find_marker(b"pks$ ", b"pks$ ") == -1
print("Guest prompt synchronization PASS")
