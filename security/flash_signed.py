"""Flash a Secure Boot V2 signed firmware image to one board.

Signs the already-built app image with security/sign_firmware.py (key in
security/signing_key.pem, generated once), verifies the signature, then
writes the signed app image at the ESP32-S3 Arduino app offset (0x10000)
with esptool. Build first with PlatformIO; this script never builds.

Examples (repo root):
    python security/flash_signed.py --role raqib --port COM7
    python security/flash_signed.py --role markaz --port COM5
    python security/flash_signed.py --role haris --port COM6
"""
from __future__ import annotations
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KEY = ROOT / "security" / "signing_key.pem"
APP_OFFSET = "0x10000"  # default ESP32-S3 Arduino app partition offset
BUILD_BINS = {
    "raqib": ROOT / "raqib/.pio/build/raqib/firmware.bin",
    "markaz": ROOT / "markaz/firmware/.pio/build/markaz/firmware.bin",
    "haris": ROOT / "markaz/firmware/.pio/build/haris/firmware.bin",
    "haris_link_test": ROOT / "markaz/firmware/.pio/build/haris_link_test/firmware.bin",
}


def find_esptool():
    override = os.environ.get("ESPTOOL_PY")
    if override and Path(override).is_file():
        return Path(override)
    pio_home = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    for candidate in sorted(pio_home.glob("packages/tool-esptoolpy*/esptool.py")):
        if candidate.is_file():
            return candidate
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--role", choices=sorted(BUILD_BINS), required=True)
    parser.add_argument("--port", required=True, help="USB serial port, e.g. COM7")
    parser.add_argument("--key", type=Path, default=KEY)
    parser.add_argument("--dry-run", action="store_true", help="Sign and verify only; do not write to the board.")
    args = parser.parse_args()
    source = BUILD_BINS[args.role]
    if not source.is_file():
        raise SystemExit(f"Built firmware not found: {source}. Run the PlatformIO build for role {args.role} first.")
    key = args.key if args.key.is_absolute() else ROOT / args.key
    if not key.is_file():
        raise SystemExit(f"Signing key not found: {key}. Run: python security/sign_firmware.py --generate-key")
    signed = source.with_name(source.stem + ".signed.bin")
    sign_cmd = [sys.executable, str(ROOT / "security/sign_firmware.py"),
                "--input", str(source), "--key", str(key), "--output", str(signed), "--verify"]
    print("+", " ".join(sign_cmd))
    subprocess.run(sign_cmd, check=True)
    if args.dry_run:
        print(f"Dry run: signed image ready at {signed} (not flashed).")
        return 0
    esptool = find_esptool()
    if esptool is None:
        raise SystemExit("esptool.py not found. Run setup_windows.bat or set ESPTOOL_PY.")
    cmd = [sys.executable, str(esptool), "--chip", "esp32s3", "--port", args.port,
           "write_flash", APP_OFFSET, str(signed)]
    print("Flashing signed image; close serial monitors first.")
    print("+", " ".join(cmd))
    return subprocess.call(cmd)


if __name__ == "__main__":
    raise SystemExit(main())
