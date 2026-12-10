#pragma once
#include <ArduinoJson.h>
#include "engine.h"

namespace oued {
struct LinkInfo {
  bool radioReady=false; uint32_t accepted=0,rejected=0; double rssi=NAN,snr=NAN;
  uint32_t lastEpoch=0,lastCounter=0,missingPackets=0;
  uint32_t raqibKeyFp=0,harisKeyFp=0; // non-secret SHA-256 key fingerprints
  bool tamperMarkaz=false;
  const char *error="none";
};
struct HarisInfo {
  bool enabled=false, acked=false, displayed=false, played=false, peerReady=false;
  uint32_t sentSeq=0,ackedSeq=0,errors=0; uint64_t sentAt=0,ackedAt=0,nextTx=0;
  Status sentStatus=UNKNOWN;
};
inline void jsonNumber(JsonObject obj,const char *key,double v) { if(finite(v))obj[key]=v;else obj[key]=nullptr; }
inline void snapshot(JsonDocument &d,Engine &engine,uint64_t now,const Settings &s,
    const LinkInfo &link,const HarisInfo &h,const char *configId,uint32_t boot,bool demo,
    const char *soilUnit,const char *rainUnit,const char *waterUnit,const char *soundUnit) {
  d.clear();auto w=engine.water(now);auto r=engine.rain(now);auto a=engine.evaluate(now);bool fresh=engine.fresh(now);
  d["schema_version"]=3;d["firmware_version"]="3.0.0";d["station_id"]="markaz";
  d["config_id"]=configId;d["boot_id"]=boot;d["computed_uptime_ms"]=now;d["test_fixture"]=demo;
  auto l=d.createNestedObject("link");l["radio_ready"]=link.radioReady;l["fresh"]=fresh;
  if(engine.received())l["sensor_age_ms"]=engine.age(now);else l["sensor_age_ms"]=nullptr;
  l["accepted"]=link.accepted;l["rejected"]=link.rejected;l["last_error"]=link.error;
  l["transport"]=demo?"USB_TEST":"LoRa";
  l["integrity"]=engine.sample().sequenced?"aes128_gcm_authenticated":"serial_test_json_unverified";
  l["last_epoch"]=link.lastEpoch;l["last_counter"]=link.lastCounter;l["missing_packets"]=link.missingPackets;
  {char fp[9];snprintf(fp,sizeof(fp),"%08lx",(unsigned long)link.raqibKeyFp);l["key_fingerprint_raqib"]=fp;
   snprintf(fp,sizeof(fp),"%08lx",(unsigned long)link.harisKeyFp);l["key_fingerprint_haris"]=fp;}
  l["tamper_markaz"]=link.tamperMarkaz;
  l["tamper_raqib"]=engine.received()?engine.sample().tamper:false;
  jsonNumber(l,"rssi_dbm",fresh?link.rssi:NAN);jsonNumber(l,"snr_db",fresh?link.snr:NAN);
  auto raw=d.createNestedObject("raw");const auto &sample=engine.sample();
  jsonNumber(raw,"humidity",fresh?sample.humidity:NAN);jsonNumber(raw,"raindrop",fresh?sample.raindrop:NAN);
  jsonNumber(raw,"water_level",fresh?sample.water:NAN);jsonNumber(raw,"rain_sound",fresh?sample.sound:NAN);
  auto units=d.createNestedObject("units");units["humidity"]=soilUnit;units["raindrop"]=rainUnit;
  units["water_level"]=waterUnit;units["rain_sound"]=soundUnit;
  auto rain=d.createNestedObject("rain");rain["plate_state"]=r.state;rain["status"]=r.status;
  jsonNumber(rain,"wetness_index",r.wetness);jsonNumber(rain,"sound_activity_index",r.soundIndex);
  rain["activity"]=r.activity;rain["rainfall_mm_h"]=nullptr;rain["intensity_class"]=nullptr;
  rain["calibrated_rain_intensity"]=false;rain["rain_detection_basis"]="plate_wetness";
  auto water=d.createNestedObject("water");water["status"]=w.status;
  jsonNumber(water,"level_cm",w.level);jsonNumber(water,"freeboard_cm",w.freeboard);
  jsonNumber(water,"rise_cm_per_min",w.rate);jsonNumber(water,"eta_minutes",w.eta);
  jsonNumber(water,"fit_rmse_cm",w.rmse);jsonNumber(water,"overflow_cm",s.overflow);
  water["history_points"]=w.points;water["history_span_seconds"]=w.span;
  water["computed_on"]="markaz_esp32";water["method"]="robust_constant_rise_projection";
  water["uses_rainfall_intensity"]=false;
  auto alert=d.createNestedObject("alert");alert["status"]=name(a.effective);alert["observed_status"]=name(a.observed);
  alert["held"]=a.held;alert["fresh"]=a.fresh;alert["reason"]=a.reason;
  alert["voice_id"]=voice(a.effective,a.fresh);alert["road_relay_command"]=nullptr;
  auto haris=d.createNestedObject("haris");haris["enabled"]=h.enabled;haris["peer_ready"]=h.peerReady;haris["sent_sequence"]=h.sentSeq;
  haris["acknowledged_sequence"]=h.ackedSeq;haris["last_sent_status"]=name(h.sentStatus);
  bool currentAck=h.acked && h.ackedSeq==h.sentSeq && h.sentSeq>0 && now>=h.ackedAt && now-h.ackedAt<=180000;
  haris["receipt_confirmed"]=currentAck;
  if(currentAck) { haris["display_confirmed"]=h.displayed;haris["voice_confirmed"]=h.played; }
  else { haris["display_confirmed"]=nullptr;haris["voice_confirmed"]=nullptr; }
  haris["tx_errors"]=h.errors;haris["tx_wait_seconds"]=h.nextTx>now?(h.nextTx-now)/1000.:0.;
  haris["status"]=!h.enabled?"disabled":!h.peerReady?"waiting_for_haris_hello":!h.sentSeq?"waiting_to_send":currentAck?"receipt_acknowledged":"awaiting_ack";
  d["field_deployment_approved"]=false;
}
}
