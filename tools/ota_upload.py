"""Send a firmware file to the scoreboard over Wi-Fi: ota_upload.py FIRMWARE ADDRESS"""
import re
import subprocess
import sys
from pathlib import Path

firmware, address = sys.argv[1], sys.argv[2]
secrets = Path(__file__).resolve().parent.parent / "include" / "secrets.h"
match = secrets.exists() and re.search(r'^#define\s+OTA_PASSWORD\s+"([^"\\]+)"', secrets.read_text(), re.M)
if not match:
    sys.exit("Set OTA_PASSWORD in include/secrets.h first.")

# The password goes to curl on stdin, so it doesn't show in the process list.
result = subprocess.run(
    ["curl", "--config", "-", "--silent", "--show-error", "--fail", "--max-time", "180",
     "--form", f"firmware=@{firmware}", f"http://{address}/update"],
    input=f'user = "ota:{match.group(1)}"\n', text=True, capture_output=True)
if result.returncode or result.stdout != "OK":
    sys.exit(f"Update failed: {result.stderr.strip() or result.stdout}")
print(f"Updated {address}; it is restarting.")
