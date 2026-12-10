# Oued Sentinel — Raqib and Markaz integration 3.1

This package adapts the uploaded Node B sensor sender to the existing Markaz v3 receiver. Raqib transmits LoRa JSON. Markaz alone connects to Wi-Fi/MQTT and runs the warning calculations. The included dashboard reads Markaz through MQTT.

Use the scripts in THIS TOP-LEVEL FOLDER. The markaz subfolder also retains its original tools, but the top-level scripts use one Python environment and check that both roles share the same configuration.

## What changed

- Replaced the teammate's encrypted binary ping/pong session with Markaz-compatible JSON packets. Raqib no longer waits for a handshake or a pong from a receiver that does not implement that protocol.
- Kept the existing sensor pins and OLED connections. Standardized the firmware toolchain to Arduino ESP32 2.0.17 and RadioLib 7.1.2 through PlatformIO.
- Kept raw soil and rain ADC values. The earlier hard-coded percentage endpoints are not treated as calibration.
- Sent filtered ultrasonic distance. Markaz computes depth only after a measured sensor mounting datum is supplied.
- Removed the first-echo automatic dry-ground baseline and the import of its saved NVS value. Starting the board over existing water no longer defines that water as zero depth.
- Used one-second, DC-removed microphone RMS in dBFS, with missing/constant/clipped capture reported as null.
- Added boot ID, sequence, sample uptime and sample age to the four sensor keys. Markaz rejects duplicate/out-of-order data and resets its history on reboot.
- Sent fresh readings roughly every 10–11 seconds, with jitter and an engineering airtime cap, instead of rapid ping/pong tests.
- Added one configuration wizard, configuration consistency checks, separate upload commands, and a credential-safe Git ignore file.

## Start on Windows

1. Extract the ZIP to a NEW folder, for example C:\Users\Karim\Downloads\OUED_SENTINEL_Raqib_Markaz_v3_1. Keep the existing working project as a backup.
2. Open that folder in VS Code and open PowerShell.
3. Install Python 3.12 x64 if needed, then run:

```powershell
.\setup_windows.bat
```

4. Import existing Markaz Wi-Fi/MQTT settings without changing the old project:

```powershell
.\configure_link.bat --import-markaz "C:\Users\Karim\Downloads\OUED_SENTINEL_Markaz_v3"
```

Replace the path with the folder containing your existing Markaz v3 configure.py and config/private.json. This import is for the Markaz v3 project, not the older direct-MQTT oued_sentinel_iot format.

If there is no configured Markaz v3 folder, use:

```powershell
.\configure_link.bat
```

You will enter the existing Wi-Fi name, password, computer LAN IPv4, and MQTT credentials locally. They are not sent to Raqib.

5. Complete the shared radio/sensor setup:
   - Check the hardware markings on BOTH boards. The uploaded teammate code uses 433.92 MHz, while the earlier shopping link describes an 868 MHz variant. “Both are the same” does not determine which band they are.
   - Choose low for the 433/470 MHz hardware family or high for the 868/915 MHz hardware family, and enter the actual matching channel frequency. There is no default frequency.
   - Both roles get SF6, BW500 kHz, CR4/5, sync 0x12, preamble 8, CRC on, IQ inversion off, explicit header, and 5 dBm TX power.
   - Mark disabled any sensor that is not connected.
   - Enter the sensor-face height above your chosen water zero only if it is measured. Enter all four water warning thresholds or leave all four unknown.
   - Rain dry/wet ADC and quiet/strong microphone dBFS references can remain unknown. Do not enter guessed units or the example sensor values as calibration.
   - Harris is disabled for this initial link test.

Band validation checks the supported hardware families; it does not certify a deployment channel. Use the matching antennas for the actual board variant.

6. Identify the USB ports:

```powershell
.\.venv\Scripts\python.exe -m platformio device list
```

Connect one board at a time if you need to identify the ports. The following port numbers are examples only.

7. Close serial monitors, connect RAQIB, and upload its role:

```powershell
.\flash_raqib.bat COM7
```

8. Connect MARKAZ and upload its role:

```powershell
.\flash_markaz.bat COM5
```

Do not upload the teammate's old NodeA_Receiver sketch to Markaz. The included Markaz firmware is the MQTT-connected receiver.

9. Power both boards with the correct LoRa antennas connected. Inspect each board in its own terminal:

```powershell
.\monitor.bat COM7
```

Raqib should show its shared radio profile, [TX JSON], and [TX OK]. TX OK means the radio transmitted; it does not prove receiver delivery.

```powershell
.\monitor.bat COM5
```

Markaz should show LoRa ready and then RAQIB received #1, #2, etc. The increasing receiver count confirms accepted packets. A “mounting_datum_required” water status is expected when you have not entered a reference height.

10. Keep your existing Mosquitto broker running. Stop the old dashboard process with Ctrl+C so port 8765 is free, then start the new dashboard:

```powershell
.\start_markaz.bat
```

Open http://127.0.0.1:8765 and check:

```powershell
$d = Invoke-RestMethod "http://127.0.0.1:8765/api/status"
$d | Select-Object live, mqtt_connected, markaz_connected
$d.data.raw | ConvertTo-Json
$d.data.units | ConvertTo-Json
$d.data.link | ConvertTo-Json
$d.data.water | ConvertTo-Json
```

The dashboard needs Markaz's live MQTT reports. Raqib never connects to the broker. USB serial monitoring alone is enough to verify LoRa reception.

## Exact sensor contract

| JSON key | Actual meaning in this release | Markaz unit |
|---|---|---|
| humidity | Median of nine soil-probe ADC readings, 0–4095 | adc |
| raindrop | Median of nine rain-plate ADC readings, 0–4095 | adc |
| water_level | Filtered sensor-to-surface DISTANCE, 2–400 cm; null for missing/unstable echoes | distance_cm |
| rain_sound | One-second INMP441 RMS dBFS after removing DC; null for missing/invalid capture | dbfs |

The humidity key is retained for compatibility. It is not air humidity, volumetric soil water content, or a calibrated percentage.

An illustrative packet, NOT data emitted by a simulation mode:

```json
{"humidity":1975,"raindrop":789,"water_level":67.5,"rain_sound":-32.8,"src":"raqib","boot":"0123456789abcdef","seq":12,"ms":120000,"age_ms":4}
```

With a measured mounting datum of 100 cm, Markaz derives water depth as 100 - 67.5 = 32.5 cm. The dashboard's data.raw.water_level remains the original distance; data.water.level_cm is the derived depth.

Sound values are usually negative dBFS. The earlier positive example 72 is not a dBFS reading and must not be substituted for a measured microphone value.

The four original sensor keys are always present. The extra flat fields provide ordering/freshness information and are supported by Markaz v3. To use only four keys, deliberately set include_metadata to false in config/link.json and allow_legacy_json to true in markaz/config/local.json, run configure_link.bat --regenerate, and reflash/restart both roles. This removes source sequencing checks.

## Existing wiring retained

| Connection | Raqib GPIO |
|---|---|
| Rain module AO | 2 |
| Soil module AO | 3 |
| HC-SR04 TRIG | 4 |
| HC-SR04 ECHO, through existing voltage divider | 5 |
| INMP441 SCK | 6 |
| INMP441 WS | 7 |
| INMP441 SD | 41 |
| INMP441 L/R | GND (left channel) |
| OLED SDA / SCL / reset / active-low power | 17 / 18 / 21 / 36 |

Rain, soil and INMP441 modules use 3.3 V as in the teammate's guide. HC-SR04 uses 5 V; its ECHO must pass through the voltage divider before GPIO5. The board grounds and sensor grounds must be connected. No sensor is wired to Markaz.

Serial command s prints Raqib's current readings. Command u deliberately toggles ultrasonic acquisition. The old b command no longer sets a baseline; it directs you to configure the datum on Markaz. The boot button is not used to silently change measurement modes.

## Later changes

- When the PC IP or Wi-Fi changes: run update_network.bat, flash only Markaz again, and restart start_markaz.bat.
- To inspect configuration consistency: configure_link.bat --check.
- To deliberately change a threshold, datum or reference: edit markaz/config/local.json, run configure_link.bat --regenerate, flash Markaz, and restart its server.
- Re-running the interactive wizard starts the sensor interpretation setup again and clears old references/thresholds before asking for new ones. Timestamped local backups are created.
- To enable Harris later, first confirm its matching firmware/radio settings and authentication key; use markaz/HARIS_INTERFACE.md. This package does not implement CYD, speaker, camera or road barrier hardware.

## What these readings can and cannot establish

Rain-plate wetness and microphone activity remain relative sensor indications. They do not establish calibrated rainfall intensity in mm/h. The overflow countdown uses a sustained measured water rise and a chosen overflow height, assuming the rise continues. It needs about two minutes of usable history and may remain unavailable for unstable or falling levels. It is not a trained rainfall forecast.

ADC readings alone cannot establish whether a probe is physically connected. Disable absent analog probes in configuration. Acoustic correctness, ultrasonic response over real water, and over-the-air range/delivery still need tests on your physical installation.

## Security and source files

This compatibility release sends plaintext JSON. The original encrypted handshake and ping/pong protocol have been removed because Markaz v3 does not implement them. Sequence checking is not authentication.

The teammate's PSK and private-key file are NOT included. Raqib has no MQTT credentials. Markaz generates its own local header from private settings on your computer. Do not commit generated headers, private settings or backup files; the supplied ignore rules cover them.

Main firmware: raqib/src/main.cpp and markaz/firmware/src/main.cpp.
Shared setup: configure_link.py.
Sensor and packet tests: tests/.
Review: REVIEW.md.
Validation results: VALIDATION.md and reports/.
