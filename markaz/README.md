# Oued Sentinel — Markaz 3.0

> Integration 3.1: use the scripts and README in the parent folder for this Raqib/Markaz pair. The sections below also document the original standalone Markaz workflow.
Markaz is now the only ESP32 with Wi-Fi/MQTT. It receives your teammate’s four-field Raqib JSON over LoRa, computes the water-level trend and warning status on the ESP32, and provides results to the PC dashboard and to Harris over LoRa. The PC records and displays these results; it does not replace Markaz’s computation.

This is a **new standalone folder**. Keep the earlier `oued_sentinel_iot` project as a backup. Do not run its old gateway/dashboard at the same time as this server on port 8765. You can keep using its working MQTT broker.

```mermaid
flowchart TD
  R["Raqib: sensors + JSON"] -->|LoRa| M["Markaz: level trend + warning logic"]
  M -->|Wi-Fi / MQTT| B["PC broker"]
  B --> D["Live dashboard + recording"]
  M -->|LoRa status + voice ID| H["Harris receiver"]
  H --> V["CYD display + MAX98357A audio"]
  H -. "Later Harris integration" .-> C["Local camera and relay logic"]
```

## Start with the test that can work now

The integration now defines raw ADC / raw ADC / distance_cm / dbfs and supplies one shared radio configuration. The physical band/channel, mounting datum, and warning thresholds still require your installation information. The isolated USB test below is optional and must be followed by the parent configure_link.bat before returning to live LoRa. Test mode is clearly marked, uses its own MQTT topics/database, and disables LoRa transmission and reception.

1. Extract this ZIP into Downloads. Open PowerShell in `OUED_SENTINEL_Markaz_v3`. Connect your Heltec V3 by USB data cable. Use your existing working MQTT broker.
2. Run:

```powershell
cd "C:\Users\Karim\Downloads\OUED_SENTINEL_Markaz_v3"
.\setup_windows.bat
.\configure_markaz.bat --demo
```

Enter the Wi-Fi name/password, **the PC’s current LAN IPv4 address for Markaz**, and the existing MQTT credentials. For the dashboard’s broker host, keep `127.0.0.1` when the broker runs on this same PC. Use `ipconfig` to find the IPv4 under the active Wi-Fi/Ethernet adapter. The PC and Markaz must be on a network that permits communication between them.

3. Find the USB port, then upload **Markaz only**:

```powershell
.\.venv\Scripts\python.exe -m platformio device list
.\flash_markaz.bat COM5
```

`COM5` is an example; use the current USB port. A Bluetooth COM port is not the board. Close any serial monitor before flashing. If automatic bootloader entry fails: hold BOOT, tap RESET, release BOOT, then retry using the newly enumerated USB port if it changed.

4. In one terminal start the gateway/dashboard and leave it open:

```powershell
.\start_markaz.bat
```

Open [the dashboard](http://127.0.0.1:8765). This single server supplies both the gateway and the web page.

5. In a second terminal, in the same folder, send synthetic rising-water measurements:

```powershell
.\test_markaz.bat COM5
```

Do not open a second monitor on that port. The test script prints the serial log itself. The synthetic level starts at 10 cm and rises 9 cm/min. After roughly two minutes, a consistent trend permits a countdown; the **synthetic** 50 cm overflow threshold is crossed at roughly 267 seconds. Other test thresholds are 20/30/40 cm. These values describe a software test, not your wadi. The test ends after five minutes; readings become stale after the configured timeout.

Other quick tests:

```powershell
.\.venv\Scripts\python.exe serial_test.py --port COM5 --scenario overflow --seconds 15
.\.venv\Scripts\python.exe serial_test.py --port COM5 --scenario invalid --seconds 15
```

An overflow warning is held through missing/invalid readings. Stable lower readings need a valid trend, a recovery interval, and hysteresis before clearing it. Refreshing the dashboard does not clear a warning.

## Switch to your teammate’s real Raqib

Give your teammate `RAQIB_INTERFACE.md`. This release accepts this packet shape without requiring our old binary protocol:

```json
{"humidity":65,"raindrop":50,"water_level":32.5,"rain_sound":72}
```

Those numbers alone do **not** specify units. In live mode the default is `unknown`: raw readings can be received and recorded, while level/forecast conversion remains unavailable until configured. `humidity` is a **soil-moisture** input, not ambient relative humidity or calibrated VWC. Positive `rain_sound:72` must not be treated as dBFS.

Once you have the confirmed settings, run:

```powershell
.\configure_markaz.bat --live
.\flash_markaz.bat COM5
.\start_markaz.bat
```

Switching from test to live deliberately discards synthetic units, references, and level thresholds. Supply:

| Setting | Required meaning |
|---|---|
| Radio | Frequency, SF, bandwidth, coding rate, sync word, preamble, CRC and IQ convention; match Raqib exactly. Explicit LoRa header mode is required. |
| Send interval | Set the stale timeout to at least three normal packet intervals. |
| Soil moisture | Raw ADC or relative percent; never label this as VWC without calibration. |
| Rain plate | Raw ADC or relative percent, plus dry/wet endpoints; either wet polarity is supported. |
| Water input | Actual depth in centimetres, **or** sensor-to-water distance in centimetres. |
| Mounting datum | Required for distance input: sensor face height above the same zero used by the thresholds. |
| Warning thresholds | Four measured/configured heights in cm: warning < high warning < urgent < overflow. No live threshold is invented. |
| Sound | RMS dBFS or a documented 0–100 index; optional quiet/strong references. |

You can start receiving raw live JSON before enabling thresholds. If radio settings are still unknown, leave radio confirmation at **no**. No frequency in an example is an authorization to transmit.

## What the onboard computation does

- Current water level and freeboard: uses confirmed units/datum and the configured overflow height.
- Rise rate: median pairwise slopes over up to five minutes, with points spaced at least ten seconds. At least six points and the configured history duration (120 s by default) are required.
- Overflow countdown: `(overflow height − current level) / rise rate`. It is shown only for a positive, consistent rise above 0.2 cm/min, acceptable residual errors, and a crossing within 30 minutes. It is a **conditional engineering projection**, not a trained hydrological AI model or a guaranteed event time.
- Warning levels: measured-height thresholds can escalate immediately. Valid countdowns can also escalate at 10/5/2 minutes by default. Recovery requires lower measurements with hysteresis, at least three new packets, and 60 seconds of consistent recovery. A physical overflow threshold cannot be downgraded by a forecast.
- Rain indication: dry-like/wet-like plate state with hysteresis. Residual water can leave the plate wet after rain stops.
- Rain sound: optional **relative acoustic activity** when the plate is wet. Loudness alone is not a calibrated rain rate or a trained rain-intensity class. `rainfall_mm_h` and `intensity_class` remain null. The countdown currently uses measured water rise, **not an invented rain-to-runoff conversion**.
- Soil moisture: displayed and recorded, with the confirmed raw/relative unit. It does not receive an arbitrary weight in the countdown.

The current four sensor values cannot justify an accurate rainfall rate or a rainfall-driven overflow model without a defined sound feature and validation data. All computation is explicitly labelled; this release contains no secretly substituted LightGBM model and no external weather input.

## Harris output

Enable Harris in live configuration only when its receiver is ready. It must share the radio settings and the locally generated Haris key. `HARIS_INTERFACE.md` defines the authenticated hello/status/ack exchange and the voice IDs. Markaz waits for a signed Harris hello before sending a status, and records receipt separately from display/voice confirmation.

The included `haris_link_test` target is a **serial-only receiver diagnostic for another Heltec V3**. It acknowledges receipt with `displayed=false` and `played=false`. It has no Wi-Fi and no screen, speaker, camera or relay driver. Do not flash it to a Cheap Yellow Display or an ESP32-CAM. Actual screen/voice/camera/relay integration belongs to the Harris implementation.

```powershell
# Only on a spare, confirmed Heltec V3 used as the Harris radio receiver:
.\.venv\Scripts\python.exe flash.py --role haris_link_test --port COM6
.\monitor.bat COM6
```

For this link diagnostic, use the same generated local configuration/key, with live radio enabled. The two serial monitors can use different COM ports. A MAX98357A accepts I2S audio from the Harris ESP32: it does not understand LoRa text commands or synthesize speech. The Harris application must map the voice ID to local audio and feed PCM to the amplifier.

One radio shares receive and transmit time. This firmware enforces a configured engineering airtime cap (1% by default), sends heartbeats, and waits for acknowledgements. Harris is rejected in configuration if a maximum-size status would require more than a 120-second transmit spacing; receive-only Raqib work can continue with Harris disabled. Delivery can be delayed or lost; a different radio profile cannot be guessed before your teammate confirms it. There is no guaranteed emergency deadline. Status packets never directly switch a road relay. A real road installation still requires locally enforced sensor/vehicle/barrier interlocks and field validation.

## Restart or change IP later

Normal restart: start the existing broker, power Markaz and Raqib, run `start_markaz.bat`, and open the dashboard. No reinstallation or reflashing is needed if the saved network is unchanged.

If the PC LAN IP or Wi-Fi changed:

```powershell
.\update_network.bat
.\flash_markaz.bat COM5
.\start_markaz.bat
```

Only Markaz needs the PC address. Raqib and Harris remain LoRa nodes. A DHCP reservation on the router can avoid repeated PC-IP changes.

## Broker and diagnostics

Reuse the working broker whenever possible. If you have **no existing broker**, the optional Compose setup can create one after `configure_markaz.bat`:

```powershell
.\.venv\Scripts\python.exe broker_setup.py
```

Docker Desktop must be running. This initializer refuses to change anything if a service is already listening on local port 1883. Do not run two brokers on that port. Credentials are sent through stdin rather than printed in command arguments. Keep port 1883 confined to the prototype LAN; this configuration is not an Internet-facing TLS deployment.

Read-only checks:

```powershell
.\diagnose.bat
.\monitor.bat COM5
$d = Invoke-RestMethod 'http://127.0.0.1:8765/api/status'
$d | ConvertTo-Json -Depth 8
```

| Symptom | Check |
|---|---|
| Dashboard port already used | Stop the old dashboard terminal with Ctrl+C. |
| MQTT state -2 | PC LAN IP, broker running, firewall/network reachability. |
| MQTT state 4 or 5 | Broker username/password and access permissions. |
| Markaz connected, no Raqib readings | Matching LoRa parameters; Raqib power, antenna and payload; enable radio in live mode. |
| Values raw, no water level | Confirm water input units; enter the datum if it is distance. |
| Level shown, countdown absent | Read the explanation on the countdown card; stable/falling/unstable water has no valid countdown. |
| Harris waiting for hello | Receiver firmware, radio parameters and Haris key; this is distinct from an MQTT problem. |
| Receipt acknowledged, display/voice unconfirmed | The radio received the status, but no successful display/audio execution was reported. |

`config/private.json`, generated headers, and their backups contain local credentials. They are excluded from this release and should not be shared. `runs/markaz.sqlite` or `runs/test.sqlite` stores received data. The dashboard exports the latest 10,000 recorded rows for the active measurement configuration as CSV.

See `VALIDATION.md` for exactly what was tested, and `RAQIB_INTERFACE.md` / `HARIS_INTERFACE.md` for teammate integration.
