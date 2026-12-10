# Review of the uploaded Raqib project

Reviewed inputs: 01_NodeB_Sender/NodeB_Sender.ino, 02_NodeA_Receiver/NodeA_Receiver.ino, GUIDE.txt, and the current Markaz v3 JSON interface.

The uploaded sender is a useful sensor and radio diagnostic program. It has explicit pin assignments, sensor logs, an OLED, a sequence counter, and session-based encrypted radio transport. Its receiver and USB dashboard form a different system from the requested Markaz MQTT architecture.

| Finding | Effect on Markaz integration | Change in this package |
|---|---|---|
| The sender transmits an encrypted binary frame after an X25519/HMAC handshake | Markaz v3 expects plain flat JSON and never sends that handshake | Replaced the transport with the supported JSON protocol; explicitly documented the loss of original encryption |
| The sender waits for encrypted pong replies | Markaz does not send these, so the old sender times out and re-handshakes | Removed the ping/pong dependency; verify receipt on Markaz |
| RF frequency is hard-coded to 433.92 MHz | Conflicts with the earlier 868 MHz hardware description | Require explicit shared hardware-band/channel selection; support matching low- or high-band Heltec variants |
| RadioLib 8 / Arduino ESP32 3 APIs are used | They cannot simply be pasted into the pinned Markaz toolchain | Ported Raqib to RadioLib 7.1.2 / Arduino ESP32 2.0.17, including I2S capture |
| First valid ultrasonic echo becomes the stored dry-ground baseline | A restart above existing water can define an incorrect zero | Send filtered distance; require a measured datum on Markaz |
| Old ultrasonic status checks stability but still carries a numeric distance/depth | An unstable or invalid reading can look usable downstream | Invalid, out-of-range or unstable readings become null; old good readings expire |
| Rain and soil percentages use fixed endpoints | They can imply more calibration than was performed | Transmit raw ADC and configure any observed rain references separately |
| Microphone capture is about 256 samples per polling cycle and does not remove DC | Short fragments and offsets can distort the sound measurement | Continuous capture; one-second DC-removed RMS; invalid constant/clipped capture becomes null |
| The original receiver feeds its own USB dashboard | That bypasses the required MQTT Markaz role | Include Markaz v3 and keep its MQTT/dashboard path |
| A PSK appears in source and a separate private file | Uploading the original bundle to GitHub would expose that key | Excluded original secrets and supplied ignore patterns for generated credentials/backups |

The review is a source and software compatibility review, not a certification of the original cryptography or hardware accuracy. No numerical rainfall accuracy score is justified by this code alone.

Hardware connections are retained from the teammate's guide. The new firmware does not import the old loratest/usbase NVS entry. The extra JSON boot/sequence/time fields are accepted by Markaz's existing parser; the four requested sensor keys remain present.

The root setup can import existing Markaz v3 network credentials as data, without executing code from or modifying the old project. It never copies those credentials to Raqib.
