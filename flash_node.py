"""Upload one explicitly chosen role using the checked shared configuration."""
import argparse
from pathlib import Path
import subprocess
import sys
from configure_link import ROOT, check_pair

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--role", choices=("raqib", "markaz"), required=True)
    parser.add_argument("--port", required=True)
    parser.add_argument("--signed", action="store_true",
                        help="Flash the Secure Boot signed image (build first; see security/flash_signed.py).")
    args = parser.parse_args()
    check_pair()
    if args.signed:
        print(f"Flashing SIGNED {args.role.upper()} image to {args.port}; close serial monitors first.", flush=True)
        return subprocess.call([sys.executable, str(ROOT / "security/flash_signed.py"),
                                "--role", args.role, "--port", args.port])
    from serial.tools import list_ports
    found = {p.device.lower(): p for p in list_ports.comports()}
    device = found.get(args.port.lower())
    if device is None:
        raise ValueError("USB port not found. Run the PlatformIO device list command.")
    if "BTHENUM" in device.hwid.upper() or "BLUETOOTH" in device.description.upper():
        raise ValueError("Selected port is Bluetooth, not the board's USB port.")
    project = ROOT / ("raqib" if args.role == "raqib" else "markaz/firmware")
    print(f"Uploading {args.role.upper()} to {args.port}; close serial monitors first.", flush=True)
    return subprocess.call([sys.executable, "-m", "platformio", "run", "-d", str(project),
                            "-e", args.role, "-t", "upload", "--upload-port", args.port])

if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as error:
        print("Upload not started:", error)
        raise SystemExit(1)
