"""用不同进程检查同一个临时工作区的待重启版本和实际版本。"""
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    exe, runtime, packages, successor, key = sys.argv[1:]
    with tempfile.TemporaryDirectory(prefix="loom-platform-") as directory:
        root = Path(directory).resolve(strict=True)
        (root / ".isolated").touch()
        for stage in ("stage-update", "verify-restart"):
            subprocess.run([exe, runtime, packages, stage, key, successor, root], check=True, timeout=100)


if __name__ == "__main__":
    main()
