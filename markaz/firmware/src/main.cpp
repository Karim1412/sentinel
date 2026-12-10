#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include <ArduinoJson.h>
#include <esp_timer.h>
#include <esp_system.h>
#include "engine.h"
#include "input.h"
#include "haris_protocol.h"
#include "snapshot.h"
#include "radio_events.h"
#ifdef ROLE_HARIS
#include "haris_oled.h"
#endif
#if __has_include("local_config.h")
#include "local_config.h"
#else
#include "config.example.h"
#endif
#ifdef ROLE_MARKAZ
#include <WiFi.h>
#include <PubSubClient.h>
#include <Preferences.h>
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
const char *frameKind(const char *frame,size_t n){
  StaticJsonDocument<1024>d;
  if(!oued::flatJson(frame,n)||deserializeJson(d,frame,n))return "invalid_json";
  if(d["t"]=="hello")return "hello";
  if(d["t"]=="ack")return "ack";
  if(d["t"]=="alert")return "alert";
  if(d.containsKey("humidity")&&d.containsKey("water_level"))return "telemetry";
  return "other";
}
void printDiagnostic(){
  auto now=nowMs();if(now<nextDiagnostic)return;nextDiagnostic=now+15000;
  Serial.printf("RADIO DIAG ready=%d rx=%lu rx_errors=%lu dio=%lu polled=%lu tx=%lu tx_errors=%lu hello_rx=%lu hello_ok=%lu hello_tx=%lu last_hello=%s\n",
    radioReady,(unsigned long)radioDiag.rx,(unsigned long)radioDiag.rxErrors,(unsigned long)radioEdges,
    (unsigned long)radioDiag.polled,(unsigned long)radioDiag.tx,(unsigned long)radioDiag.txErrors,
    (unsigned long)radioDiag.helloRx,(unsigned long)radioDiag.helloOk,(unsigned long)radioDiag.helloTx,radioDiag.lastHello);
}
bool sendRadio(const char *frame,size_t n){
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
oued::SourceGuard sourceGuard;
oued::LinkInfo linkInfo;
oued::HarisInfo harisInfo;
Preferences preferences;
uint8_t savedStatus=0;
uint32_t commandSequence=0;
char harisNonce[17]={0},sentNonce[17]={0};uint64_t harisHelloAt=0;
uint64_t nextStatusTx=0,lastSnapshotAt=0;
bool statusSent=false,lastSentFresh=false,lastSentHeld=false;
oued::Status lastSentStatus=oued::UNKNOWN;
SemaphoreHandle_t snapshotLock;
char sharedSnapshot[6144]={0};
size_t sharedSnapshotLength=0;
static StaticJsonDocument<6144> reportDoc;

void acceptTelemetry(const char *frame,size_t n){
  oued::Sample s;const char *error=nullptr;bool reset=false;
  if(!oued::parseSample(frame,n,settings,s,error)){++linkInfo.rejected;linkInfo.error=error;return;}
  if(!sourceGuard.accept(s,config::ALLOW_LEGACY,reset)){++linkInfo.rejected;linkInfo.error="duplicate_or_disallowed_source";return;}
  brain.ingest(s,nowMs(),reset);++linkInfo.accepted;linkInfo.error="none";
  auto w=brain.water(nowMs());auto a=brain.evaluate(nowMs());
  Serial.printf("RAQIB received #%lu | water=%s | status=%s\n",(unsigned long)linkInfo.accepted,w.status,oued::name(a.effective));
}
void handleRadio(const char *frame,size_t n){
  char nonce[17];
  if(!strcmp(frameKind(frame,n),"hello")){
    ++radioDiag.helloRx;const char *reason="disabled";
    if(config::HARIS_ENABLED&&haris::decodeHello(frame,n,config::HARIS_KEY,nonce,&reason)){
      if(strcmp(nonce,harisNonce)){strcpy(harisNonce,nonce);nextStatusTx=0;}
      harisHelloAt=nowMs();++radioDiag.helloOk;radioDiag.lastHello="accepted";
      Serial.println("HARIS HELLO accepted; preparing status");
    }else{
      ++radioDiag.helloRejected;radioDiag.lastHello=reason;
      Serial.printf("HARIS HELLO REJECTED reason=%s\n",reason);
    }
    return;
  }
  haris::Ack ack;
  if(haris::decodeAck(frame,n,config::HARIS_KEY,ack)){
    if(config::HARIS_ENABLED && ack.boot==bootId && ack.seq==harisInfo.sentSeq &&
       harisInfo.sentSeq && !strcmp(ack.nonce,sentNonce) && nowMs()-harisInfo.sentAt<=180000){
      harisInfo.acked=true;harisInfo.ackedSeq=ack.seq;harisInfo.ackedAt=nowMs();
      harisInfo.displayed=ack.displayed;harisInfo.played=ack.played;
      Serial.printf("HARIS receipt ACK %lu, display=%d voice=%d\n",(unsigned long)ack.seq,ack.displayed,ack.played);
    }
    return;
  }
  linkInfo.rssi=radio.getRSSI();linkInfo.snr=radio.getSNR();acceptTelemetry(frame,n);
}
void sendHaris(){
  if(!config::HARIS_ENABLED||config::TEST_MODE||!radioReady||!harisNonce[0]||nowMs()-harisHelloAt>180000)return;
  auto now=nowMs();auto a=brain.evaluate(now);auto w=brain.water(now);
  bool changed=!statusSent||lastSentStatus!=a.effective||lastSentFresh!=a.fresh||lastSentHeld!=a.held;
  if((!changed&&now<nextStatusTx)||now<nextTx||now-lastRadioRx<250||radioInterrupt)return;
  haris::Message m;m.boot=bootId;m.seq=++commandSequence;m.status=a.effective;m.fresh=a.fresh;m.held=a.held;strcpy(m.nonce,harisNonce);
  m.levelMm=oued::finite(w.level)?lround(w.level*10):-1;m.etaSec=oued::finite(w.eta)?lround(w.eta*60):-1;
  // A remote fresh indication expires no later than the Raqib data itself.
  m.ttl=a.fresh?std::max(uint64_t(1),uint64_t(settings.staleMs)-brain.age(now)):settings.staleMs;
  char frame[256];size_t n=haris::encode(m,config::HARIS_KEY,frame,sizeof(frame));
  bool sent=n&&sendRadio(frame,n);harisInfo.nextTx=nextTx;
  if(!sent){++harisInfo.errors;nextStatusTx=now+5000;return;}
  statusSent=true;lastSentStatus=a.effective;lastSentFresh=a.fresh;lastSentHeld=a.held;
  harisInfo.sentSeq=m.seq;harisInfo.sentAt=now;harisInfo.sentStatus=a.effective;strcpy(sentNonce,m.nonce);
  harisInfo.acked=false;harisInfo.displayed=false;harisInfo.played=false;
  nextStatusTx=now+config::HARIS_HEARTBEAT_MS+(esp_random()%500);
  Serial.printf("HARIS sent status=%s seq=%lu; receipt pending\n",oued::name(a.effective),(unsigned long)m.seq);
}
void updateSnapshot(){
  auto now=nowMs();if(now-lastSnapshotAt<250)return;lastSnapshotAt=now;
  auto alert=brain.evaluate(now);
  if(!config::TEST_MODE && alert.effective!=savedStatus && alert.effective!=oued::UNKNOWN){
    savedStatus=alert.effective;preferences.putUChar("last_status",savedStatus);
  }
  linkInfo.radioReady=radioReady;harisInfo.nextTx=nextTx;harisInfo.peerReady=harisNonce[0]&&now-harisHelloAt<=180000;
  oued::snapshot(reportDoc,brain,now,settings,linkInfo,harisInfo,config::CONFIG_ID,bootId,config::TEST_MODE,
    config::HUMIDITY_UNIT,config::RAIN_UNIT,config::WATER_UNIT,config::SOUND_UNIT);
  auto diag=reportDoc.createNestedObject("radio_diagnostics");diag["revision"]="3.1.4";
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
WiFiClient tcp;
PubSubClient mqtt(tcp);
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
  length=serializeJson(networkDoc,networkBuffer,sizeof(networkBuffer));mqtt.publish(stateTopic.c_str(),(const uint8_t*)networkBuffer,length,false);
}
void networkTask(void*){
  requestTopic=String(config::TOPIC_PREFIX)+"/request";stateTopic=String(config::TOPIC_PREFIX)+"/state";presenceTopic=String(config::TOPIC_PREFIX)+"/presence";
  WiFi.mode(WIFI_STA);WiFi.setSleep(false);tcp.setTimeout(1);
  mqtt.setServer(config::MQTT_HOST,config::MQTT_PORT);mqtt.setBufferSize(7168);mqtt.setSocketTimeout(1);mqtt.setKeepAlive(15);mqtt.setCallback(mqttMessage);
  uint64_t nextWifi=0,nextMqtt=0;
  for(;;){
    auto now=nowMs();
    if(WiFi.status()!=WL_CONNECTED){
      if(now>=nextWifi){nextWifi=now+15000;WiFi.begin(config::WIFI_SSID,config::WIFI_PASSWORD);Serial.println("Wi-Fi connecting...");}
    }else if(!mqtt.connected()){
      if(now>=nextMqtt){
        nextMqtt=now+5000;char client[40];snprintf(client,sizeof(client),"oued_markaz_%08lx",(unsigned long)bootId);
        if(mqtt.connect(client,config::MQTT_USER,config::MQTT_PASSWORD,presenceTopic.c_str(),0,true,"offline")){
          mqtt.subscribe(requestTopic.c_str(),0);mqtt.publish(presenceTopic.c_str(),"online",true);
          Serial.printf("MQTT connected; Markaz IP %s\n",WiFi.localIP().toString().c_str());
        }else Serial.printf("MQTT failed state=%d\n",mqtt.state());
      }
    }else mqtt.loop();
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
      if(!overflow&&used>5&&!strncmp(line,"TEST ",5))acceptTelemetry(line+5,used-5);
      else Serial.println("Use TEST followed by one JSON object (max 255 bytes)");
      used=0;overflow=false;
    }else if(used<sizeof(line)-1)line[used++]=c;else overflow=true;
  }
}
#endif

#if defined(ROLE_HARIS_TEST) || defined(ROLE_HARIS)
haris::Message lastAlert;
haris::Ack waitingAck;
bool haveAlert=false,ackPending=false,expiredPrinted=false;
uint64_t alertAt=0;
char currentNonce[17]={0};uint64_t helloAt=0,nextHello=0;
uint32_t retiredBoots[8]={0};unsigned retiredSlot=0;
#ifdef ROLE_HARIS
haris::Oled harrisOled;
uint64_t nextScreenAt=0;
bool drawHarrisScreen(){
  auto now=nowMs();nextScreenAt=now+1000;
  auto view=haris::screenView(haveAlert,lastAlert,alertAt,now,radioReady);
  return harrisOled.render(view,now);
}
#endif
void handleRadio(const char *frame,size_t n){
  if(strcmp(frameKind(frame,n),"alert"))return;
  haris::Message m;
  if(!haris::decode(frame,n,config::HARIS_KEY,m)){Serial.println("HARRIS ALERT rejected: invalid frame or authentication");return;}
  if(m.demo||!currentNonce[0]||strcmp(m.nonce,currentNonce)||nowMs()-helloAt>180000){
    Serial.println("HARRIS ALERT rejected: demo, expired or mismatched challenge");return;
  }
  if(haveAlert){
    if(m.boot==lastAlert.boot&&m.seq<=lastAlert.seq)return;
    if(m.boot!=lastAlert.boot){for(auto b:retiredBoots)if(b==m.boot)return;retiredBoots[retiredSlot++%8]=lastAlert.boot;}
  }
  lastAlert=m;haveAlert=true;alertAt=nowMs();expiredPrinted=false;
  // Display and receipt only; no camera/speaker/relay actions are driven.
  Serial.printf("HARIS status=%s | level_cm=",oued::name(m.status));
  if(m.fresh&&m.levelMm>=0)Serial.printf("%.1f",m.levelMm/10.0);else Serial.print("unavailable");
  Serial.print(" | eta_minutes=");
  if(m.fresh&&m.etaSec>=0)Serial.printf("%.2f",m.etaSec/60.0);else Serial.print("unavailable");
  Serial.printf(" | voice_id=%s | fresh=%d | held=%d | ttl=%lu ms\n",
    oued::voice(m.status,m.fresh),m.fresh,m.held,(unsigned long)m.ttl);
  waitingAck={m.boot,m.seq,false,false};strcpy(waitingAck.nonce,m.nonce);ackPending=true;
#ifdef ROLE_HARIS
  waitingAck.displayed=drawHarrisScreen();
  Serial.printf("HARRIS OLED frame accepted=%d\n",waitingAck.displayed);
#endif
}
void harisTestLoop(){
  auto now=nowMs();
  if(ackPending&&now>=nextTx&&!radioInterrupt&&now-lastRadioRx>250){
    char frame[256];auto n=haris::encodeAck(waitingAck,config::HARIS_KEY,frame,sizeof(frame));
    if(n&&sendRadio(frame,n)){
      ackPending=false;
      Serial.printf("HARIS receipt sent | seq=%lu | displayed=%d | played=0\n",
        (unsigned long)waitingAck.seq,waitingAck.displayed);
    }
  }
  if(!ackPending&&now>=nextHello&&now>=nextTx&&!radioInterrupt){
    uint64_t random;esp_fill_random(&random,sizeof(random));char nonce[17];snprintf(nonce,sizeof(nonce),"%016llx",(unsigned long long)random);
    char frame[256];auto n=haris::encodeHello(nonce,config::HARIS_KEY,frame,sizeof(frame));
    if(n&&sendRadio(frame,n)){
      strcpy(currentNonce,nonce);helloAt=now;nextHello=now+config::HARIS_HEARTBEAT_MS+(esp_random()%500);
      ++radioDiag.helloTx;
      Serial.println("HARIS HELLO sent; waiting for Markaz");
    }
  }
  if(haveAlert&&!expiredPrinted&&now-alertAt>=lastAlert.ttl){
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
  Serial.println("OUED SENTINEL 3.0 | MARKAZ | Raqib JSON -> onboard brain -> MQTT + Haris");
  if(config::TEST_MODE)Serial.println("SERIAL TEST FIXTURE: radio and Haris TX disabled");
  snapshotLock=xSemaphoreCreateMutex();
  if(!snapshotLock){Serial.println("Fatal: snapshot mutex unavailable");for(;;)delay(1000);}
  if(!config::TEST_MODE){preferences.begin("oued_markaz",false);savedStatus=preferences.getUChar("last_status",0);brain.restore(oued::Status(savedStatus));}
  harisInfo.enabled=config::HARIS_ENABLED;
  if(xTaskCreatePinnedToCore(networkTask,"markaz_network",8192,nullptr,1,nullptr,0)!=pdPASS)Serial.println("Network task could not start");
#elif defined(ROLE_HARIS)
  Serial.println("OUED SENTINEL | HARRIS OLED | LoRa status + water level + conditional ETA");
  Serial.println("Display acknowledgement means the I2C frame was accepted. Verify the screen visually.");
#else
  Serial.println("HARIS LINK TEST ONLY | no Wi-Fi, CYD, speaker, camera or relay outputs");
#endif
  char keyTag[33]={0};
  if(haris::mac("OUED3|diagnostic-key-id",config::HARIS_KEY,keyTag)){
    memcpy(radioDiag.keyId,keyTag,16);radioDiag.keyId[16]=0;
  }else strcpy(radioDiag.keyId,"hmac_failed");
  Serial.printf("LINK DIAG revision=3.1.4 chip=%012llX key_id=%s config_id=%s haris_enabled=%d test_mode=%d\n",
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
      size_t n=radio.getPacketLength();char frame[256];
      int result=n&&n<=255?radio.readData((uint8_t*)frame,n):RADIOLIB_ERR_PACKET_TOO_LONG;
      radioDiag.lastReadCode=result;
      if(result==RADIOLIB_ERR_NONE){
        ++radioDiag.rx;if(!viaDio)++radioDiag.polled;
        frame[n]=0;lastRadioRx=nowMs();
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
  serialTest();sendHaris();updateSnapshot();
#else
  harisTestLoop();
#endif
  printDiagnostic();
  delay(1);
}
