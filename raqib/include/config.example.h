#pragma once
// Compiles for inspection. configure_link.py creates local_config.h before upload.
// No transmission until the shared frequency has been explicitly configured.
namespace raqib_config {
constexpr bool RADIO_ENABLED = false;
constexpr float FREQUENCY_MHZ = 868.0f;
constexpr float BANDWIDTH_KHZ = 500.0f;
constexpr int SPREADING_FACTOR = 6;
constexpr int CODING_RATE = 5;
constexpr int SYNC_WORD = 0x12;
constexpr int PREAMBLE = 8;
constexpr int TX_DBM = 5;
constexpr bool CRC = true;
constexpr bool INVERT_IQ = false;
constexpr unsigned SEND_INTERVAL_MS = 10000;
constexpr unsigned JITTER_MS = 250;
constexpr float AIRTIME_PERCENT = 1.0f;
constexpr bool INCLUDE_METADATA = true;
constexpr char LINK_ID[] = "unconfigured";
constexpr bool RAIN_ENABLED = true;
constexpr bool SOIL_ENABLED = true;
constexpr bool ULTRASONIC_ENABLED = true;
constexpr bool MICROPHONE_ENABLED = true;
constexpr bool OLED_ENABLED = true;
constexpr int RAIN_PIN = 2;
constexpr int SOIL_PIN = 3;
constexpr int TRIG_PIN = 4;
constexpr int ECHO_PIN = 5;
constexpr int MIC_SCK = 6;
constexpr int MIC_WS = 7;
constexpr int MIC_SD = 41;
// Cybersecurity: per-link AES-128 key shared only with Markaz. configure_link.py
// generates a random nonzero key into local_config.h; the all-zero example key
// refuses to transmit. TAMPER_GPIO=-1 disables the enclosure tamper input.
constexpr uint16_t NODE_ID = 0x0001; // oued_sec::NODE_RAQIB
constexpr int TAMPER_GPIO = -1;
constexpr uint8_t LINK_KEY[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
}
