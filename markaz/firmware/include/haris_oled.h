#pragma once
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "haris_view.h"
#include "oled_transport.h"

namespace haris {
class Oled {
  Adafruit_SSD1306 display{128,64,&Wire,21};
  bool ready=false;
  uint64_t nextInit=0;
 public:
  bool render(const ScreenView &v,uint64_t now) {
    if(!ready){
      if(now<nextInit)return false;
      nextInit=now+5000;
      pinMode(36,OUTPUT);digitalWrite(36,LOW);delay(100);
      Wire.begin(17,18);Wire.setTimeOut(50);Wire.setClock(400000);
      if(!display.begin(SSD1306_SWITCHCAPVCC,0x3C,true,false))return false;
      display.setRotation(0);display.setTextWrap(false);ready=true;
    }
    display.clearDisplay();display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);display.setCursor(0,0);display.print(v.heading);
    display.setTextSize(2);display.setCursor(0,13);display.print(v.status);
    display.setTextSize(1);display.setCursor(0,34);display.print(v.level);
    display.setCursor(0,44);display.print(v.eta);
    display.setCursor(0,56);display.print(v.footer);
    Wire.setClock(400000);
    ready=writeOledFrame(Wire,0x3C,display.getBuffer(),1024);
    return ready;
  }
};
}
