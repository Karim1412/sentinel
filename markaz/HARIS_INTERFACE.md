# Markaz → Harris status and voice interface

The user-facing node is called **Harris**; protocol/file identifiers use `haris`. It has no MQTT connection. The supplied `haris_link_test` firmware is for a **Heltec WiFi LoRa32 V3** and tests the radio link only. The actual CYD, MAX98357A, camera and barrier software are separate Harris work.

## Exchange

1. Harris generates a fresh random 64-bit challenge, represented by 16 lowercase hex characters. It sends a signed `hello` at startup and periodically (default 60 seconds).
2. Markaz verifies the hello, echoes its challenge in signed status messages, and transmits current status when its radio airtime slot permits. It can also send changed status while that challenge remains valid.
3. Harris verifies the signature, **matches its current challenge**, checks that its challenge is not older than 180 seconds, and rejects repeated/out-of-order Markaz sequences. It must retire earlier Markaz boot IDs during that session. The reference receiver does this.
4. Harris returns a signed receipt `ack`. Markaz accepts it only for the current sent boot/sequence/challenge and within 180 seconds. Receipt, display and voice execution are distinct.
5. The status expires after `ttl_ms` from reception, even if no newer packet arrives. An expired status becomes unknown. Keep a preceding elevated warning visibly unresolved; never infer that a road is clear from silence. Allow for radio transport delay in any physical controller’s freshness margin.

Challenge rotation prevents a recorded message from a previous receiver session being replayed immediately after Harris restarts. HMAC does not encrypt data and does not make unauthenticated Raqib sensor readings trustworthy. The reference receiver is a bench diagnostic, not a certified road controller.

## Wire format

Use `firmware/include/haris_protocol.h` directly where practical. All frames are flat JSON, maximum 255 bytes, with unique ASCII keys. Signatures are the first 16 bytes of HMAC-SHA256, encoded as 32 lowercase hex characters. Use the shared 32-byte key generated locally in `config/private.json` (`haris_key_hex`). Share that key privately with the Harris developer, not the whole credentials file.

Hello:

```json
{"v":3,"t":"hello","n":"0123456789abcdef","mac":"<computed HMAC>"}
```

Alert (illustrative; the HMAC must be computed):

```json
{"v":3,"t":"alert","b":123,"q":7,"s":4,"f":true,"h":false,"l_mm":420,"eta_s":96,"ttl_ms":85000,"demo":false,"voice":"urgent","n":"0123456789abcdef","mac":"<computed HMAC>"}
```

| Field | Meaning |
|---|---|
| `b`, `q` | Markaz boot ID (uint32) and increasing command sequence (uint32). |
| `s` | Status code in the table below. |
| `f` | Valid, fresh water measurement at Markaz when generated. |
| `h` | Previous warning is being held pending recovery/valid data. |
| `l_mm` | Water depth in millimetres, or -1 if unavailable. |
| `eta_s` | Conditional overflow countdown in seconds, or -1. Zero means threshold reached. |
| `ttl_ms` | Maximum local lifetime of this status; for fresh water it is bounded by remaining source freshness. |
| `demo` | Must be false for the live receiver; reference receiver rejects test fixtures. |
| `voice` | Must match the deterministic status/freshness mapping below. |
| `n` | Current signed hello challenge from Harris. |

ACK:

```json
{"v":3,"t":"ack","b":123,"q":7,"displayed":false,"played":false,"n":"0123456789abcdef","mac":"<computed HMAC>"}
```

Set `displayed:true` only after the corresponding display update succeeds. Set `played:true` only after the corresponding audio action completes. The bench firmware always sends both false. The gateway never turns a receipt ACK into evidence of playback or barrier movement. If execution finishes later, Harris can send another signed ACK for that same still-current command.

HMAC input is UTF-8 with decimal integers, no whitespace/newline. Booleans are `0`/`1`:

```text
OUED3|hello|haris|markaz|<n>
OUED3|alert|markaz|haris|<b>|<q>|<s>|<f>|<h>|<l_mm>|<eta_s>|<ttl_ms>|<demo>|<n>
OUED3|ack|haris|markaz|<b>|<q>|<displayed>|<played>|<n>
```

`voice` is not an arbitrary string: reject a value different from the mapping. The version/type/roles are bound by the canonical strings. HMAC does not depend on JSON key order or pretty printing. There are no relay-pin or relay-state fields.

## Display and voice mapping

| Code | Status | Voice ID when fresh | Suggested recorded message |
|---|---|---|---|
| 0 | UNKNOWN | `sensor_fault` | Monitoring unavailable. Conditions cannot be confirmed. |
| 1 | MONITORING | `monitoring` | Monitoring water level. |
| 2 | WARNING | `warning` | Warning. Water level is rising. Stay away from the crossing. |
| 3 | HIGH_WARNING | `high_warning` | High water warning. Prepare to avoid the crossing. |
| 4 | URGENT | `urgent` | Urgent warning. Do not enter the crossing. |
| 5 | OVERFLOW | `overflow` | Overflow threshold reached. Do not enter the crossing. |

If `f:false`, the voice ID is always `sensor_fault`; display the held warning together with an explicit stale-data indication. Avoid repeating a complete voice file on every heartbeat: let the Harris application play on status transitions, use a documented repeat interval, and cancel/reprioritize audio when a more urgent valid command arrives.

MAX98357A is an I2S amplifier/DAC. It needs a Harris ESP32 to supply BCLK, LRCLK and PCM data, plus an appropriate supply and speaker. It stores no voice recordings and cannot turn a text string into speech. Store the audio on Harris flash/SD and map these IDs to recordings. The exact CYD revision, radio-to-CYD interface, available pins and audio power arrangement must be confirmed before assigning pins; this package does not invent that wiring.

The camera detects vehicles locally. Road barrier motion needs local position/obstruction checks and a defined emergency policy; it must not follow an unauthenticated rain sample or a received string blindly. Markaz supplies status and evidence, not proof that closing a barrier is mechanically safe.

## Link test on another Heltec V3

Configure live radio and enable Harris on Markaz. Flash `haris_link_test` on the second confirmed Heltec V3 using the same local radio settings and Haris key. It generates signed hello challenges, verifies matching status, prints the status and voice ID on USB, and returns receipt-only ACKs. Wait for the airtime guard and heartbeat: this is not an immediate serial exchange. No speaker, display, relay or camera output is driven. A physical end-to-end test remains required.
