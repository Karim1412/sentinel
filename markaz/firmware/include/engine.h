#pragma once
// Portable Markaz computation. No Arduino, network, or machine-learning dependency.
#include <stdint.h>
#include <math.h>
#include <algorithm>
#include <cstring>

namespace oued {
enum class Unit { Unknown, Adc, Percent, DepthCm, DistanceCm, Dbfs, Index };
struct Settings {
  Unit soil=Unit::Unknown, rain=Unit::Unknown, water=Unit::Unknown, sound=Unit::Unknown;
  double rainDry=NAN, rainWet=NAN, soundQuiet=NAN, soundStrong=NAN;
  double datum=NAN, distanceMin=2, distanceMax=400;
  double warning=NAN, high=NAN, urgent=NAN, overflow=NAN;
  double hysteresis=2, etaWarning=10, etaHigh=5, etaUrgent=2;
  uint32_t staleMs=90000, recoveryMs=60000, historyMs=120000;
};
inline bool finite(double x) { return std::isfinite(x); }
inline bool policyReady(const Settings &s) {
  return finite(s.warning) && finite(s.high) && finite(s.urgent) && finite(s.overflow) &&
    0<s.warning && s.warning<s.high && s.high<s.urgent && s.urgent<s.overflow;
}
struct Sample {
  double humidity=NAN, raindrop=NAN, water=NAN, sound=NAN;
  uint64_t sourceMs=0; uint32_t ageMs=0, seq=0; bool sequenced=false, timed=false;
  bool tamper=false; // authenticated enclosure-tamper flag from the sender frame
  char boot[17]={0};
};
struct Water {
  const char *status="waiting_for_raqib";
  double level=NAN, freeboard=NAN, rate=NAN, eta=NAN, rmse=NAN, span=0;
  unsigned points=0;
};
struct Rain {
  const char *state="unknown", *activity="unavailable", *status="reference_required";
  double wetness=NAN, soundIndex=NAN;
};
enum Status : uint8_t { UNKNOWN=0, MONITORING=1, WARNING=2, HIGH_WARNING=3, URGENT=4, OVERFLOW=5 };
inline const char *name(Status s) {
  static const char *names[]={"UNKNOWN","MONITORING","WARNING","HIGH_WARNING","URGENT","OVERFLOW"};
  return s<=OVERFLOW ? names[s] : names[0];
}
inline const char *voice(Status s, bool fresh) {
  if(!fresh) return "sensor_fault";
  static const char *ids[]={"sensor_fault","monitoring","warning","high_warning","urgent","overflow"};
  return s<=OVERFLOW ? ids[s] : ids[0];
}
struct Alert {
  Status observed=UNKNOWN, effective=UNKNOWN;
  bool held=false, fresh=false;
  const char *reason="waiting_for_raqib";
};
class Engine {
  struct Point { uint64_t t; double y; } points[32];
  Settings cfg; Sample last;
  unsigned count=0;
  uint64_t lastRx=0, lastTime=0, recoveryStart=0;
  unsigned recoveryPoints=0;
  bool have=false, waterValid=false;
  double current=NAN;
  int plate=0;
  Alert alert;
  void clearTrend() { count=0; waterValid=false; current=NAN; }
  double levelOf(const Sample &s) const {
    if(!finite(s.water)) return NAN;
    if(cfg.water==Unit::DepthCm) return s.water>=0 && s.water<=400 ? s.water : NAN;
    if(cfg.water==Unit::DistanceCm && finite(cfg.datum) && s.water>=cfg.distanceMin && s.water<=cfg.distanceMax) {
      double level=cfg.datum-s.water;
      // A zero depth is valid; an invalid/no-echo measurement MUST be sent as null.
      return level>=0 && level<=cfg.datum ? level : NAN;
    }
    return NAN;
  }
  Status candidate(const Water &w) const {
    if(!finite(w.level) || !policyReady(cfg)) return UNKNOWN;
    Status result=w.level>=cfg.overflow ? OVERFLOW : w.level>=cfg.urgent ? URGENT :
      w.level>=cfg.high ? HIGH_WARNING : w.level>=cfg.warning ? WARNING : MONITORING;
    if(finite(w.eta) && w.eta>0) {
      Status projected=w.eta<=cfg.etaUrgent ? URGENT : w.eta<=cfg.etaHigh ? HIGH_WARNING :
        w.eta<=cfg.etaWarning ? WARNING : MONITORING;
      result=std::max(result,projected);
    }
    return result;
  }
  bool belowHysteresis(Status previous, const Water &w) const {
    double boundary=previous==OVERFLOW?cfg.overflow:previous==URGENT?cfg.urgent:
      previous==HIGH_WARNING?cfg.high:previous==WARNING?cfg.warning:NAN;
    if(finite(boundary) && w.level>boundary-cfg.hysteresis) return false;
    // Missing or unstable trend is not evidence that a previous warning has cleared.
    return !strcmp(w.status,"conditional_projection") || !strcmp(w.status,"falling_level") ||
      !strcmp(w.status,"no_sustained_rise") || !strcmp(w.status,"beyond_30_minute_projection");
  }
 public:
  explicit Engine(Settings settings):cfg(settings) {}
  void restore(Status saved) { if(saved>=WARNING && saved<=OVERFLOW) { alert.effective=saved; alert.held=true; } }
  bool fresh(uint64_t now) const { return have && now>=lastRx && now-lastRx+last.ageMs<=cfg.staleMs; }
  uint64_t age(uint64_t now) const { return have && now>=lastRx ? now-lastRx+last.ageMs : UINT64_MAX; }
  bool received() const { return have; }
  const Sample &sample() const { return last; }
  void ingest(const Sample &s, uint64_t now, bool reset=false) {
    uint64_t t=s.timed ? s.sourceMs : now;
    if(reset || !have || now<lastRx || now-lastRx>cfg.staleMs || (have && t<=lastTime)) {
      clearTrend(); plate=0; recoveryPoints=0;
    }
    have=true; last=s; lastRx=now; lastTime=t;
    current=levelOf(s); waterValid=finite(current);
    if(!waterValid) clearTrend();
    else {
      unsigned keep=0;
      for(unsigned i=0;i<count;i++) if(t>=points[i].t && t-points[i].t<=300000) points[keep++]=points[i];
      count=keep;
      // Space fitted points by >=10s so high packet rates cannot erase the trend window.
      // The immediate level/overflow check still uses EVERY accepted measurement.
      if(!count || t-points[count-1].t>=10000) {
        if(count==32) { for(unsigned i=1;i<count;i++) points[i-1]=points[i]; --count; }
        points[count++]={t,current};
      }
    }
    rain(now); evaluate(now,true);
  }
  Water water(uint64_t now) const {
    Water o;
    if(!have) return o;
    if(!fresh(now)) { o.status="raqib_stale"; return o; }
    if(cfg.water!=Unit::DepthCm && cfg.water!=Unit::DistanceCm) { o.status="water_units_required"; return o; }
    if(cfg.water==Unit::DistanceCm && !finite(cfg.datum)) { o.status="mounting_datum_required"; return o; }
    if(!waterValid) { o.status="invalid_water_measurement"; return o; }
    o.level=current; o.points=count;
    if(!finite(cfg.overflow)) { o.status="overflow_threshold_required"; return o; }
    o.freeboard=cfg.overflow-current;
    if(o.freeboard<=0) { o.eta=0; o.status="threshold_reached"; return o; }
    if(count) o.span=(points[count-1].t-points[0].t)/1000.0;
    if(count<6 || o.span*1000<cfg.historyMs) { o.status="collecting_history"; return o; }
    double slopes[496]; unsigned n=0;
    for(unsigned i=0;i<count;i++) for(unsigned j=i+1;j<count;j++) {
      double dt=(points[j].t-points[i].t)/60000.0;
      if(dt>=.25) slopes[n++]=(points[j].y-points[i].y)/dt;
    }
    if(!n) { o.status="collecting_history"; return o; }
    std::sort(slopes,slopes+n); o.rate=slopes[n/2];
    double intercepts[32];
    for(unsigned i=0;i<count;i++) intercepts[i]=points[i].y-o.rate*((points[i].t-points[0].t)/60000.0);
    std::sort(intercepts,intercepts+count); double intercept=intercepts[count/2], err=0;
    for(unsigned i=0;i<count;i++) {
      double e=points[i].y-intercept-o.rate*((points[i].t-points[0].t)/60000.0); err+=e*e;
    }
    o.rmse=sqrt(err/count);
    double recent=(points[count-1].y-points[count-3].y)/((points[count-1].t-points[count-3].t)/60000.0);
    double fittedNow=intercept+o.rate*((lastTime-points[0].t)/60000.0);
    if(o.rmse>2 || fabs(current-fittedNow)>3 ||
        (o.rate>.2 && (recent<.1 || fabs(recent-o.rate)>fmax(.5,.75*fabs(o.rate))))) {
      o.status="unstable_trend"; return o;
    }
    if(o.rate<-.2) { o.status="falling_level"; return o; }
    if(o.rate<=.2) { o.status="no_sustained_rise"; return o; }
    double eta=o.freeboard/o.rate;
    if(eta>30) { o.status="beyond_30_minute_projection"; return o; }
    o.eta=eta; o.status="conditional_projection"; return o;
  }
  Rain rain(uint64_t now) {
    Rain r;
    if(!fresh(now)) { r.status=have?"raqib_stale":"waiting_for_raqib"; plate=0; return r; }
    if(!finite(last.raindrop) || !finite(cfg.rainDry) || !finite(cfg.rainWet) || cfg.rainDry==cfg.rainWet) {
      plate=0; return r;
    }
    double wetness=(last.raindrop-cfg.rainDry)/(cfg.rainWet-cfg.rainDry);
    if(wetness<-.25 || wetness>1.25) { plate=0; r.status="outside_rain_reference"; return r; }
    r.wetness=std::clamp(wetness*100.,0.,100.);
    if(wetness>=.2) plate=2; else if(wetness<=.1) plate=1;
    r.state=plate==2?"wet_like":plate==1?"dry_like":"unknown";
    r.status="plate_only";
    if(!finite(last.sound) || cfg.sound==Unit::Unknown || !finite(cfg.soundQuiet) ||
       !finite(cfg.soundStrong) || cfg.soundStrong<=cfg.soundQuiet) return r;
    r.soundIndex=std::clamp(100*(last.sound-cfg.soundQuiet)/(cfg.soundStrong-cfg.soundQuiet),0.,100.);
    r.status="relative_sound_activity";
    if(plate==2) r.activity=r.soundIndex>=66?"strong":r.soundIndex>=33?"elevated":"low";
    else if(plate==1) r.activity="dry_plate";
    return r;
  }
  Alert evaluate(uint64_t now, bool newSample=false) {
    Water w=water(now); Status s=candidate(w);
    alert.observed=s; alert.fresh=fresh(now) && finite(w.level);
    if(s==UNKNOWN) {
      alert.held=alert.effective>=WARNING;
      if(!alert.held) alert.effective=UNKNOWN;
      alert.reason=!policyReady(cfg)?"thresholds_required":w.status;
      recoveryPoints=0; return alert;
    }
    if(alert.effective==UNKNOWN || s>=alert.effective) {
      alert.effective=s; alert.held=false; recoveryPoints=0;
    } else {
      alert.held=true;
      if(!belowHysteresis(alert.effective,w)) recoveryPoints=0;
      else if(newSample) {
        if(!recoveryPoints) recoveryStart=now;
        ++recoveryPoints;
        if(recoveryPoints>=3 && now-recoveryStart>=cfg.recoveryMs) {
          alert.effective=s; alert.held=false; recoveryPoints=0;
        }
      }
    }
    alert.reason=alert.held?"held_until_confirmed_recovery":
      s==OVERFLOW?"measured_overflow_threshold":
      (finite(w.eta) && s>MONITORING)?"level_or_conditional_eta":s>MONITORING?"water_level_threshold":"below_warning_threshold";
    return alert;
  }
};
}
