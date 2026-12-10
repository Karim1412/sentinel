#include <cassert>
#include <iostream>
#include <string>
#include "engine.h"
#include "input.h"
#include "haris_protocol.h"
#include "snapshot.h"
using namespace oued;
Settings setup(){Settings c;c.soil=Unit::Percent;c.rain=Unit::Percent;c.water=Unit::DepthCm;c.sound=Unit::Index;
 c.rainDry=0;c.rainWet=100;c.soundQuiet=10;c.soundStrong=90;c.warning=20;c.high=30;c.urgent=40;c.overflow=50;return c;}
Sample value(double water,double rain=50){Sample s;s.humidity=65;s.raindrop=rain;s.water=water;s.sound=72;return s;}
void test_input(){
 Settings c=setup();Sample s;const char*error;
 std::string example=R"({"humidity":65,"raindrop":50,"water_level":32.5,"rain_sound":72})";
 assert(parseSample(example.c_str(),example.size(),c,s,error));assert(s.water==32.5&&!s.sequenced);
 auto trailing=example+"{}";assert(!parseSample(trailing.c_str(),trailing.size(),c,s,error));
 auto duplicate=example.substr(0,example.size()-1)+",\"water_level\":0}";assert(!parseSample(duplicate.c_str(),duplicate.size(),c,s,error));
 for(const char *bad:{R"({"humidity":"65","raindrop":50,"water_level":32.5,"rain_sound":72})",
    R"({"humidity":true,"raindrop":50,"water_level":32.5,"rain_sound":72})",
    R"({"humidity":65,"raindrop":50,"rain_sound":72})",
    R"({"humidity":65,"raindrop":50,"water_level":-1,"rain_sound":72})",
    R"({"humidity":65,"raindrop":50,"water_level":32.5,"rain_sound":72,"type":"alert"})",
    R"({"humidity":65,"raindrop":50,"water_level":32.5,"rain_sound":72,"age_ms":90001})"}) {
   s=Sample();assert(!parseSample(bad,strlen(bad),c,s,error));
 }
 auto nullWater=R"({"humidity":65,"raindrop":50,"water_level":null,"rain_sound":72})";
 s=Sample();assert(parseSample(nullWater,strlen(nullWater),c,s,error));assert(!oued::finite(s.water));
 c.sound=Unit::Dbfs;s=Sample();assert(!parseSample(example.c_str(),example.size(),c,s,error));
 c=Settings();s=Sample();assert(parseSample(example.c_str(),example.size(),c,s,error));
 Engine raw(c);raw.ingest(s,1000);assert(!oued::finite(raw.water(1000).level));assert(raw.evaluate(1000).effective==UNKNOWN);
 SourceGuard guard;bool reset;
 assert(guard.accept(s,true,reset));assert(reset);
 s.sequenced=true;strcpy(s.boot,"a");s.seq=1;s.timed=true;s.sourceMs=500;
 assert(guard.accept(s,true,reset)&&reset);assert(!guard.accept(s,true,reset));
 s.seq=2;s.sourceMs=400;assert(!guard.accept(s,true,reset));s.sourceMs=600;assert(guard.accept(s,true,reset));
 strcpy(s.boot,"b");s.seq=0;s.sourceMs=0;assert(guard.accept(s,true,reset)&&reset);
 strcpy(s.boot,"a");s.seq=3;s.sourceMs=900;assert(!guard.accept(s,true,reset));
 s=Sample();assert(!guard.accept(s,true,reset));
}
void test_engine(){
 Settings c=setup();Engine e(c);assert(e.evaluate(0).effective==UNKNOWN);
 e.ingest(value(32.5),1000);assert(e.evaluate(1000).effective==HIGH_WARNING);assert(e.rain(1000).state==std::string("wet_like"));
 assert(e.rain(1000).activity==std::string("strong"));
 e.ingest(value(50),2000);assert(e.water(2000).eta==0);assert(e.evaluate(2000).effective==OVERFLOW);
 e.ingest(value(NAN),3000);assert(!oued::finite(e.water(3000).level));assert(e.evaluate(3000).held);assert(e.evaluate(3000).effective==OVERFLOW);
 assert(e.evaluate(100000).effective==OVERFLOW);assert(!e.evaluate(100000).fresh);
 Engine rising(c);
 for(unsigned i=0;i<7;i++)rising.ingest(value(10+i),1000+i*30000);
 auto w=rising.water(181000);assert(w.status==std::string("conditional_projection"));assert(fabs(w.rate-2)<1e-9);assert(fabs(w.eta-17)<1e-9);
 assert(!oued::finite(rising.water(300000).eta));
 Engine stable(c);for(unsigned i=0;i<7;i++)stable.ingest(value(10),1000+i*30000);
 assert(stable.water(181000).status==std::string("no_sustained_rise"));assert(!oued::finite(stable.water(181000).eta));
 Engine falling(c);for(unsigned i=0;i<7;i++)falling.ingest(value(19-i),1000+i*30000);
 assert(falling.water(181000).status==std::string("falling_level"));assert(!oued::finite(falling.water(181000).eta));
 Engine spike(c);for(unsigned i=0;i<7;i++)spike.ingest(value(10+i),1000+i*30000);
 spike.ingest(value(34),182000);assert(spike.water(182000).status==std::string("unstable_trend"));assert(!oued::finite(spike.water(182000).eta));
 Engine rapid(c);for(unsigned i=0;i<181;i++)rapid.ingest(value(10+i/30.),1000+i*1000);
 assert(rapid.water(181000).points<=20);assert(fabs(rapid.water(181000).rate-2)<1e-9);
 rapid.ingest(value(50),182000);assert(rapid.evaluate(182000).effective==OVERFLOW); // instantaneous threshold between trend bins
 Engine recovered(c);recovered.restore(OVERFLOW);
 for(unsigned i=0;i<13;i++)recovered.ingest(value(10),1000+i*30000);
 assert(recovered.evaluate(361000).effective==MONITORING);assert(!recovered.evaluate(361000).held);
 Engine repeated(c);repeated.restore(OVERFLOW);repeated.ingest(value(10),1000);
 for(unsigned i=0;i<100;i++){repeated.evaluate(1000+i*100);}
 assert(repeated.evaluate(11000).effective==OVERFLOW);
 c.water=Unit::DistanceCm;c.datum=80;Engine dist(c);dist.ingest(value(47.5),1000);assert(dist.water(1000).level==32.5);
 dist.ingest(value(0),2000);assert(!oued::finite(dist.water(2000).level));
 c=setup();c.rainDry=100;c.rainWet=0;Engine inverse(c);inverse.ingest(value(10,10),1000);assert(inverse.rain(1000).state==std::string("wet_like"));
 inverse.ingest(value(10,95),2000);assert(inverse.rain(2000).state==std::string("dry_like"));
}
void test_haris(){
 uint8_t key[32];memset(key,0x12,32);char frame[256];haris::Message a;
 a.boot=UINT32_MAX;a.seq=UINT32_MAX;a.status=OVERFLOW;a.fresh=true;a.held=true;a.levelMm=4000;a.etaSec=0;a.ttl=180000;
 strcpy(a.nonce,"1234567890abcdef");
 auto n=haris::encode(a,key,frame,sizeof(frame));assert(n&&n<=255);
 haris::Message b;assert(haris::decode(frame,n,key,b));assert(b.status==OVERFLOW&&b.seq==UINT32_MAX);
 auto saved=frame[n-5];frame[n-5]^=1;assert(!haris::decode(frame,n,key,b));frame[n-5]=saved;
 uint8_t wrong[32]={0};assert(!haris::decode(frame,n,wrong,b));
 haris::Ack ack{a.boot,a.seq,false,false},decoded;strcpy(ack.nonce,a.nonce);auto an=haris::encodeAck(ack,key,frame,sizeof(frame));
 assert(an&&haris::decodeAck(frame,an,key,decoded));assert(!decoded.played&&!decoded.displayed);
 assert(!haris::decodeAck(frame,an,wrong,decoded));
 auto hn=haris::encodeHello(a.nonce,key,frame,sizeof(frame));char nonce[17];assert(hn&&haris::decodeHello(frame,hn,key,nonce));
 assert(!strcmp(nonce,a.nonce));assert(!haris::decodeHello(frame,hn,wrong,nonce));
}
int main(int argc,char **argv){
 if(argc>1&&std::string(argv[1])=="snapshot"){
  Settings c=setup();Engine e(c);for(unsigned i=0;i<7;i++)e.ingest(value(10+i),1000+i*30000);
  StaticJsonDocument<6144>d;LinkInfo l;l.accepted=7;l.radioReady=true;HarisInfo h;
  snapshot(d,e,181000,c,l,h,"fixture",123,false,"percent","percent","depth_cm","index");
  d["report_seq"]=1;d["uptime_ms"]=181000;serializeJson(d,std::cout);std::cout<<"\n";return 0;
 }
 test_input();test_engine();test_haris();std::cout<<"Native Markaz engine, JSON input, trend, hysteresis and Haris protocol: PASS\n";
}
