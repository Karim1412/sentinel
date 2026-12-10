#pragma once
#include <stdio.h>
#include "haris_protocol.h"

namespace haris {
struct ScreenView {
  char heading[22]={0},status[11]={0},level[22]={0},eta[22]={0},footer[22]={0};
};
inline ScreenView screenView(bool have,const Message &m,uint64_t receivedAt,uint64_t now,bool radioReady,bool localTamper=false) {
  ScreenView v;
  const bool withinTtl=have&&now>=receivedAt&&now-receivedAt<m.ttlMs;
  const bool tampered=localTamper||(withinTtl&&m.tamper);
  const bool current=withinTtl&&radioReady;
  const bool usable=current&&m.fresh;
  const bool oldWarning=have&&!usable&&m.status>=oued::WARNING;
  const oued::Status shown=usable||oldWarning?m.status:oued::UNKNOWN;
  const char *labels[]={"UNKNOWN","MONITORING","WARNING","HIGH WARN","URGENT","OVERFLOW"};
  snprintf(v.status,sizeof(v.status),"%s",labels[shown<=oued::OVERFLOW?shown:oued::UNKNOWN]);
  if(!radioReady)snprintf(v.heading,sizeof(v.heading),"HARRIS: RADIO ERROR");
  else if(tampered)snprintf(v.heading,sizeof(v.heading),"TAMPER WARNING");
  else if(!have)snprintf(v.heading,sizeof(v.heading),"HARRIS: WAITING");
  else if(!withinTtl)snprintf(v.heading,sizeof(v.heading),"WARNING LINK LOST");
  else if(shown==oued::OVERFLOW)snprintf(v.heading,sizeof(v.heading),"BARRIER DOWN");
  else if(!m.fresh)snprintf(v.heading,sizeof(v.heading),"DATA UNAVAILABLE");
  else {
    const uint16_t age=uint16_t(std::min(uint64_t(999),(now-receivedAt)/1000));
    snprintf(v.heading,sizeof(v.heading),"HARRIS RX %us ago",unsigned(age));
  }
  if(usable&&m.levelMm>=0&&m.levelMm<=4000)snprintf(v.level,sizeof(v.level),"Level: %.1f cm",m.levelMm/10.0);
  else snprintf(v.level,sizeof(v.level),"Level: unavailable");
  if(usable&&m.etaSec>=0&&m.etaSec<=1800){
    const uint8_t minutes=uint8_t(m.etaSec/60),seconds=uint8_t(m.etaSec%60);
    snprintf(v.eta,sizeof(v.eta),"ETA ~ %u:%02u min",unsigned(minutes),unsigned(seconds));
  }
  else snprintf(v.eta,sizeof(v.eta),"ETA: unavailable");
  if(tampered)snprintf(v.footer,sizeof(v.footer),"CHECK ENCLOSURE");
  else if(oldWarning)snprintf(v.footer,sizeof(v.footer),"OLD ALERT - NO DATA");
  else if(!have)snprintf(v.footer,sizeof(v.footer),"WAITING FOR MARKAZ");
  else if(!usable)snprintf(v.footer,sizeof(v.footer),"CHECK LINK / SENSORS");
  else if(m.status==oued::OVERFLOW)snprintf(v.footer,sizeof(v.footer),"UNDER 50 CM");
  else if(m.held)snprintf(v.footer,sizeof(v.footer),"HELD WARNING");
  else if(m.etaSec>=0)snprintf(v.footer,sizeof(v.footer),"IF RISE CONTINUES");
  else snprintf(v.footer,sizeof(v.footer),"ETA NOT AVAILABLE");
  return v;
}
}
