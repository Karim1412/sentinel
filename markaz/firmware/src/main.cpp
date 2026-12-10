#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include <ArduinoJson.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <Preferences.h> // boot-epoch persistence (Raqib/Harris/Markaz roles)
#include "engine.h"
#include "input.h"
#include "haris_protocol.h"
#include "snapshot.h"
#include "radio_events.h"
#include "secure_frame.h"
#ifdef ROLE_HARIS
#include "haris_oled.h"
#endif
// Harris images carry only their pairwise link key + radio profile
// (haris_local_config.h) -- never Wi-Fi/MQTT credentials.
#if defined(ROLE_HARIS) || defined(ROLE_HARIS_TEST)
#if __has_include("haris_local_config.h")
#include "haris_local_config.h"
#else
#include "config.example.h"
#endif
#elif __has_include("local_config.h")
#include "local_config.h"
#else
#include "config.example.h"
#endif
#ifdef ROLE_MARKAZ
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#endif

// Heltec WiFi LoRa32 V3 internal SX1262. No external sensor/relay GPIO is driven.
SX1262 radio = new Module(8,14,12,13);
volatile bool radioInterrupt=false;
volatile uint32_t radioEdges=0;
bool radioReady=false;
uint64_t nextTx=0,nextRadioAttempt=0,lastRadioRx=0;
uint32_t bootId=0;
struct RadioDiagnostics {
  uint32_t rx=0,rxErrors=0,polled=0,tx=0,txErrors=0,helloRx=0,helloOk=0,helloRejected=0,helloTx=0;
  int rxStartCode=0,lastReadCode=0;
  const char *lastHello="not_received";
  char keyId[17]={0};
} radioDiag;
uint64_t nextIrqPoll=0,nextDiagnostic=0;
uint64_t nowMs(){return uint64_t(esp_timer_get_time())/1000;}
void IRAM_ATTR onRadio(){++radioEdges;radioInterrupt=true;}
void receiveMode(){
  radioInterrupt=false;radioDiag.rxStartCode=radio.startReceive();
  if(radioDiag.rxStartCode!=RADIOLIB_ERR_NONE){
    radioReady=false;Serial.printf("RADIO RX START FAILED code=%d\n",radioDiag.rxStartCode);
  }
}
bool keyProvisioned(const uint8_t *key,size_t n){
  uint8_t folded=0;for(size_t i=0;i<n;i++)folded|=key[i];return folded!=0;
}
// Diagnostic kind from the cleartext type byte only (untrusted until the
// GCM tag verifies). Plaintext JSON on LoRa is reported, never accepted.
const char *frameKind(const uint8_t *frame,size_t n){
  if(!frame||!n)return "empty";
  if(frame[0]=='{')return "legacy_json_rejected";
  if(n>=3){
    switch(frame[2]){
      case oued_sec::MSG_TELEMETRY:return "telemetry";
      case oued_sec::MSG_ALERT:return "alert";
      case oued_sec::MSG_HELLO:return "hello";
      case oued_sec::MSG_ACK:return "ack";
      default:return "unknown_type";
    }
  }
  return "too_short";
}
void secReject(uint16_t node,uint8_t type,oued_sec::Reject reason){
  Serial.printf("[SEC] REJECT node=0x%04x type=%u reason=%s\n",node,type,oued_sec::rejectName(reason));
}
void printDiagnostic(){
  auto now=nowMs();if(now<nextDiagnostic)return;nextDiagnostic=now+15000;
  Serial.printf("RADIO DIAG ready=%d rx=%lu rx_errors=%lu dio=%lu polled=%lu tx=%lu tx_errors=%lu hello_rx=%lu hello_ok=%lu hello_tx=%lu last_hello=%s\n",
    radioReady,(unsigned long)radioDiag.rx,(unsigned long)radioDiag.rxErrors,(unsigned long)radioEdges,
    (unsigned long)radioDiag.polled,(unsigned long)radioDiag.tx,(unsigned long)radioDiag.txErrors,
    (unsigned long)radioDiag.helloRx,(unsigned long)radioDiag.helloOk,(unsigned long)radioDiag.helloTx,radioDiag.lastHello);
}
bool sendRadio(const uint8_t *frame,size_t n){
  auto now=nowMs();if(!radioReady||now<nextTx||n>255)return false;
  uint64_t airMs=(radio.getTimeOnAir(n)+999)/1000;
  // Engineering airtime cap, not certification of a frequency or deployment.
  nextTx=now+uint64_t(ceil(airMs*100.0/config::AIRTIME_PERCENT))+20;
  // Blocking TX shares DIO1 with RX. Do not turn a TX edge into a receive event.
  radio.clearDio1Action();radioInterrupt=false;
  int result=radio.transmit((uint8_t*)frame,n);
  radio.setDio1Action(onRadio);receiveMode();
  if(result!=RADIOLIB_ERR_NONE){++radioDiag.txErrors;Serial.printf("LoRa transmit failed: %d\n",result);}
  else ++radioDiag.tx;
  return result==RADIOLIB_ERR_NONE;
}
void setupRadio(){
  if(!config::RADIO_ENABLED)return;
  SPI.begin(9,11,10,8);
  int result=radio.begin(config::FREQUENCY,config::BANDWIDTH,config::SF,config::CR,
      config::SYNC,config::TX_DBM,config::PREAMBLE,1.8,false);
  if(result==RADIOLIB_ERR_NONE)result=radio.setDio2AsRfSwitch(true);
  if(result==RADIOLIB_ERR_NONE)result=radio.setCRC(config::CRC);
  if(result==RADIOLIB_ERR_NONE)result=radio.invertIQ(config::INVERT_IQ);
  if(result==RADIOLIB_ERR_NONE)result=radio.explicitHeader();
  radioReady=result==RADIOLIB_ERR_NONE;
  if(radioReady){radio.setDio1Action(onRadio);receiveMode();}
  Serial.printf("LoRa %s (code %d); SF%d BW%.0f CR4/%d sync=0x%02x\n",radioReady?"ready":"failed",result,
    config::SF,config::BANDWIDTH,config::CR,config::SYNC);
  Serial.printf("RADIO CONFIG MHz=%.6f SF=%d BW=%.0f CR=4/%d sync=0x%02x preamble=%d CRC=%d IQ=%d header=explicit TX=%d dBm RX_start=%d\n",
    config::FREQUENCY,config::SF,config::BANDWIDTH,config::CR,config::SYNC,config::PREAMBLE,config::CRC,
    config::INVERT_IQ,config::TX_DBM,radioDiag.rxStartCode);
}

#ifdef ROLE_MARKAZ
oued::Settings settings=config::settings();
oued::Engine brain(settings);
oued::SourceGuard serialSourceGuard; // USB serial TEST-mode fixtures only
oued::TelemetryReceiver telemetryRx;
oued_sec::ReplayGuard harisRxGuard;
oued::LinkInfo linkInfo;
oued::HarisInfo harisInfo;
Preferences preferences;
uint8_t savedStatus=0;
uint32_t commandSequence=0, markazEpoch=0, sentAlertEpoch=0;
uint32_t harisChallenge=0;uint64_t harisHelloAt=0;
uint64_t nextStatusTx=0,lastSnapshotAt=0;
bool statusSent=false,lastSentFresh=false,lastSentHeld=false;
oued::Status lastSentStatus=oued::UNKNOWN;
bool markazTamper(){
  return config::TAMPER_GPIO>=0&&digitalRead(config::TAMPER_GPIO)==HIGH;
}
void persistPeerEpoch(const char *epochKey,const char *ckptKey,bool advanced,bool due,
                      uint32_t epoch,uint32_t counter){
  if(config::TEST_MODE)return;
  if(advanced)preferences.putULong(epochKey,epoch);
  if(due)preferences.putULong(ckptKey,counter);
}
SemaphoreHandle_t snapshotLock;
char sharedSnapshot[6144]={0};
size_t sharedSnapshotLength=0;
static StaticJsonDocument<6144> reportDoc;
Adafruit_SSD1306 markazDisplay(128,64,&Wire,21);
bool markazOledReady=false;uint64_t nextMarkazOledInit=0,nextMarkazScreen=0;

// Radio path: AES-128-GCM verify -> anti-replay -> expiry/plausibility.
// A rejected frame never touches the engine, so forged or replayed frames
// cannot change the displayed status or the barrier decision.
void acceptSecureTelemetry(const uint8_t *frame,size_t n){
  oued::Sample s;bool reset=false,advanced=false,due=false;
  oued_sec::Header header;
  auto reject=telemetryRx.accept(frame,n,config::LINK_KEY_WITH_RAQIB,settings.staleMs,
                                  s,reset,advanced,due,header);
  if(reject!=oued_sec::Reject::None){
    ++linkInfo.rejected;linkInfo.error=oued_sec::rejectName(reject);
    secReject(header.node,header.type,reject);
    return;
  }
  persistPeerEpoch("rm_epoch","rm_ckpt",advanced,due,header.epoch,header.counter);
  linkInfo.lastEpoch=header.epoch;linkInfo.lastCounter=header.counter;
  linkInfo.missingPackets=telemetryRx.missingPackets();
  brain.ingest(s,nowMs(),reset);++linkInfo.accepted;linkInfo.error="none";
  auto w=brain.water(nowMs());auto a=brain.evaluate(nowMs());
  Serial.printf("RAQIB received #%lu | water=%s | status=%s%s\n",(unsigned long)linkInfo.accepted,w.status,oued::name(a.effective),s.tamper?" | TAMPER":"");
}
// USB serial fixture path (TEST_MODE only, radio disabled): physical USB
// access is the trust boundary here; never reachable from the radio link.
void acceptSerialTest(const char *frame,size_t n){
  oued::Sample s;const char *error=nullptr;bool reset=false;
  if(!oued::parseSample(frame,n,settings,s,error)){++linkInfo.rejected;linkInfo.error=error;return;}
  if(!serialSourceGuard.accept(s,true,reset)){++linkInfo.rejected;linkInfo.error="duplicate_or_disallowed_source";return;}
  brain.ingest(s,nowMs(),reset);++linkInfo.accepted;linkInfo.error="none";
}
void handleRadio(const uint8_t *frame,size_t n){
  const uint8_t type=n>=3?frame[2]:0;
  if(type==oued_sec::MSG_HELLO){
    ++radioDiag.helloRx;
    uint32_t challenge=0;bool advanced=false,due=false;
    oued_sec::ReplayGuard &guard=harisRxGuard;
    const uint32_t expectedFp=oued_sec::helloFingerprint(config::LINK_KEY_WITH_HARRIS,config::CONFIG_ID);
    auto reject=config::HARIS_ENABLED
      ? haris::decodeHello(frame,n,config::LINK_KEY_WITH_HARRIS,guard,challenge,&advanced,&due,expectedFp)
      : oued_sec::Reject::Implausible;
    if(reject==oued_sec::Reject::None&&challenge){
      const uint16_t node=oued_sec::get16le(frame);
      persistPeerEpoch("mh_epoch","mh_ckpt",advanced,due,oued_sec::get32le(frame+3),oued_sec::get32le(frame+7));
      (void)node;
      if(challenge!=harisChallenge){harisChallenge=challenge;nextStatusTx=0;}
      harisHelloAt=nowMs();++radioDiag.helloOk;radioDiag.lastHello="accepted";
      Serial.println("HARIS HELLO accepted; preparing status");
    }else{
      if(reject==oued_sec::Reject::None)reject=oued_sec::Reject::Implausible;
      ++radioDiag.helloRejected;radioDiag.lastHello=oued_sec::rejectName(reject);
      Serial.printf("HARIS HELLO REJECTED reason=%s\n",oued_sec::rejectName(reject));
    }
    return;
  }
  if(type==oued_sec::MSG_ACK){
    haris::Ack ack;bool advanced=false,due=false;
    auto reject=haris::decodeAck(frame,n,config::LINK_KEY_WITH_HARRIS,harisRxGuard,ack,&advanced,&due);
    if(reject==oued_sec::Reject::None){
      persistPeerEpoch("mh_epoch","mh_ckpt",advanced,due,oued_sec::get32le(frame+3),oued_sec::get32le(frame+7));
      if(config::HARIS_ENABLED&&ack.ackedEpoch==sentAlertEpoch&&ack.ackedCounter==harisInfo.sentSeq&&
         harisInfo.sentSeq&&nowMs()-harisInfo.sentAt<=180000){
        harisInfo.acked=true;harisInfo.ackedSeq=ack.ackedCounter;harisInfo.ackedAt=nowMs();
        harisInfo.displayed=ack.displayed;harisInfo.played=ack.played;
        Serial.printf("HARIS receipt ACK %lu, display=%d voice=%d\n",(unsigned long)ack.ackedCounter,ack.displayed,ack.played);
      }
    }else if(config::HARIS_ENABLED){
      secReject(oued_sec::get16le(frame),type,reject);
    }
    return;
  }
  if(type==oued_sec::MSG_TELEMETRY){
    linkInfo.rssi=radio.getRSSI();linkInfo.snr=radio.getSNR();acceptSecureTelemetry(frame,n);
    return;
  }
  ++linkInfo.rejected;linkInfo.error="unknown_or_legacy_frame_type";
  Serial.printf("[SEC] REJECT untrusted frame kind=%s bytes=%u\n",frameKind(frame,n),unsigned(n));
}
void sendHaris(){
  if(!config::HARIS_ENABLED||config::TEST_MODE||!radioReady||!harisChallenge||!markazEpoch||nowMs()-harisHelloAt>180000)return;
  if(!keyProvisioned(config::LINK_KEY_WITH_HARRIS,sizeof(config::LINK_KEY_WITH_HARRIS))){Serial.println("[SEC] Harris link key not provisioned; alert refused");return;}
  auto now=nowMs();auto a=brain.evaluate(now);auto w=brain.water(now);
  bool tamper=markazTamper();
  bool changed=!statusSent||lastSentStatus!=a.effective||lastSentFresh!=a.fresh||lastSentHeld!=a.held;
  if((!changed&&now<nextStatusTx&&!tamper)||now<nextTx||now-lastRadioRx<250||radioInterrupt)return;
  if(++commandSequence==0){ // counter wrapped: bump persisted epoch, never reuse a nonce
    ++markazEpoch;preferences.putULong("sec_epoch",markazEpoch);commandSequence=1;
  }
  haris::Message m;m.epoch=markazEpoch;m.counter=commandSequence;m.status=a.effective;
  m.fresh=a.fresh;m.held=a.held;m.tamper=tamper;m.challenge=harisChallenge;
  { // Evidence echo: the authenticated telemetry frame behind this decision.
    const auto &sample=brain.sample();
    if(brain.received()&&sample.sequenced){
      m.evidenceCounter=sample.seq;
      if(!strncmp(sample.boot,"epoch-",6))m.evidenceEpoch=(uint32_t)strtoul(sample.boot+6,nullptr,10);
      if(!m.evidenceEpoch||!m.evidenceCounter){m.evidenceEpoch=0;m.evidenceCounter=0;}
    }
  }
  m.levelMm=oued::finite(w.level)?lround(w.level*10):-1;m.etaSec=oued::finite(w.eta)?lround(w.eta*60):-1;
  // A remote fresh indication expires no later than the Raqib data itself.
  m.ttlMs=a.fresh?std::max(uint64_t(1),uint64_t(settings.staleMs)-brain.age(now)):settings.staleMs;
  uint8_t frame[oued_sec::frameSizeFor(oued_sec::MSG_ALERT)];
  size_t n=haris::encodeAlert(m,config::LINK_KEY_WITH_HARRIS,frame,sizeof(frame));
  bool sent=n&&sendRadio(frame,n);harisInfo.nextTx=nextTx;
  if(!sent){++harisInfo.errors;nextStatusTx=now+5000;return;}
  statusSent=true;lastSentStatus=a.effective;lastSentFresh=a.fresh;lastSentHeld=a.held;
  harisInfo.sentSeq=m.counter;sentAlertEpoch=m.epoch;harisInfo.sentAt=now;harisInfo.sentStatus=a.effective;
  harisInfo.acked=false;harisInfo.displayed=false;harisInfo.played=false;
  nextStatusTx=now+config::HARIS_HEARTBEAT_MS+(esp_random()%500);
  Serial.printf("HARIS sent status=%s seq=%lu evidence=%lu/%lu; receipt pending\n",oued::name(a.effective),(unsigned long)m.counter,(unsigned long)m.evidenceEpoch,(unsigned long)m.evidenceCounter);
}
void updateSnapshot(){
  auto now=nowMs();if(now-lastSnapshotAt<250)return;lastSnapshotAt=now;
  auto alert=brain.evaluate(now);
  if(!config::TEST_MODE && alert.effective!=savedStatus && alert.effective!=oued::UNKNOWN){
    savedStatus=alert.effective;preferences.putUChar("last_status",savedStatus);
  }
  linkInfo.radioReady=radioReady;linkInfo.tamperMarkaz=markazTamper();
  linkInfo.raqibKeyFp=oued_sec::keyFingerprint(config::LINK_KEY_WITH_RAQIB);
  linkInfo.harisKeyFp=oued_sec::keyFingerprint(config::LINK_KEY_WITH_HARRIS);
  harisInfo.nextTx=nextTx;harisInfo.peerReady=harisChallenge!=0&&now-harisHelloAt<=180000;
  oued::snapshot(reportDoc,brain,now,settings,linkInfo,harisInfo,config::CONFIG_ID,bootId,config::TEST_MODE,
    config::HUMIDITY_UNIT,config::RAIN_UNIT,config::WATER_UNIT,config::SOUND_UNIT);
  auto diag=reportDoc.createNestedObject("radio_diagnostics");diag["revision"]="3.2.0";
  diag["frequency_mhz"]=config::FREQUENCY;diag["key_id"]=radioDiag.keyId;
  diag["rx_packets"]=radioDiag.rx;diag["rx_errors"]=radioDiag.rxErrors;diag["dio_edges"]=uint32_t(radioEdges);
  diag["polled_packets"]=radioDiag.polled;diag["tx_packets"]=radioDiag.tx;diag["tx_errors"]=radioDiag.txErrors;
  diag["hello_received"]=radioDiag.helloRx;diag["hello_accepted"]=radioDiag.helloOk;
  diag["hello_rejected"]=radioDiag.helloRejected;diag["last_hello"]=radioDiag.lastHello;
  diag["rx_start_code"]=radioDiag.rxStartCode;diag["last_read_code"]=radioDiag.lastReadCode;
  if(reportDoc.overflowed()||measureJson(reportDoc)>=sizeof(sharedSnapshot)){Serial.println("Snapshot overflow");return;}
  if(xSemaphoreTake(snapshotLock,0)==pdTRUE){sharedSnapshotLength=serializeJson(reportDoc,sharedSnapshot,sizeof(sharedSnapshot));xSemaphoreGive(snapshotLock);}
}

// Wi-Fi/MQTT blocking reconnects run on a separate task. Radio + alert computation continue.
// MQTT runs over TLS (WiFiClientSecure + broker CA) whenever MQTT_TLS is
// configured; with TLS on and no CA provisioned the task refuses to fall
// back to plaintext. Plaintext remains available only as an explicit,
// serial-logged lab setting (MQTT_TLS=false at configure time).
WiFiClient tcp;
WiFiClientSecure secureTcp;
PubSubClient mqttPlain(tcp);
PubSubClient mqttSecure(secureTcp);
PubSubClient *mqtt=&mqttPlain;
static StaticJsonDocument<6144> networkDoc;
static char networkBuffer[6144];
String requestTopic,stateTopic,presenceTopic;
uint32_t reportSequence=0;
void mqttMessage(char *topic,uint8_t *payload,unsigned n){
  if(requestTopic!=topic||n>100)return;
  StaticJsonDocument<192> request;
  if(deserializeJson(request,payload,n))return;
  const char *id=request["request_id"];if(!id||strlen(id)!=32)return;
  for(unsigned i=0;i<32;i++)if(!((id[i]>='0'&&id[i]<='9')||(id[i]>='a'&&id[i]<='f')))return;
  char requestId[33];strcpy(requestId,id);
  if(xSemaphoreTake(snapshotLock,pdMS_TO_TICKS(20))!=pdTRUE)return;
  size_t length=sharedSnapshotLength;if(length)memcpy(networkBuffer,sharedSnapshot,length+1);
  xSemaphoreGive(snapshotLock);
  // Copy JSON strings into the document: networkBuffer is reused for output below.
  // Zero-copy parsing here would overwrite those strings during serialization.
  if(!length||deserializeJson(networkDoc,static_cast<const char*>(networkBuffer),length))return;
  auto now=nowMs();uint64_t computed=networkDoc["computed_uptime_ms"].as<uint64_t>();
  if(now<computed||now-computed>2000)return; // Do not relabel a stalled computation as a fresh report.
  networkDoc["request_id"]=requestId;networkDoc["report_seq"]=++reportSequence;networkDoc["uptime_ms"]=now;
  if(networkDoc.overflowed()||measureJson(networkDoc)>=sizeof(networkBuffer))return;
  length=serializeJson(networkDoc,networkBuffer,sizeof(networkBuffer));mqtt->publish(stateTopic.c_str(),(const uint8_t*)networkBuffer,length,false);
}
void networkTask(void*){
  requestTopic=String(config::TOPIC_PREFIX)+"/request";stateTopic=String(config::TOPIC_PREFIX)+"/state";presenceTopic=String(config::TOPIC_PREFIX)+"/presence";
  WiFi.mode(WIFI_STA);WiFi.setSleep(false);tcp.setTimeout(1);
  if(config::MQTT_TLS){
    if(!config::MQTT_CA_PEM[0]){
      Serial.println("[SEC] MQTT over TLS requested but no broker CA configured; refusing plaintext MQTT");
      for(;;)vTaskDelay(pdMS_TO_TICKS(1000)); // fail closed; radio/dashboard-local paths continue
    }
    secureTcp.setCACert(config::MQTT_CA_PEM);
    mqtt=&mqttSecure;
    Serial.println("[SEC] MQTT over TLS (broker CA verification on)");
  }else{
    Serial.println("[SEC] WARNING: MQTT plaintext enabled (lab only; set mqtt_tls for production)");
  }
  mqtt->setServer(config::MQTT_HOST,config::MQTT_PORT);mqtt->setBufferSize(7168);mqtt->setSocketTimeout(1);mqtt->setKeepAlive(15);mqtt->setCallback(mqttMessage);
  uint64_t nextWifi=0,nextMqtt=0;
  for(;;){
    auto now=nowMs();
    if(WiFi.status()!=WL_CONNECTED){
      if(now>=nextWifi){nextWifi=now+15000;WiFi.begin(config::WIFI_SSID,config::WIFI_PASSWORD);Serial.println("Wi-Fi connecting...");}
    }else if(!mqtt->connected()){
      if(now>=nextMqtt){
        nextMqtt=now+5000;char client[40];snprintf(client,sizeof(client),"oued_markaz_%08lx",(unsigned long)bootId);
        if(mqtt->connect(client,config::MQTT_USER,config::MQTT_PASSWORD,presenceTopic.c_str(),0,true,"offline")){
          mqtt->subscribe(requestTopic.c_str(),0);mqtt->publish(presenceTopic.c_str(),"online",true);
          Serial.printf("MQTT connected; Markaz IP %s\n",WiFi.localIP().toString().c_str());
        }else Serial.printf("MQTT failed state=%d\n",mqtt->state());
      }
    }else mqtt->loop();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
void serialTest(){
  if(!config::TEST_MODE)return;
  static char line[270];static size_t used=0;static bool overflow=false;
  // Bounded per iteration so continuous USB input cannot starve status computation.
  for(unsigned i=0;i<128&&Serial.available();i++){
    char c=Serial.read();if(c=='\r')continue;
    if(c=='\n'){
      if(!overflow&&used>5&&!strncmp(line,"TEST ",5))acceptSerialTest(line+5,used-5);
      else Serial.println("Use TEST followed by one JSON object (max 255 bytes)");
      used=0;overflow=false;
    }else if(used<sizeof(line)-1)line[used++]=c;else overflow=true;
  }
}
void drawMarkazScreen(){
  auto now=nowMs();if(now<nextMarkazScreen)return;nextMarkazScreen=now+1000;
  if(!markazOledReady){
    if(now<nextMarkazOledInit)return;nextMarkazOledInit=now+5000;
    pinMode(36,OUTPUT);digitalWrite(36,LOW);delay(100);
    Wire.begin(17,18);Wire.setTimeOut(50);Wire.setClock(400000);
    markazOledReady=markazDisplay.begin(SSD1306_SWITCHCAPVCC,0x3C,true,false);
    Serial.printf("[OLED] Markaz display %s\n",markazOledReady?"ready":"init FAILED (check OLED wiring/power)");
    if(!markazOledReady)return;
    markazDisplay.setTextWrap(false);
  }
  auto w=brain.water(now);auto a=brain.evaluate(now);auto sample=brain.sample();
  markazDisplay.clearDisplay();markazDisplay.setTextColor(SSD1306_WHITE);
  markazDisplay.setTextSize(1);markazDisplay.setCursor(0,0);
  markazDisplay.printf("MARKAZ %s\n",mqtt->connected()?"MQTT":"NO-MQTT");
  markazDisplay.setTextSize(2);
  if(brain.received()&&oued::finite(sample.water))markazDisplay.printf("%.1f\n",sample.water);
  else markazDisplay.print("--\n");
  markazDisplay.setTextSize(1);
  markazDisplay.print("ULTRASONIC cm\n");
  if(oued::finite(w.level))markazDisplay.printf("LEVEL %.1f\n",w.level);
  else markazDisplay.printf("LEVEL %s\n",w.status);
  markazDisplay.printf("STAT %s%s\n",oued::name(a.effective),a.held?" HELD":"");
  if(a.fresh&&a.effective==oued::OVERFLOW)markazDisplay.print("BARRIER DOWN\n");
  else markazDisplay.printf("RX %lu\n",(unsigned long)linkInfo.accepted);
  markazDisplay.display();
}
#endif

#if defined(ROLE_HARIS_TEST) || defined(ROLE_HARIS)
haris::Message lastAlert;
haris::Ack waitingAck;
bool haveAlert=false,ackPending=false,expiredPrinted=false;
uint64_t alertAt=0;
uint32_t currentChallenge=0,harrisEpoch=0,harrisFrameCounter=0;
uint64_t helloAt=0,nextHello=0;
oued_sec::ReplayGuard markazRxGuard;
bool harrisTamper(){
  return config::TAMPER_GPIO>=0&&digitalRead(config::TAMPER_GPIO)==HIGH;
}
uint32_t nextHarisCounter(){
  if(++harrisFrameCounter==0){ // wrapped: bump persisted epoch, never reuse a nonce
    Preferences prefs;
    if(prefs.begin("oued_sec",false)){
      harrisEpoch=prefs.getULong("epoch",0);
      if(harrisEpoch==UINT32_MAX)harrisEpoch=0;
      else{prefs.putULong("epoch",++harrisEpoch);}
      prefs.end();
    }
    harrisFrameCounter=harrisEpoch?1:0;
  }
  return harrisFrameCounter;
}
#ifdef ROLE_HARIS
haris::Oled harrisOled;
uint64_t nextScreenAt=0;
bool drawHarrisScreen(){
  auto now=nowMs();nextScreenAt=now+1000;
  auto view=haris::screenView(haveAlert,lastAlert,alertAt,now,radioReady,harrisTamper());
  return harrisOled.render(view,now);
}
#endif
void handleRadio(const uint8_t *frame,size_t n){
  if(n<3||frame[2]!=oued_sec::MSG_ALERT){
    Serial.printf("[SEC] HARRIS ignored non-alert frame kind=%s\n",frameKind(frame,n));return;
  }
  haris::Message m;
  auto reject=haris::decodeAlert(frame,n,config::LINK_KEY_WITH_HARRIS,markazRxGuard,m);
  if(reject!=oued_sec::Reject::None){
    Serial.printf("[SEC] HARRIS ALERT rejected reason=%s\n",oued_sec::rejectName(reject));return;
  }
  if(m.demo||!currentChallenge||m.challenge!=currentChallenge||nowMs()-helloAt>180000){
    Serial.println("[SEC] HARRIS ALERT rejected: demo, expired or mismatched challenge");return;
  }
  lastAlert=m;haveAlert=true;alertAt=nowMs();expiredPrinted=false;
  // Display and receipt only; no camera/speaker/relay actions are driven.
  Serial.printf("HARIS status=%s | level_cm=",oued::name(m.status));
  if(m.fresh&&m.levelMm>=0)Serial.printf("%.1f",m.levelMm/10.0);else Serial.print("unavailable");
  Serial.print(" | eta_minutes=");
  if(m.fresh&&m.etaSec>=0)Serial.printf("%.2f",m.etaSec/60.0);else Serial.print("unavailable");
  Serial.printf(" | voice_id=%s | fresh=%d | held=%d | tamper=%d | evidence=%lu/%lu | ttl=%lu ms\n",
    oued::voice(m.status,m.fresh),m.fresh,m.held,m.tamper,(unsigned long)m.evidenceEpoch,(unsigned long)m.evidenceCounter,(unsigned long)m.ttlMs);
  waitingAck={m.epoch,m.counter,false,false};ackPending=true;
#ifdef ROLE_HARIS
  waitingAck.displayed=drawHarrisScreen();
  Serial.printf("HARRIS OLED frame accepted=%d\n",waitingAck.displayed);
#endif
}
void harisTestLoop(){
  auto now=nowMs();
  if(ackPending&&now>=nextTx&&!radioInterrupt&&now-lastRadioRx>250){
    uint8_t frame[oued_sec::frameSizeFor(oued_sec::MSG_ACK)];
    auto n=haris::encodeAck(waitingAck,config::LINK_KEY_WITH_HARRIS,harrisEpoch,nextHarisCounter(),frame,sizeof(frame));
    if(n&&harrisEpoch&&sendRadio(frame,n)){
      ackPending=false;
      Serial.printf("HARIS receipt sent | seq=%lu | displayed=%d | played=0\n",
        (unsigned long)waitingAck.ackedCounter,waitingAck.displayed);
    }
  }
  if(!ackPending&&now>=nextHello&&now>=nextTx&&!radioInterrupt){
    uint32_t challenge=0;while(!challenge)challenge=esp_random();
    uint8_t frame[oued_sec::frameSizeFor(oued_sec::MSG_HELLO)];
    const uint32_t fp=oued_sec::helloFingerprint(config::LINK_KEY_WITH_HARRIS,config::CONFIG_ID);
    auto n=haris::encodeHello(challenge,config::LINK_KEY_WITH_HARRIS,harrisEpoch,nextHarisCounter(),fp,frame,sizeof(frame));
    if(n&&harrisEpoch&&sendRadio(frame,n)){
      currentChallenge=challenge;helloAt=now;nextHello=now+config::HARIS_HEARTBEAT_MS+(esp_random()%500);
      ++radioDiag.helloTx;
      Serial.println("HARIS HELLO sent; waiting for Markaz");
    }
  }
  if(haveAlert&&!expiredPrinted&&now-alertAt>=lastAlert.ttlMs){
    expiredPrinted=true;
    Serial.printf("HARIS data expired | last_status=%s | level_cm=unavailable | eta_minutes=unavailable\n",
      oued::name(lastAlert.status));
#ifdef ROLE_HARIS
    drawHarrisScreen();
#endif
  }
#ifdef ROLE_HARIS
  if(now>=nextScreenAt&&!radioInterrupt){
    const bool displayed=drawHarrisScreen();
    if(haveAlert&&!expiredPrinted&&displayed&&!waitingAck.displayed){
      waitingAck.displayed=true;ackPending=true;
    }
  }
#endif
}
#endif

void setup(){
  Serial.begin(115200);delay(250);do{bootId=esp_random();}while(!bootId);
#ifdef ROLE_MARKAZ
  Serial.println("OUED SENTINEL 3.2 | MARKAZ | Raqib AES-GCM -> onboard brain -> MQTT/TLS + Haris");
  if(config::TEST_MODE)Serial.println("SERIAL TEST FIXTURE: radio and Haris TX disabled");
  snapshotLock=xSemaphoreCreateMutex();
  if(!snapshotLock){Serial.println("Fatal: snapshot mutex unavailable");for(;;)delay(1000);}
  if(config::TAMPER_GPIO>=0)pinMode(config::TAMPER_GPIO,INPUT_PULLUP);
  if(!config::TEST_MODE){
    preferences.begin("oued_markaz",false);savedStatus=preferences.getUChar("last_status",0);brain.restore(oued::Status(savedStatus));
    uint32_t storedEpoch=preferences.getULong("sec_epoch",0);
    if(storedEpoch==UINT32_MAX){Serial.println("[SEC] Markaz epoch exhausted; Harris alerts disabled until reprovisioning");}
    else{markazEpoch=storedEpoch+1;preferences.putULong("sec_epoch",markazEpoch);}
    telemetryRx.restore(preferences.getULong("rm_epoch",0),preferences.getULong("rm_ckpt",0));
    harisRxGuard.restore(preferences.getULong("mh_epoch",0),preferences.getULong("mh_ckpt",0));
    Serial.printf("[SEC] markaz_epoch=%lu raqib_keys=%s haris_keys=%s tamper_gpio=%d\n",
      (unsigned long)markazEpoch,
      keyProvisioned(config::LINK_KEY_WITH_RAQIB,sizeof(config::LINK_KEY_WITH_RAQIB))?"provisioned":"MISSING",
      keyProvisioned(config::LINK_KEY_WITH_HARRIS,sizeof(config::LINK_KEY_WITH_HARRIS))?"provisioned":"MISSING",
      config::TAMPER_GPIO);
  }
  harisInfo.enabled=config::HARIS_ENABLED;
  if(xTaskCreatePinnedToCore(networkTask,"markaz_network",8192,nullptr,1,nullptr,0)!=pdPASS)Serial.println("Network task could not start");
#elif defined(ROLE_HARIS)
  Serial.println("OUED SENTINEL | HARRIS OLED | LoRa status + water level + conditional ETA");
  Serial.println("Display acknowledgement means the I2C frame was accepted. Verify the screen visually.");
#else
  Serial.println("HARIS LINK TEST ONLY | no Wi-Fi, CYD, speaker, camera or relay outputs");
#endif
#if defined(ROLE_HARIS) || defined(ROLE_HARIS_TEST)
  if(config::TAMPER_GPIO>=0)pinMode(config::TAMPER_GPIO,INPUT_PULLUP);
  {
    Preferences prefs;
    if(prefs.begin("oued_sec",false)){
      uint32_t stored=prefs.getULong("epoch",0);
      if(stored==UINT32_MAX){Serial.println("[SEC] Harris epoch exhausted; transmission disabled");}
      else{harrisEpoch=stored+1;prefs.putULong("epoch",harrisEpoch);}
      prefs.end();
    }
  }
  Serial.printf("[SEC] harris_epoch=%lu link_key=%s tamper_gpio=%d\n",
    (unsigned long)harrisEpoch,
    keyProvisioned(config::LINK_KEY_WITH_HARRIS,sizeof(config::LINK_KEY_WITH_HARRIS))?"provisioned":"MISSING",
    config::TAMPER_GPIO);
#endif
  strcpy(radioDiag.keyId,"aes128-gcm");
  Serial.printf("LINK DIAG revision=3.2.0 chip=%012llX key_id=%s config_id=%s haris_enabled=%d test_mode=%d\n",
    (unsigned long long)ESP.getEfuseMac(),radioDiag.keyId,config::CONFIG_ID,config::HARIS_ENABLED,config::TEST_MODE);
  setupRadio();if(!config::RADIO_ENABLED)Serial.println("LoRa disabled: configure confirmed Raqib settings first");
#ifdef ROLE_HARIS
  Serial.printf("HARRIS OLED startup frame accepted=%d\n",drawHarrisScreen());
#endif
}
void loop(){
  auto now=nowMs();
  if(config::RADIO_ENABLED&&!radioReady&&now>=nextRadioAttempt){nextRadioAttempt=now+10000;setupRadio();}
  if(radioReady&&(radioInterrupt||now>=nextIrqPoll)){
    const bool viaDio=radioInterrupt;radioInterrupt=false;nextIrqPoll=now+100;
    const uint32_t irq=radio.getIrqFlags();
    const auto event=oued_radio::classify(irq);
    if(event==oued_radio::Event::Packet){
      size_t n=radio.getPacketLength();uint8_t frame[256];
      int result=n&&n<=255?radio.readData(frame,n):RADIOLIB_ERR_PACKET_TOO_LONG;
      radioDiag.lastReadCode=result;
      if(result==RADIOLIB_ERR_NONE){
        ++radioDiag.rx;if(!viaDio)++radioDiag.polled;
        lastRadioRx=nowMs();
        Serial.printf("RADIO RX kind=%s bytes=%u RSSI=%.1f SNR=%.1f via=%s\n",frameKind(frame,n),unsigned(n),radio.getRSSI(),radio.getSNR(),viaDio?"DIO1":"poll");
        handleRadio(frame,n);
      }else{
        ++radioDiag.rxErrors;Serial.printf("RADIO RX ERROR code=%d irq=0x%04lx\n",result,(unsigned long)irq);
#ifdef ROLE_MARKAZ
        ++linkInfo.rejected;linkInfo.error="radio_crc_or_read_error";
#endif
      }
      receiveMode();
    }else if(event==oued_radio::Event::Error){
      ++radioDiag.rxErrors;Serial.printf("RADIO RX IRQ ERROR irq=0x%04lx\n",(unsigned long)irq);
#ifdef ROLE_MARKAZ
      ++linkInfo.rejected;linkInfo.error="radio_crc_or_header_error";
#endif
      receiveMode();
    }else if(irq&RADIOLIB_SX126X_IRQ_TX_DONE){
      // Clear only the stale TX flag. Do not restart a receiver mid-packet.
      radio.clearIrqFlags(RADIOLIB_SX126X_IRQ_TX_DONE);
    }
  }
#ifdef ROLE_MARKAZ
  serialTest();sendHaris();updateSnapshot();drawMarkazScreen();
#else
  harisTestLoop();
#endif
  printDiagnostic();
  delay(1);
}
