#pragma once
#include <ArduinoJson.h>
#include <stdio.h>
#include "engine.h"
#include "json_guard.h"
#ifdef OUED_NATIVE
#include <openssl/hmac.h>
#else
#include <mbedtls/md.h>
#endif

// HMAC authenticates the Markaz->Haris status and ACK. It does not authenticate Raqib.
// This interface carries display/voice intentions, never an electrical relay command.
namespace haris {
constexpr size_t MAX_FRAME=255;
struct Message {
  uint32_t boot=0, seq=0, ttl=0;
  char nonce[17]={0};
  oued::Status status=oued::UNKNOWN;
  bool fresh=false, held=false, demo=false;
  int32_t levelMm=-1, etaSec=-1;
};
struct Ack { uint32_t boot=0,seq=0; bool displayed=false,played=false; char nonce[17]={0}; };
inline bool nonceValid(const char *s) {
  if(!s||strlen(s)!=16)return false;
  for(unsigned i=0;i<16;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return false;
  return true;
}
inline bool mac(const char *text, const uint8_t key[32], char output[33]) {
  unsigned char digest[32];
#ifdef OUED_NATIVE
  unsigned n=0; if(!HMAC(EVP_sha256(),key,32,(const unsigned char*)text,strlen(text),digest,&n) || n!=32) return false;
#else
  if(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),key,32,(const unsigned char*)text,strlen(text),digest)) return false;
#endif
  for(unsigned i=0;i<16;i++) snprintf(output+i*2,3,"%02x",digest[i]);
  output[32]=0; return true;
}
inline bool equal(const char *a,const char *b) {
  if(!a||!b||strlen(a)!=32||strlen(b)!=32) return false;
  unsigned d=0; for(unsigned i=0;i<32;i++) d|=a[i]^b[i]; return d==0;
}
inline void canonical(const Message &m,char *text,size_t n) {
  snprintf(text,n,"OUED3|alert|markaz|haris|%lu|%lu|%u|%u|%u|%ld|%ld|%lu|%u|%s",
    (unsigned long)m.boot,(unsigned long)m.seq,unsigned(m.status),m.fresh,m.held,
    (long)m.levelMm,(long)m.etaSec,(unsigned long)m.ttl,m.demo,m.nonce);
}
inline void canonical(const Ack &a,char *text,size_t n) {
  snprintf(text,n,"OUED3|ack|haris|markaz|%lu|%lu|%u|%u|%s",(unsigned long)a.boot,(unsigned long)a.seq,a.displayed,a.played,a.nonce);
}
inline size_t encode(const Message &m, const uint8_t key[32],char *output,size_t capacity) {
  if(!nonceValid(m.nonce))return 0;
  char text[200],tag[33]; canonical(m,text,sizeof(text)); if(!mac(text,key,tag)) return 0;
  StaticJsonDocument<768> d;
  d["v"]=3;d["t"]="alert";d["b"]=m.boot;d["q"]=m.seq;d["s"]=unsigned(m.status);
  d["f"]=m.fresh;d["h"]=m.held;d["l_mm"]=m.levelMm;d["eta_s"]=m.etaSec;
  d["ttl_ms"]=m.ttl;d["demo"]=m.demo;d["voice"]=oued::voice(m.status,m.fresh);d["n"]=m.nonce;d["mac"]=tag;
  size_t n=measureJson(d); if(n>MAX_FRAME||n>=capacity||d.overflowed()) return 0;
  return serializeJson(d,output,capacity);
}
inline bool uintField(JsonVariantConst v,uint32_t max=UINT32_MAX) {
  return !v.is<bool>() && !v.isNull() && v.is<double>() && oued::finite(v.as<double>()) &&
    v.as<double>()>=0 && v.as<double>()<=max && floor(v.as<double>())==v.as<double>();
}
inline bool signedField(JsonVariantConst v,int32_t lo,int32_t hi) {
  return !v.is<bool>() && !v.isNull() && v.is<double>() && oued::finite(v.as<double>()) &&
    v.as<double>()>=lo && v.as<double>()<=hi && floor(v.as<double>())==v.as<double>();
}
inline bool decode(const char *data,size_t n,const uint8_t key[32],Message &m) {
  if(!oued::flatJson(data,n))return false;
  StaticJsonDocument<768>d;
  if(deserializeJson(d,data,n,DeserializationOption::NestingLimit(1))||d["v"]!=3||d["t"]!="alert")return false;
  if(!uintField(d["b"])||!uintField(d["q"])||!uintField(d["s"],5)||!uintField(d["ttl_ms"],180000)||
     !d["f"].is<bool>()||!d["h"].is<bool>()||!d["demo"].is<bool>()||
     !signedField(d["l_mm"],-1,4000)||!signedField(d["eta_s"],-1,1800))return false;
  m.boot=d["b"];m.seq=d["q"];m.status=oued::Status(d["s"].as<unsigned>());m.fresh=d["f"];m.held=d["h"];
  m.levelMm=d["l_mm"];m.etaSec=d["eta_s"];m.ttl=d["ttl_ms"];m.demo=d["demo"];
  if(!m.boot||!m.seq||!m.ttl||d["voice"]!=oued::voice(m.status,m.fresh)||!nonceValid(d["n"]))return false;
  strcpy(m.nonce,d["n"]);
  char text[200],tag[33];canonical(m,text,sizeof(text));return mac(text,key,tag)&&equal(tag,d["mac"]);
}
inline size_t encodeAck(const Ack &a,const uint8_t key[32],char *output,size_t capacity) {
  if(!nonceValid(a.nonce))return 0;
  char text[150],tag[33];canonical(a,text,sizeof(text));if(!mac(text,key,tag))return 0;
  StaticJsonDocument<384>d;d["v"]=3;d["t"]="ack";d["b"]=a.boot;d["q"]=a.seq;
  d["displayed"]=a.displayed;d["played"]=a.played;d["n"]=a.nonce;d["mac"]=tag;
  if(measureJson(d)>MAX_FRAME||measureJson(d)>=capacity)return 0;
  return serializeJson(d,output,capacity);
}
inline bool decodeAck(const char *data,size_t n,const uint8_t key[32],Ack &a) {
  if(!oued::flatJson(data,n))return false;
  StaticJsonDocument<384>d;
  if(deserializeJson(d,data,n,DeserializationOption::NestingLimit(1))||d["v"]!=3||d["t"]!="ack"||
     !uintField(d["b"])||!uintField(d["q"])||!d["displayed"].is<bool>()||!d["played"].is<bool>()||!nonceValid(d["n"]))return false;
  a.boot=d["b"];a.seq=d["q"];a.displayed=d["displayed"];a.played=d["played"];strcpy(a.nonce,d["n"]);
  char text[150],tag[33];canonical(a,text,sizeof(text));return mac(text,key,tag)&&equal(tag,d["mac"]);
}
inline size_t encodeHello(const char *nonce,const uint8_t key[32],char *output,size_t capacity) {
  if(!nonceValid(nonce))return 0;
  char text[80],tag[33];snprintf(text,sizeof(text),"OUED3|hello|haris|markaz|%s",nonce);if(!mac(text,key,tag))return 0;
  StaticJsonDocument<256>d;d["v"]=3;d["t"]="hello";d["n"]=nonce;d["mac"]=tag;
  if(measureJson(d)>=capacity)return 0;
  return serializeJson(d,output,capacity);
}
inline bool decodeHello(const char *data,size_t n,const uint8_t key[32],char output[17],const char **reason=nullptr) {
  if(reason)*reason="invalid_json";
  if(!oued::flatJson(data,n))return false;
  StaticJsonDocument<256>d;
  if(deserializeJson(d,data,n,DeserializationOption::NestingLimit(1)))return false;
  if(reason)*reason="wrong_version_or_type";
  if(d["v"]!=3||d["t"]!="hello")return false;
  if(reason)*reason="invalid_nonce";
  if(!nonceValid(d["n"]))return false;
  char text[80],tag[33];snprintf(text,sizeof(text),"OUED3|hello|haris|markaz|%s",d["n"].as<const char*>());
  if(reason)*reason="hmac_failed";
  if(!mac(text,key,tag))return false;
  if(reason)*reason="authentication_failed";
  if(!equal(tag,d["mac"]))return false;
  strcpy(output,d["n"]);if(reason)*reason="ok";return true;
}
}
