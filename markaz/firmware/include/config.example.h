// Compile example ONLY; flash.py requires a generated local_config.h.
#pragma once
#include "engine.h"
namespace config {
inline oued::Settings settings() { oued::Settings s;
s.soil=oued::Unit::Unknown;
s.rain=oued::Unit::Unknown;
s.water=oued::Unit::Unknown;
s.sound=oued::Unit::Unknown;
s.rainDry=NAN;
s.rainWet=NAN;
s.soundQuiet=NAN;
s.soundStrong=NAN;
s.datum=NAN;
s.distanceMin=2;
s.distanceMax=400;
s.warning=NAN;
s.high=NAN;
s.urgent=NAN;
s.overflow=NAN;
s.hysteresis=2;
s.etaWarning=10;
s.etaHigh=5;
s.etaUrgent=2;
s.staleMs=90000u;
s.recoveryMs=60000u;
s.historyMs=120000u;
return s; }
constexpr bool RADIO_ENABLED=false;
constexpr bool TEST_MODE=false;
constexpr bool HARIS_ENABLED=false;
constexpr bool CRC=true;
constexpr bool INVERT_IQ=false;
constexpr bool ALLOW_LEGACY=true;
constexpr float FREQUENCY=868;
constexpr float BANDWIDTH=125;
constexpr float AIRTIME_PERCENT=1.0;
constexpr int SF=7;
constexpr int CR=5;
constexpr int SYNC=18;
constexpr int PREAMBLE=8;
constexpr int TX_DBM=5;
constexpr int MQTT_PORT=1883;
constexpr int HARIS_HEARTBEAT_MS=60000;
constexpr char CONFIG_ID[]="b9e8678b8731e634";
constexpr char WIFI_SSID[]="CONFIGURE_MARKAZ";
constexpr char WIFI_PASSWORD[]="";
constexpr char MQTT_HOST[]="192.0.2.1";
constexpr char MQTT_USER[]="oued_lab";
constexpr char MQTT_PASSWORD[]="configure_locally";
constexpr char TOPIC_PREFIX[]="oued/v3/markaz";
constexpr char HUMIDITY_UNIT[]="unknown";
constexpr char RAIN_UNIT[]="unknown";
constexpr char WATER_UNIT[]="unknown";
constexpr char SOUND_UNIT[]="unknown";
constexpr uint8_t HARIS_KEY[32]={17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17};
}
