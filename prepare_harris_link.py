r"""Compatibility shim (superseded).

This script used to install the Harris OLED / radio-diagnostics update
(integration 3.1.4) by patching files in an existing project folder. Those
changes are now part of this repository itself -- including the AES-128-GCM
radio security layer that replaced the old JSON/HMAC Harris protocol -- so
there is nothing left to patch. Run it in an up-to-date folder and it simply
reports that; use configure_link.bat + flash_harris.bat as documented in
README.md / SECURITY.md.
"""
from pathlib import Path
import argparse
import sys


def apply(root, check=False):
    root = root.resolve()
    if (root / "markaz/firmware/include/secure_frame.h").is_file():
        print("Secure Harris/Markaz integration is already present in this folder.")
        print("Next: configure_link.bat, then flash_harris.bat <COM port> and flash_markaz.bat <COM port>.")
        return
    raise ValueError(
        "This folder predates the integrated Harris OLED update. "
        "Use the current project folder instead of patching this one."
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", type=Path, default=Path.cwd())
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    try:
        apply(args.target, args.check)
    except (OSError, ValueError) as error:
        print("Update not completed:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
