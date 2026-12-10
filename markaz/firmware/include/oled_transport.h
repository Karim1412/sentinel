#pragma once
#include <stddef.h>
#include <stdint.h>

namespace haris {
// SSD1306 horizontal addressing; every transaction must be accepted by the OLED.
// This confirms I2C delivery, not human-visible pixels or continuous screen health.
template<class Bus> bool writeOledFrame(Bus &bus,uint8_t address,const uint8_t *buffer,size_t size) {
  if(!buffer||size!=1024)return false;
  const uint8_t commands[]={0x20,0x00,0x21,0,127,0x22,0,7,0xA4,0xA6,0xAF};
  bus.beginTransmission(address);
  size_t written=bus.write(uint8_t(0x00));written+=bus.write(commands,sizeof(commands));
  if(bus.endTransmission()!=0||written!=sizeof(commands)+1)return false;
  for(size_t offset=0;offset<size;){
    const size_t count=size-offset>31?31:size-offset;
    bus.beginTransmission(address);
    written=bus.write(uint8_t(0x40));written+=bus.write(buffer+offset,count);
    if(bus.endTransmission()!=0||written!=count+1)return false;
    offset+=count;
  }
  return true;
}
}
