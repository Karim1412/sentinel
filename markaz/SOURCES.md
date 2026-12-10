# Technical references

Accessed 9 December 2026. The software implementation and test reports in this package are the source for its behaviour; these links identify the underlying hardware/protocol documentation.

- [Heltec WiFi LoRa32 V3 manufacturer data sheet](https://resource.heltec.cn/download/WiFi_LoRa_32_V3/HTIT-WB32LA_V3(Rev1.1).pdf): board variant and internal radio wiring. The implementation uses NSS8, SCK9, MISO11, MOSI10, RESET12, BUSY13, DIO1 14, TCXO 1.8 V and DIO2 RF-switch control.
- [RadioLib 7.1.2 SX126x implementation](https://github.com/jgromes/RadioLib/blob/7.1.2/src/modules/SX126x/SX126x.cpp): pinned implementation also inspected locally for receive mode, sync-word conversion, CRC and microsecond airtime calculations. [API reference](https://jgromes.github.io/RadioLib/class_s_x1262.html).
- [Arduino-ESP32 2.0.17](https://github.com/espressif/arduino-esp32/tree/2.0.17): framework supplied by pinned PlatformIO espressif32 6.12.0. Local source was used to check board/support behaviour. [PlatformIO board definition](https://docs.platformio.org/en/latest/boards/espressif32/heltec_wifi_lora_32_V3.html).
- [MAX98357A manufacturer product/data sheet](https://www.analog.com/en/products/max98357a.html): accepts digital I2S PCM, drives a speaker through its amplifier, and is not a speech synthesizer or a recording store.
- [INMP441 manufacturer data sheet](https://invensense.tdk.com/wp-content/uploads/2015/02/INMP441.pdf): digital I2S microphone. Audio capture remains on the teammate’s Raqib node.
- [ELECFREAKS HC-SR04 module sheet hosted by SparkFun](https://cdn.sparkfun.com/datasheets/Sensors/Proximity/HCSR04.pdf) and [Adafruit ultrasonic sensor pinout guide](https://learn.adafruit.com/ultrasonic-sonar-distance-sensors/pinouts): nominal 5 V module, distance/echo interface, and the need to protect a 3.3 V controller input. Nominal specifications are not field accuracy results.
- [Official Eclipse Mosquitto Docker image](https://hub.docker.com/_/eclipse-mosquitto), [official image manifest](https://github.com/docker-library/official-images/blob/master/library/eclipse-mosquitto), [2.0.22 release](https://mosquitto.org/blog/2025/07/version-2-0-22-released/): optional local broker base image; real TCP integration tests used an authenticated AMQTT test broker, not Docker Desktop.

User-supplied component identification:

- [HC-SR04 module](https://2btrading.tn/accueil/39-module-ultrason-hc-sr04.html)
- [Soil-moisture kit](https://2btrading.tn/capteurs/373-kit-capteur-humidite-du-sol.html)
- [INMP441 module](https://2btrading.tn/accueil/9204-inmp441-module-microphone-omnidirectionnel-mems-interface-i2s-supporte-esp32.html)

The shop descriptions identify the user’s modules. They do not establish accuracy, calibration, water/weather resistance, a valid deployment channel, or a validated rain-intensity/overflow model.
