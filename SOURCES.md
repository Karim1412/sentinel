# Implementation references

- The uploaded ESP32_LoRa_Project.rar, especially NodeB_Sender.ino and GUIDE.txt: original pin assignments, sensor read logic, 433.92 MHz/SF6/BW500 radio profile, packet protocol and API versions.
- Existing OUED_SENTINEL_Markaz_v3_0.zip: actual JSON parser, settings validator, source sequencing, warning computation, MQTT snapshot and dashboard API.
- Espressif Arduino 2.x to 3.x migration: I2S API changes. https://docs.espressif.com/projects/arduino-esp32/en/latest/migration_guides/2.x_to_3.0.html
- Espressif ESP-IDF 4.4 ESP32-S3 I2S driver: https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32s3/api-reference/peripherals/i2s.html
- Heltec WiFi LoRa32 V3 hardware families: https://heltec.org/project/wifi-lora-32-v3/
- RadioLib 7.1.2 source and APIs: https://github.com/jgromes/RadioLib/tree/7.1.2
- PlatformIO Heltec V3 board definition: https://docs.platformio.org/en/latest/boards/espressif32/heltec_wifi_lora_32_V3.html

The code pins its dependencies. Current RadioLib 8 and Arduino ESP32 3 examples use different initialization APIs.
