"""Point the firmware at this PC.

The phone hotspot gives the PC a new address every time it restarts, and the firmware has
the backend's address compiled in. This script rewrites it (in both firmware files) with the
address the PC has right now.

    python scripts/set-backend-url.py            # just update the files
    python scripts/set-backend-url.py --compile  # update and compile the firmware

The camera does not need it once firmware v2.3.0 is flashed: it then finds the backend by
itself over UDP (the backend answers on port 8001).
"""

from __future__ import annotations

import argparse
import re
import shutil
import socket
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIRMWARE_FILES = [
    ROOT / "esp32/esp32_cam_ready/esp32_cam_ready.ino",
    ROOT / "esp32/esp32_cam_firmware/secrets.h",
]
CLI = Path(
    r"C:\Users\mo321\AppData\Local\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
)


def pc_address() -> str:
    """The address of this PC on the network that has the default route."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="update the firmware's BACKEND_URL")
    parser.add_argument("--compile", action="store_true", help="compile the firmware afterwards")
    parser.add_argument("--host", help="use this address instead of the detected one")
    args = parser.parse_args()

    host = args.host or pc_address()
    url = f"http://{host}:8000"
    print(f"the backend address is {url}")

    for path in FIRMWARE_FILES:
        if not path.exists():
            print(f"skip {path} (not found)")
            continue
        text = path.read_text(encoding="utf-8")
        new = re.sub(r'#define BACKEND_URL\s+"http://[^"]+"', f'#define BACKEND_URL    "{url}"', text)
        if new != text:
            path.write_text(new, encoding="utf-8")
            print(f"updated {path.name}")
        else:
            print(f"{path.name} already points at {url}")

    if args.compile:
        if not CLI.exists():
            print("arduino-cli was not found, skipping the compile")
            return 1
        with tempfile.TemporaryDirectory(prefix="uavfw") as tmp:
            sketch = Path(tmp) / "esp32_cam_ready"
            sketch.mkdir()
            shutil.copyfile(ROOT / "esp32/esp32_cam_ready/esp32_cam_ready.ino", sketch / "esp32_cam_ready.ino")
            cmd = [str(CLI), "compile", "--fqbn", "esp32:esp32:esp32cam", "esp32_cam_ready"]
            print(" ".join(cmd))
            return subprocess.run(cmd, cwd=tmp).returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
