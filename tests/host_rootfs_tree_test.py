import os
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path(sys.argv[1])
with tempfile.TemporaryDirectory(prefix="kilons-stage-") as temp:
    root = Path(temp)
    tree = root / "stage"
    (tree / "usr/bin").mkdir(parents=True)
    (tree / "usr/share").mkdir()
    tool = tree / "usr/bin/tool"
    tool.write_bytes(b"payload")
    tool.chmod(0o751)
    empty = tree / "usr/share/empty"
    empty.touch()
    empty.chmod(0o640)
    os.symlink("tool", tree / "usr/bin/link")
    image = root / "image"
    subprocess.run([build / "mkrootfs.kilofs", image, "1024", "--tree", tree], check=True)
    subprocess.run([build / "fsck.kilofs", image], check=True)
    subprocess.run([build / "host_rootfs_tree_test", image], check=True)
    collision = tree / "bin"
    collision.mkdir()
    (collision / "duplicate").write_bytes(b"a")
    failed = root / "failed"
    result = subprocess.run(
        [build / "mkrootfs.kilofs", failed, "1024", "/bin/duplicate=+%s" % tool,
         "--tree", tree], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    assert result.returncode != 0 and not failed.exists(), "collision must reject and remove incomplete image"
    print("KILOFS staged tree collision rejection PASS")
