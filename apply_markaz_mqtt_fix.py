r"""Repair the Markaz MQTT JSON buffer bug, preserving the current configuration.

From the existing project folder:
    py -3.12 .\apply_markaz_mqtt_fix.py --target .
Then close the serial monitor, flash Markaz, and restart start_markaz.bat.
"""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import os
from pathlib import Path
import shutil
import sys

OLD = b"deserializeJson(networkDoc,networkBuffer,length)"
NEW = b"deserializeJson(networkDoc,static_cast<const char*>(networkBuffer),length)"


def apply(target: Path, check: bool = False) -> None:
    target = target.resolve()
    candidates = [target / "markaz/firmware/src/main.cpp", target / "firmware/src/main.cpp"]
    candidates = [p for p in candidates if p.is_file()]
    if len(candidates) != 1:
        raise ValueError("Open the existing project folder containing flash_markaz.bat, then run this script there.")
    source = candidates[0]
    source.resolve().relative_to(target)
    original = source.read_bytes()
    if NEW in original and OLD not in original:
        print("The MQTT JSON fix is already present. Reflash Markaz if you have not done so.")
        return
    if original.count(OLD) != 1 or b"void mqttMessage(" not in original:
        raise ValueError("This firmware does not match the expected MQTT code. No files were changed.")
    callback = original.split(b"void mqttMessage(", 1)[1].split(b"\nvoid networkTask(", 1)[0]
    if OLD not in callback:
        raise ValueError("The expected expression is outside the MQTT callback. No files were changed.")
    print("Firmware:", source)
    if check:
        print("Compatible: the MQTT buffer correction can be applied.")
        return
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S-%f")
    backup = source.with_name(source.name + ".mqtt-fix-" + stamp + ".bak")
    with backup.open("xb") as stream:
        stream.write(original)
    temporary = source.with_name(source.name + ".mqtt-fix-" + stamp + ".tmp")
    try:
        with temporary.open("xb") as stream:
            stream.write(original.replace(OLD, NEW, 1))
        shutil.copymode(source, temporary)
        os.replace(temporary, source)
    finally:
        if temporary.exists():
            temporary.unlink()
    if source.read_bytes() != original.replace(OLD, NEW, 1):
        raise OSError("Verification failed. The original is preserved in: " + str(backup))
    print("MQTT JSON fix applied and verified.")
    print("Original firmware backup:", backup)
    print("Wi-Fi, MQTT credentials, LoRa settings, and sensor calibration were preserved.")
    print("Next: close the Markaz serial monitor, run flash_markaz.bat with its COM port,")
    print("then restart start_markaz.bat. Raqib does not need reflashing.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", type=Path, default=Path.cwd(), help="Existing Raqib/Markaz project folder")
    parser.add_argument("--check", action="store_true", help="Check compatibility without changing files")
    args = parser.parse_args()
    try:
        apply(args.target, args.check)
    except (OSError, ValueError) as error:
        print("Cannot apply fix:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
