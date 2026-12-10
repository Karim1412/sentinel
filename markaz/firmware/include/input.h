#pragma once
#include <ArduinoJson.h>
#include "engine.h"
#include "json_guard.h"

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
}
