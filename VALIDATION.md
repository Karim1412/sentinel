# Validation — Raqib/Markaz integration 3.1

Validated on 2026-12-09 using Python 3.12, PlatformIO 6.1.18, GCC host tests with AddressSanitizer/UndefinedBehaviorSanitizer, and the ESP32-S3 cross compiler.

| Check | Result |
|---|---|
| Raqib Heltec V3 firmware | Build passed; RAM 20,636 bytes; application flash 364,989 bytes |
| Markaz Heltec V3 firmware | Build passed; RAM 71,692 bytes; application flash 769,501 bytes |
| New link/sensor/configuration tests | 26 passed |
| Existing Markaz regression tests | 30 passed |
| Real TCP MQTT and HTTP test for the new raw sensor contract | Passed using a temporary authenticated local broker and simulated Markaz transport |
| Original PSK exclusion | Original key declaration/bytes were checked against deliverable candidates; no original key included |

The native test executes the actual Raqib JSON encoder, actual Markaz parser, sequence guard, water-level engine and snapshot generator. It covers invalid/missing values, packet size, duplicate rejection, reboot history reset, distance-to-depth conversion, missing datum, stale water data, and a conditional level-rise projection. That generated snapshot also passes through the real Python MQTT bridge and HTTP API.

Signal-processing tests cover ultrasonic timeouts, invalid ranges, stale echoes, isolated jumps, DC-offset removal, a known synthetic sine RMS, incomplete audio windows, constant/zero buffers and clipping. Configuration tests cover both supported radio hardware families, mismatched frequency/band pairs, unit/profile drift, exclusion of credentials from the Raqib header, and preservation of network settings.

Both firmware builds used generated synthetic configuration solely for compilation. Those local configuration files and the resulting binaries are excluded from the ZIP. The delivered example configuration keeps transmission disabled until the shared setup is completed.

The test broker is software-only and isolated on localhost. Tests do not transmit over LoRa or operate physical sensors, warnings, speakers or relays. No hardware radio reception, antenna range, actual microphone alignment, installed sensor calibration, or forecast accuracy is claimed. Windows batch launchers were reviewed but not executed on Windows in this environment.

The test broker's password library emitted one Python 3.12 deprecation warning about crypt removal in Python 3.13. It did not affect the passing tests; the documented environment is Python 3.12.

## Reproduce software checks

From the extracted package on a Linux development host with g++ and OpenSSL development headers:

1. Create a Python 3.12 virtual environment and install requirements-dev.txt.
2. Install firmware dependencies using PlatformIO, or run both build commands below.
3. Run the test suites separately:

    python -m pytest -q tests

    python -m pytest -q markaz/tests

4. Build:

    python -m platformio run -d raqib -e raqib

    python -m platformio run -d markaz/firmware -e markaz

Without generated local configuration, these commands build the inactive example profiles. The Windows upload scripts require matching generated configuration before flashing. Complete configure_link.bat on the actual installation.

Build and test logs are in reports/. Read README.md for the physical bench acceptance procedure.
