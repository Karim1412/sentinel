// Adapted from the uploaded NodeB_Sender.ino for the Markaz v3 JSON contract.
// Raqib reads sensors and transmits LoRa only. All MQTT work stays on Markaz.
#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <RadioLib.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <driver/i2s.h>
#include <esp_timer.h>
#include <esp_system.h>
#include "telemetry.h"
#if __has_include("local_config.h")
#include "local_config.h"
#else
#include "config.example.h"
#endif

namespace cfg = raqib_config;
SX1262 radio = new Module(8, 14, 12, 13);
Adafruit_SSD1306 display(128, 64, &Wire, 21);
raqib::EchoFilter echoes;
raqib::Reading latest;
bool oledOk = false, radioOk = false, ultrasonicEnabled = cfg::ULTRASONIC_ENABLED;
uint64_t nextRadioAttempt = 0, nextEcho = 0, nextTx = 0, nextScreen = 0;
uint32_t sequence = 0, txOk = 0, txErrors = 0;
char bootId[17] = {};
portMUX_TYPE micLock = portMUX_INITIALIZER_UNLOCKED;
double micDbfs = NAN;
uint64_t micEndMs = 0;

uint64_t nowMs() { return uint64_t(esp_timer_get_time()) / 1000; }

void newBootId() {
  uint64_t randomValue;
  esp_fill_random(&randomValue, sizeof(randomValue));
  snprintf(bootId, sizeof(bootId), "%016llx", (unsigned long long)randomValue);
  sequence = 0;
}

bool initRadio() {
  SPI.begin(9, 11, 10, 8);
  int result = radio.begin(cfg::FREQUENCY_MHZ, cfg::BANDWIDTH_KHZ,
      cfg::SPREADING_FACTOR, cfg::CODING_RATE, cfg::SYNC_WORD,
      cfg::TX_DBM, cfg::PREAMBLE, 1.8, false);
  if (result == RADIOLIB_ERR_NONE) result = radio.setDio2AsRfSwitch(true);
  if (result == RADIOLIB_ERR_NONE) result = radio.setCRC(cfg::CRC);
  if (result == RADIOLIB_ERR_NONE) result = radio.invertIQ(cfg::INVERT_IQ);
  if (result == RADIOLIB_ERR_NONE) result = radio.explicitHeader();
  Serial.printf("[RADIO] %s code=%d | %.3f MHz SF%d BW%.0f CR4/%d sync=0x%02x CRC=%d IQ=%d explicit\n",
      result == RADIOLIB_ERR_NONE ? "READY" : "FAILED", result,
      cfg::FREQUENCY_MHZ, cfg::SPREADING_FACTOR, cfg::BANDWIDTH_KHZ,
      cfg::CODING_RATE, cfg::SYNC_WORD, cfg::CRC, cfg::INVERT_IQ);
  return result == RADIOLIB_ERR_NONE;
}

void publishMic(double db, uint64_t at) {
  portENTER_CRITICAL(&micLock);
  micDbfs = db;
  micEndMs = at;
  portEXIT_CRITICAL(&micLock);
}

// Continuous sampling prevents radio transfers and ultrasonic waits from
// reducing the microphone measurement to an occasional 16 ms fragment.
void microphoneTask(void*) {
  raqib::AudioWindow window;
  int32_t samples[256];
  uint64_t started = nowMs();
  for (;;) {
    size_t bytes = 0;
    const auto result = i2s_read(I2S_NUM_0, samples, sizeof(samples), &bytes, pdMS_TO_TICKS(100));
    const auto now = nowMs();
    if (result != ESP_OK || bytes == 0 || bytes % sizeof(int32_t)) {
      window.reset();
      started = now;
      publishMic(NAN, now);
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    if (now - started > 1600) {
      window.reset();
      started = now;
      publishMic(NAN, now);
    }
    for (size_t i = 0; i < bytes / sizeof(int32_t); ++i) {
      window.add(samples[i]);
      if (window.size() == 16000) {
        // Invalidate partial/overrun windows rather than inventing a sound level.
        const uint64_t elapsed = now - started;
        publishMic(elapsed >= 700 && elapsed <= 1600 ? window.dbfs() : NAN, now);
        window.reset();
        started = now;
      }
    }
    vTaskDelay(1);
  }
}

bool initMic() {
  i2s_config_t config = {};
  config.mode = i2s_mode_t(I2S_MODE_MASTER | I2S_MODE_RX);
  config.sample_rate = 16000;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  config.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  config.dma_buf_count = 8;
  config.dma_buf_len = 256;
  config.use_apll = false;
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = cfg::MIC_SCK;
  pins.ws_io_num = cfg::MIC_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = cfg::MIC_SD;
  auto result = i2s_driver_install(I2S_NUM_0, &config, 0, nullptr);
  if (result != ESP_OK) return false;
  result = i2s_set_pin(I2S_NUM_0, &pins);
  if (result != ESP_OK ||
      xTaskCreatePinnedToCore(microphoneTask, "raqib_microphone", 4096, nullptr, 1, nullptr, 0) != pdPASS) {
    i2s_driver_uninstall(I2S_NUM_0);
    return false;
  }
  return true;
}

double readAdcMedian(int pin, bool enabled) {
  if (!enabled) return NAN;
  uint16_t values[9];
  for (auto& value : values) {
    value = analogRead(pin);
    delayMicroseconds(250);
  }
  std::sort(values, values + 9);
  return values[4];
}

void sampleEcho() {
  if (!ultrasonicEnabled) return;
  digitalWrite(cfg::TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(cfg::TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(cfg::TRIG_PIN, LOW);
  const uint32_t duration = pulseIn(cfg::ECHO_PIN, HIGH, 30000UL);
  echoes.addPulse(duration, nowMs());
}

raqib::Reading readSensors() {
  raqib::Reading r;
  r.humidity = readAdcMedian(cfg::SOIL_PIN, cfg::SOIL_ENABLED);
  r.raindrop = readAdcMedian(cfg::RAIN_PIN, cfg::RAIN_ENABLED);
  r.sampleMs = nowMs();
  r.waterLevel = ultrasonicEnabled ? echoes.distance(r.sampleMs) : NAN;
  portENTER_CRITICAL(&micLock);
  const double sound = micDbfs;
  const uint64_t soundAt = micEndMs;
  portEXIT_CRITICAL(&micLock);
  r.rainSound = cfg::MICROPHONE_ENABLED && soundAt && r.sampleMs >= soundAt &&
      r.sampleMs - soundAt <= 2500 ? sound : NAN;
  return r;
}

void transmitLatest() {
  latest = readSensors();
  if (sequence == UINT32_MAX) newBootId();
  const uint32_t nextSequence = ++sequence;
  char payload[256];
  const auto sentAt = nowMs();
  const size_t length = raqib::encode(latest, bootId, nextSequence, sentAt,
      cfg::INCLUDE_METADATA, payload, sizeof(payload));
  if (!length) {
    Serial.println("[TX] invalid/stale/oversized payload; skipped");
    nextTx = nowMs() + cfg::SEND_INTERVAL_MS;
    ++txErrors;
    return;
  }
  const uint64_t airtimeUs = radio.getTimeOnAir(length);
  nextTx = sentAt + raqib::transmissionGapMs(airtimeUs, cfg::SEND_INTERVAL_MS,
      cfg::AIRTIME_PERCENT) + esp_random() % (cfg::JITTER_MS + 1);
  Serial.printf("[TX JSON] %s\n", payload);
  const int result = radio.transmit(reinterpret_cast<uint8_t*>(payload), length);
  if (result == RADIOLIB_ERR_NONE) {
    ++txOk;
    Serial.printf("[TX OK] seq=%lu bytes=%u; receiver confirmation is on Markaz\n",
        (unsigned long)nextSequence, unsigned(length));
  } else {
    ++txErrors;
    Serial.printf("[TX ERROR] code=%d seq=%lu\n", result, (unsigned long)nextSequence);
    // Reinitialize on the next retry; never wait for the old ping/pong protocol.
    radioOk = false;
    nextRadioAttempt = nowMs() + 10000;
  }
}

String valueText(double v, int decimals = 0) {
  return std::isfinite(v) ? String(v, decimals) : String("--");
}

void drawScreen() {
  latest = readSensors();
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println("RAQIB -> MARKAZ");
  display.println(cfg::RADIO_ENABLED ? (radioOk ? "LoRa ready" : "LoRa retry") : "Radio not configured");
  display.println("Rain ADC " + valueText(latest.raindrop));
  display.println("Soil ADC " + valueText(latest.humidity));
  display.println("Dist cm  " + valueText(latest.waterLevel, 1));
  display.println("Mic dBFS " + valueText(latest.rainSound, 1));
  display.printf("TX %lu err %lu", (unsigned long)txOk, (unsigned long)txErrors);
  display.display();
}

void setup() {
  Serial.begin(115200);
  delay(300);
  newBootId();
  Serial.println("\nOUED SENTINEL 3.1 | RAQIB | sensors -> LoRa JSON -> Markaz");
  Serial.printf("[PROFILE] %s | soil=adc rain=adc water=distance_cm sound=dbfs\n", cfg::LINK_ID);
  Serial.println("[COMMANDS] u: toggle ultrasonic; s: print readings. Set water zero on Markaz.");
  analogReadResolution(12);
  if (cfg::RAIN_ENABLED) analogSetPinAttenuation(cfg::RAIN_PIN, ADC_11db);
  if (cfg::SOIL_ENABLED) analogSetPinAttenuation(cfg::SOIL_PIN, ADC_11db);
  pinMode(cfg::TRIG_PIN, OUTPUT);
  digitalWrite(cfg::TRIG_PIN, LOW);
  pinMode(cfg::ECHO_PIN, INPUT);
  if (cfg::OLED_ENABLED) {
    pinMode(36, OUTPUT);
    digitalWrite(36, LOW);
    delay(100);
    Wire.begin(17, 18);
    Wire.setTimeOut(50);
    oledOk = display.begin(SSD1306_SWITCHCAPVCC, 0x3C, true, false);
  }
  if (cfg::MICROPHONE_ENABLED)
    Serial.printf("[MIC] %s: INMP441 16 kHz, 32-bit left slot, L/R must be GND\n",
        initMic() ? "started" : "failed (will send null)");
  if (cfg::RADIO_ENABLED) radioOk = initRadio();
  else Serial.println("[RADIO] disabled: run configure_link.bat before uploading");
  nextRadioAttempt = nowMs() + 10000;
  nextTx = nowMs() + 2000; // allow echo and audio windows to become available
}

void loop() {
  auto now = nowMs();
  for (unsigned i = 0; i < 8 && Serial.available(); ++i) {
    const char c = Serial.read();
    if (c == 'u' || c == 'U') {
      ultrasonicEnabled = !ultrasonicEnabled;
      echoes.reset();
      Serial.printf("[US] %s\n", ultrasonicEnabled ? "enabled" : "disabled; water_level=null");
    } else if (c == 'b' || c == 'B') {
      Serial.println("[US] automatic baseline removed: set sensor_datum_cm on Markaz");
    } else if (c == 's' || c == 'S') {
      auto r = readSensors();
      char payload[256];
      if (raqib::encode(r, bootId, sequence, nowMs(), false, payload, sizeof(payload)))
        Serial.printf("[SENSORS] %s\n", payload);
    }
  }
  if (now >= nextEcho) {
    sampleEcho();
    nextEcho = nowMs() + 100; // HC-SR04 echoes are separated by at least 100 ms
  }
  if (cfg::RADIO_ENABLED && !radioOk && now >= nextRadioAttempt) {
    radioOk = initRadio();
    nextRadioAttempt = nowMs() + 10000;
  }
  if (radioOk && nowMs() >= nextTx) transmitLatest();
  if (nowMs() >= nextScreen) {
    drawScreen();
    nextScreen = nowMs() + 1000;
  }
  delay(2);
}
