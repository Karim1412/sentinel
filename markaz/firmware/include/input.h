#pragma once
#include <ArduinoJson.h>
#include "engine.h"
#include "json_guard.h"
#include "secure_frame.h"

namespace oued {
inline bool number(JsonVariantConst v, double &out) {
  if(v.isNull()) { out=NAN; return true; }
  if(v.is<bool>() || !(v.is<double>() || v.is<long>() || v.is<unsigned long>())) return false;
  out=v.as<double>(); return finite(out) && fabs(out)<=1000000;
}
inline bool integer(JsonVariantConst v, uint64_t hi) {
  if(v.isNull() || v.is<bool>() || !v.is<double>()) return false;
  double n=v.as<double>(); return finite(n) && n>=0 && n<=double(hi) && floor(n)==n;
}
inline bool bounded(double v, Unit u) {
  if(!finite(v) || u==Unit::Unknown) return true;
  if(u==Unit::Adc) return v>=0 && v<=4095;
  if(u==Unit::Percent || u==Unit::Index) return v>=0 && v<=100;
  if(u==Unit::Dbfs) return v>=-120 && v<=0;
  return v>=0 && v<=400;
}
inline bool parseSample(const char *data, size_t length, const Settings &c, Sample &s, const char *&error) {
  error="invalid_json";
  if(!flatJson(data,length)) return false;
  StaticJsonDocument<1024> doc;
  auto e=deserializeJson(doc,data,length,DeserializationOption::NestingLimit(2));
  if(e || !doc.is<JsonObject>()) return false;
  JsonObjectConst obj=doc.as<JsonObjectConst>();
  if((obj.containsKey("type") && obj["type"]!="telemetry") ||
     (obj.containsKey("src") && obj["src"]!="raqib") ||
     (obj.containsKey("dst") && obj["dst"]!="markaz")) { error="wrong_message_role"; return false; }
  const char *names[]={"humidity","raindrop","water_level","rain_sound"};
  double *values[]={&s.humidity,&s.raindrop,&s.water,&s.sound};
  Unit units[]={c.soil,c.rain,c.water,c.sound};
  for(unsigned i=0;i<4;i++) {
    if(!obj.containsKey(names[i]) || !number(obj[names[i]],*values[i]) || !bounded(*values[i],units[i])) {
      error="invalid_sensor_value_or_units"; return false;
    }
  }
  if(obj.containsKey("water_ok")) {
    if(!obj["water_ok"].is<bool>()) { error="invalid_water_quality"; return false; }
    if(!obj["water_ok"].as<bool>()) s.water=NAN;
  }
  if(obj.containsKey("age_ms")) {
    if(!integer(obj["age_ms"],c.staleMs)) { error="stale_or_invalid_source_age"; return false; }
    s.ageMs=obj["age_ms"].as<uint32_t>();
  }
  if(obj.containsKey("seq") || obj.containsKey("boot") || obj.containsKey("ms")) {
    auto boot=obj["boot"].as<const char*>();
    if(!boot || strlen(boot)<1 || strlen(boot)>16 || !integer(obj["seq"],UINT32_MAX)) { error="invalid_source_identity"; return false; }
    for(const char *p=boot;*p;p++) if(!((*p>='0'&&*p<='9')||(*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||*p=='_'||*p=='-')) {
      error="invalid_boot_identifier"; return false;
    }
    strcpy(s.boot,boot); s.seq=obj["seq"].as<uint32_t>(); s.sequenced=true;
    if(obj.containsKey("ms")) {
      if(!integer(obj["ms"],9007199254740991ULL)) { error="invalid_source_clock"; return false; }
      s.sourceMs=obj["ms"].as<uint64_t>(); s.timed=true;
    }
  }
  error="ok"; return true;
}
// Metadata is optional for compatibility. Sequence checking is NOT authentication.
class SourceGuard {
  Sample previous; bool have=false;
  char retired[8][17]={{0}}; unsigned retiredIndex=0;
 public:
  bool accept(const Sample &s, bool allowLegacy, bool &reset) {
    reset=!have || previous.sequenced!=s.sequenced;
    if(!s.sequenced) { if(!allowLegacy || (have && previous.sequenced)) return false; }
    else if(have && previous.sequenced) {
      if(!strcmp(previous.boot,s.boot)) {
        if(s.seq<=previous.seq || s.timed!=previous.timed || (s.timed && s.sourceMs<=previous.sourceMs)) return false;
      } else {
        for(auto &b:retired) if(!strcmp(b,s.boot)) return false;
        strcpy(retired[retiredIndex++%8],previous.boot); reset=true;
      }
    }
    previous=s; have=true; return true;
  }
};

// Authenticated Raqib->Markaz pipeline (slide 09): verify GCM tag, then
// epoch/counter anti-replay, then sample expiry and plausibility. Only then
// is a Sample produced for the warning engine. The u32 sender sample clock
// is unwrapped against the previous frame of the same boot epoch.
class TelemetryReceiver {
  oued_sec::ReplayGuard guard;
  uint32_t lastRawMs=0; uint64_t lastUnwrappedMs=0; bool haveRaw=false;
  uint32_t prevEpoch_=0, prevCounter_=0, missing_=0; bool havePrev_=false;
 public:
  void restore(uint32_t persistedEpoch,uint32_t checkpointCounter){guard.restore(persistedEpoch,checkpointCounter);}
  oued_sec::Reject accept(const uint8_t *frame,size_t length,const uint8_t key[oued_sec::KEY_SIZE],
                          uint32_t staleMs,Sample &s,bool &reset,bool &epochAdvanced,bool &checkpointDue,
                          oued_sec::Header &header) {
    reset=false; epochAdvanced=false; checkpointDue=false;
    uint8_t plain[oued_sec::TELEMETRY_PAYLOAD];
    size_t plainLen=0; oued_sec::Reject reject=oued_sec::Reject::None;
    if(!oued_sec::open(key,frame,length,plain,sizeof(plain),plainLen,header,reject)) return reject;
    if(header.node!=oued_sec::NODE_RAQIB||header.type!=oued_sec::MSG_TELEMETRY)
      return oued_sec::Reject::BadTypeOrNode;
    reject=guard.check(header,epochAdvanced,checkpointDue);
    if(reject!=oued_sec::Reject::None) return reject;
    if(havePrev_&&header.epoch==prevEpoch_&&header.counter>prevCounter_+1)
      missing_+=header.counter-prevCounter_-1; // authenticated frames that never arrived
    prevEpoch_=header.epoch; prevCounter_=header.counter; havePrev_=true;
    oued_sec::Telemetry t;
    if(!oued_sec::unpackTelemetry(plain,t)) return oued_sec::Reject::Implausible;
    if(t.ageMs>staleMs) return oued_sec::Reject::Expired;
    if(epochAdvanced){reset=true;haveRaw=false;}
    uint64_t unwrapped;
    if(!haveRaw){unwrapped=t.sampleMs;haveRaw=true;}
    else unwrapped=lastUnwrappedMs+uint64_t(int64_t(int32_t(t.sampleMs-lastRawMs)));
    lastRawMs=t.sampleMs; lastUnwrappedMs=unwrapped;
    s=Sample();
    s.humidity=t.humidityValid?t.humidity:NAN;
    s.raindrop=t.raindropValid?t.raindrop:NAN;
    s.water=t.waterValid?t.water:NAN;
    s.sound=t.soundValid?t.sound:NAN;
    s.sourceMs=unwrapped; s.timed=true; s.sequenced=true;
    s.ageMs=t.ageMs; s.seq=header.counter;
    s.tamper=(t.flags&oued_sec::TELEMETRY_FLAG_TAMPER)!=0;
    snprintf(s.boot,sizeof(s.boot),"epoch-%lu",(unsigned long)header.epoch);
    return oued_sec::Reject::None;
  }
  uint32_t epoch() const { return guard.epoch(); }
  uint32_t counter() const { return guard.counter(); }
  uint32_t missingPackets() const { return missing_; }
};
}
