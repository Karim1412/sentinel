# Oued Sentinel — Raqib and Markaz integration 3.2 (cybersecurity release)

This package adapts the uploaded Node B sensor sender to the existing Markaz v3 receiver. Raqib transmits authenticated, encrypted LoRa frames (**AES-128-GCM**, see “Cyber security” below and `SECURITY.md`). Markaz alone connects to Wi-Fi/MQTT **over TLS** and runs the warning calculations. The included dashboard reads Markaz through MQTT over TLS.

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
- **Cybersecurity (slides 09–10, implemented):** AES-128-GCM binary LoRa frames with pairwise keys, boot-epoch + counter anti-replay, expiry and plausibility checks; MQTT over TLS with a least-privilege ACL and separate device/dashboard accounts; audit logging; tamper-switch inputs; and Secure Boot V2 firmware signing (`security/sign_firmware.py`). Plaintext JSON on the radio is no longer accepted. See `SECURITY.md`; the summary is in “Cyber security” below.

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
   - All roles get SF7, BW125 kHz, CR4/5, sync 0x12, preamble 8, CRC on, IQ inversion off, explicit header, and 14 dBm TX power (SF6/BW500 at 5 dBm lost Harris frames on bench-tested Heltec V3 boards).
   - The wizard asks whether a Harris board is in use; answer yes to let Markaz send it status.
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

On the radio the four sensor values travel inside the encrypted binary telemetry payload (16 B) with an authenticated sample time, age and tamper flag — there is no plaintext or legacy-JSON mode any more (`allow_legacy_json` must be false). The JSON example above is the *decoded* shape only, retained so the sensor meaning stays readable. The flat `src/boot/seq/ms/age_ms` ordering information is now carried by the authenticated header (node, boot epoch, counter) plus the encrypted sample time/age; sequence checking is backed by cryptography, not by trust in cleartext fields.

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

## Cyber security

Implemented from the cybersecurity slides (09 “Trusted data before physical
action”, 10 “Secure every frame, spend few bytes”). Full operator detail,
provisioning commands and residual risks: **`SECURITY.md`**. In short:

**Radio link — AES-128-GCM, pairwise keys, anti-replay.** Every LoRa frame
is `header(11 B, authenticated AAD: node 2 B ‖ type 1 B ‖ boot epoch 4 B ‖
counter 4 B) ‖ encrypted payload ‖ GCM tag`. The 12-byte nonce
(`node ‖ epoch ‖ counter ‖ 0x0000`) is rebuilt by the receiver and never
sent; the epoch is bumped in flash on every reboot so no (key, nonce) pair
repeats. Telemetry uses an 8-byte tag (35 B/frame, vs ≈90 B JSON); alerts
and acknowledgements use the full 16-byte tag (alert 47 B with telemetry evidence echo, ack 39 B). Raqib↔Markaz and
Markaz↔Harris use **different** AES-128 keys — a stolen Harris cannot forge
Raqib readings. Receivers verify the tag first, then epoch/counter replay
state, then expiry, then plausibility; a forged, replayed, stale or
implausible frame is dropped and serial-logged (`[SEC] REJECT …`), and
Markaz’s local warning rules keep the final say over display/barrier state.
`configure_link.bat --rotate-keys` rotates both link keys.

**Gateway access — MQTT over TLS + ACL + audit.** Markaz verifies the
broker certificate (CA embedded at configure time) and refuses plaintext
when TLS is on; the dashboard does the same with its **own** MQTT account.
`markaz/broker_setup.py` generates the local CA/broker certificate, hashed
passwords and the least-privilege ACL (device: publish state/presence,
subscribe requests only; dashboard: read state, publish requests only).
Broker and dashboard write audit logs; the dashboard still binds
127.0.0.1 only.

**Device integrity — signed updates.** `security/sign_firmware.py`
generates a Secure Boot V2 RSA-3072 signing key, signs firmware images and
verifies the signatures. Secure Boot V2 eFuse burning and flash encryption
are a deliberate, documented bench ceremony in `SECURITY.md` (irreversible —
the repo does not automate it). Harris images contain only their link key
and radio profile — no Wi-Fi/MQTT credentials.

**Physical access — tamper evidence.** Optional enclosure tamper-switch
inputs (`tamper_gpio`, default disabled) on Raqib, Markaz and Harris:
assertions travel inside authenticated frames, are serial-logged, appear in
the Markaz snapshot (`tamper_raqib`/`tamper_markaz`), and make Harris show
`TAMPER WARNING`. With the link lost past its TTL the sign shows
`WARNING LINK LOST` — never a forged all-clear.

The teammate's PSK and private-key file are NOT included. Raqib has no MQTT
credentials. Markaz generates its own local headers (including link keys)
from private settings on your computer. Do not commit generated headers,
private settings, broker private keys, signing keys or backup files; the
supplied ignore rules cover them.

Main firmware: raqib/src/main.cpp and markaz/firmware/src/main.cpp. Secure
frame format: `secure_frame.h` (identical in both firmware projects).
Shared setup: configure_link.py. Firmware signing: security/sign_firmware.py.
Sensor, packet and security tests: tests/ and markaz/tests/.
Review: REVIEW.md. Validation results: VALIDATION.md and reports/.
