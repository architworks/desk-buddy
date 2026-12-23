"""Gives the board its Wi-Fi and server details over USB, instead of the phone page.

    python tools/settings_over_usb.py --wifi ~/buddy-wifi.txt --port /dev/cu.usbserial-1130

Run it with ESP-IDF activated. The Wi-Fi file has two lines, name=... and
password=..., and belongs outside this repo. The token comes from server/.env.
This replaces everything the board had saved, including its alarms.
"""

import argparse
import csv
import socket
import subprocess
import sys
import tempfile
from pathlib import Path

NVS_AT, NVS_SIZE = "0x9000", "0x5000"       # the nvs line in partitions.csv
ENV = Path(__file__).parents[2] / "server" / ".env"


def read(path: Path) -> dict[str, str]:
    lines = path.expanduser().read_text().splitlines()
    pairs = (line.split("=", 1) for line in lines if "=" in line and not line.startswith("#"))
    return {name.strip(): value.strip() for name, value in pairs}


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--wifi", type=Path, required=True)
    parser.add_argument("--port", required=True)
    parser.add_argument("--server", help="default: this computer, by name, on port 8000")
    parser.add_argument("--volume", type=int, default=60)
    args = parser.parse_args()

    wifi, token = read(args.wifi), read(ENV).get("BUDDY_TOKEN", "").strip("\"'")
    if not wifi.get("name") or not token:
        sys.exit("The Wi-Fi name or BUDDY_TOKEN is missing")
    computer = socket.gethostname().removesuffix(".local")
    server = args.server or f"ws://{computer}.local:8000/ws"

    with tempfile.TemporaryDirectory() as folder:        # deleted at the end: it holds your password
        table, image = Path(folder, "nvs.csv"), Path(folder, "nvs.bin")
        with table.open("w", newline="") as file:
            csv.writer(file).writerows([
                ("key", "type", "encoding", "value"),
                ("buddy", "namespace", "", ""),
                ("wifi_name", "data", "string", wifi["name"]),
                ("wifi_password", "data", "string", wifi.get("password", "")),
                ("server", "data", "string", server),
                ("token", "data", "string", token),
                ("volume", "data", "i32", args.volume),
            ])
        made = subprocess.run(
            [sys.executable, "-m", "esp_idf_nvs_partition_gen", "generate", table, image, NVS_SIZE],
            capture_output=True, text=True,
        )
        if made.returncode:
            sys.exit("Couldn't make the settings image")   # its own message could show the password
        subprocess.run(
            [sys.executable, "-m", "esptool", "--port", args.port, "--baud", "115200",
             "write-flash", NVS_AT, image], check=True,
        )
    print(f"The board now knows the Wi-Fi called {wifi['name']} and the server {server}")


if __name__ == "__main__":
    main()
