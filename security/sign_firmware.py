"""Sign ESP32 firmware images for Secure Boot V2 (device integrity pillar).

Uses Espressif's espsecure.py from the PlatformIO esptool package. The
signing key is generated once, stored only under security/ (git-ignored),
and must be backed up offline: losing it means no future signed update can
be accepted by a device whose eFuse carries its digest. Burning eFuses is
deliberately NOT done by this script -- see SECURITY.md for the ceremony.

Examples (from the project root):
    python security/sign_firmware.py --generate-key
    python security/sign_firmware.py --input raqib/.pio/build/raqib/firmware.bin
    python security/sign_firmware.py --input <merged-flash-image.bin> --verify
"""
from __future__ import annotations
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SECURITY = ROOT / "security"
DEFAULT_KEY = SECURITY / "signing_key.pem"


def find_espsecure():
    override = os.environ.get("ESPSECURE_PY")
    if override and Path(override).is_file():
        return Path(override)
    pio_home = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    candidates = sorted(pio_home.glob("packages/tool-esptoolpy*/espsecure.py"))
    candidates += sorted(pio_home.glob("packages/tool-esptoolpy/**/@espsecure.py"), reverse=True)
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    found = shutil.which("espsecure.py")
    return Path(found) if found else None


def run(espsecure, *args):
    cmd = [sys.executable, str(espsecure), *args]
    print("+", " ".join(cmd))
    return subprocess.run(cmd, check=True).returncode


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, help="Firmware image to sign (app firmware.bin or a merged flash image).")
    parser.add_argument("--key", type=Path, default=DEFAULT_KEY, help="Signing key PEM (default: security/signing_key.pem).")
    parser.add_argument("--output", type=Path, help="Signed output path (default: <input>.signed.bin next to the input).")
    parser.add_argument("--generate-key", action="store_true", help="Generate a new Secure Boot V2 RSA-3072 signing key if none exists.")
    parser.add_argument("--verify", action="store_true", help="Verify the signature after signing.")
    parser.add_argument("--info", action="store_true", help="Print SignatureBlock info for an already-signed file given as --input.")
    parser.add_argument("--version", type=int, default=2, choices=(1, 2), help="Secure Boot version for key generation (default 2).")
    args = parser.parse_args()
    espsecure = find_espsecure()
    if espsecure is None:
        raise SystemExit("espsecure.py not found. Run setup_windows.bat (installs PlatformIO/esptool) or set ESPSECURE_PY.")
    key = args.key if args.key.is_absolute() else (ROOT / args.key)
    if args.generate_key:
        if key.exists():
            raise SystemExit(f"Signing key already exists: {key} (refusing to overwrite).")
        key.parent.mkdir(parents=True, exist_ok=True)
        run(espsecure, "generate_signing_key", "--version", str(args.version), str(key))
        try:
            key.chmod(0o600)
        except OSError:
            pass
        print(f"Signing key written to {key}.")
        print("Back it up OFFLINE (two copies) before burning its digest into eFuses. Never commit it.")
        if not args.input:
            return
    if args.info:
        if not args.input:
            raise SystemExit("--info requires --input <signed file>.")
        run(espsecure, "signature_info_v2", str(args.input))
        return
    if not args.input:
        raise SystemExit("--input is required (or use --generate-key alone).")
    source = args.input if args.input.is_absolute() else (ROOT / args.input)
    if not source.is_file():
        raise SystemExit(f"Input image not found: {source}. Build the firmware first (PlatformIO).")
    if not key.is_file():
        raise SystemExit(f"Signing key not found: {key}. Run with --generate-key first.")
    output = args.output or source.with_name(source.stem + ".signed.bin")
    if not output.is_absolute():
        output = ROOT / output
    run(espsecure, "sign_data", "--version", str(args.version), "--keyfile", str(key),
        "-o", str(output), str(source))
    print(f"Signed: {output}")
    if args.verify:
        run(espsecure, "verify_signature", "--version", str(args.version), "--keyfile", str(key), str(output))
        print("Signature verification passed.")
    sums = output.with_name("SHA256SUMS.txt")
    line = f"{sha256(output)}  {output.name}\n"
    with open(sums, "a", encoding="utf-8") as stream:
        stream.write(line)
    print(f"SHA-256 {line.strip()} (recorded in {sums.name})")


if __name__ == "__main__":
    raise SystemExit(main())
