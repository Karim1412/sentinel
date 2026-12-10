# Raqib → Markaz JSON contract

Integration 3.1 selects humidity=adc, raindrop=adc, water_level=distance_cm, rain_sound=dbfs. Its sender adds the optional boot/sequence/time fields described below. See ../README.md for the implemented sender and shared configuration; the alternative encodings below are protocol references.

Raqib uses LoRa only. Do not connect Raqib to MQTT. Markaz listens passively; it does not use the v2.1 binary polling protocol. Your teammate keeps ownership of Raqib firmware.

## Minimum compatible packet

```json
{"humidity":65,"raindrop":50,"water_level":32.5,"rain_sound":72}
```

One UTF-8 flat JSON object per LoRa packet, at most 255 bytes. All four keys must be present. Values are JSON numbers or null, never quoted numbers/boolean values. Use unique, unescaped ASCII keys. No arrays/nested objects, duplicate keys, extra trailing objects, NaN or Infinity. Extra flat fields are allowed within the size limit.

The example is accepted as **raw data**, without assuming these values are percentages, centimetres or dB. Configure units consistently on Markaz only after both team members agree.

## Recommended interpretation to agree with the teammate

| JSON key | Sensor | Suggested contract (not yet confirmed) |
|---|---|---|
| `humidity` | Soil-moisture probe | Raw ADC integer 0–4095; or explicitly documented relative 0–100 percent. This is not ambient humidity or VWC. |
| `raindrop` | Conductive rain plate | Raw ADC integer 0–4095; give Markaz observed dry/wet endpoints. Alternatively a documented relative percentage. |
| `water_level` | HC-SR04 | Depth in cm relative to an agreed zero. Alternatively distance in cm if Markaz is configured with the mounting datum. |
| `rain_sound` | INMP441 | One-second RMS dBFS, DC removed, from a valid audio window; or a documented 0–100 relative sound index. |

For this suggested ADC/depth/dBFS contract, an example would be:

```json
{"humidity":1975,"raindrop":789,"water_level":32.5,"rain_sound":-32.8}
```

The suggested units are not automatically enabled. Positive `72` cannot be valid dBFS. Never convert a sound index directly to mm/h. Microphone silence, clipping, invalid I2S capture or an unrecognized unit should produce `rain_sound:null` rather than a fabricated intensity.

## Failure and timing metadata

HC-SR04 reports distance, not water depth. If Raqib converts it, use `depth_cm = mounting_height_cm − measured_distance_cm`. The chosen zero and overflow threshold must match Markaz. Send `water_level:null` (or `water_ok:false`) on no echo, an out-of-range echo, or unstable echoes. Do not use 0 as a failure sentinel: 0 cm is a valid empty depth. Avoid blocking sampling while transmitting; send current readings, not a backlog.

Use multiple appropriately spaced echoes and robust filtering on Raqib. The normal HC-SR04 is a prototype probe; its environmental suitability and usable range must be checked in the actual installation. Markaz is not connected electrically to it. The 5 V Echo output must be level-shifted before an ESP32 input.

Recommended packet with optional metadata (still below 255 bytes):

```json
{"type":"telemetry","src":"raqib","humidity":1975,"raindrop":789,"water_level":32.5,"rain_sound":-32.8,"boot":"a31c","seq":12,"ms":360000,"age_ms":120}
```

- `boot`: new unique ASCII identifier for each Raqib boot, 1–16 characters, letters/digits/underscore/hyphen.
- `seq`: increasing unsigned 32-bit counter. Change `boot` on restart or counter reset.
- `ms`: optional monotonic **sample** timestamp in milliseconds since this boot; must strictly increase if supplied. Use a 64-bit counter or change boot identity on rollover. Keep use of this field consistent within a boot.
- `age_ms`: time from sampling to transmitting; optional, defaults to 0. Stale samples are rejected.
- Optional `dst` must be `markaz`; optional `type` must be `telemetry`; optional `src` must be `raqib`.

With metadata, Markaz rejects duplicate/out-of-order packets, uses the source sample clock for the water trend and clears the history on a source reboot. Bare four-field JSON remains compatible but lacks source identity, replay detection and source-age proof. Once a sequenced source has been accepted during a Markaz boot, it will not silently downgrade to bare JSON. A legitimate format switch needs a Markaz reset. Neither format authenticates Raqib; this is a bench integration contract, not secure production telemetry.

## Radio settings the teammate must send

Frequency MHz, spreading factor, bandwidth kHz, coding-rate denominator, sync word, preamble length, CRC, IQ inversion, explicit-header mode, and send interval. Markaz supports SF5–12, BW125/250/500, CR4/5–4/8, and matching Heltec 433–510 MHz or 863–928 MHz hardware variants. These are supported settings, not a selected/permitted deployment channel.

RadioLib exposes an 8-bit sync word; some lower-level SX126x libraries expose the chip’s 16-bit representation. Confirm the convention as well as the number. For example, the usual private 8-bit `0x12` corresponds to the SX126x register representation `0x1424` under RadioLib’s default control bits. Do not paste 0x1424 into the 8-bit configuration field.

All three nodes share a half-duplex channel. Raqib must also apply an appropriate airtime/channel plan, use an interval compatible with the stale timeout and allow for Markaz/Harris transmissions. Short, nonqueued telemetry and small randomized timing offsets reduce repeated collisions; software tests cannot establish radio range or delivery guarantees.

See `SOURCES.md` for hardware/library references.
