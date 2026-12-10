#pragma once
#include <stdint.h>

namespace oued_radio {
// SX126x hardware IRQ bits, not RadioLib's generic bit positions.
constexpr uint32_t TX_DONE=0x01,RX_DONE=0x02,HEADER_VALID=0x10,HEADER_ERROR=0x20,CRC_ERROR=0x40,TIMEOUT=0x200;
enum class Event { None, Packet, Error };
inline Event classify(uint32_t flags) {
  if(flags&RX_DONE)return Event::Packet; // readData will validate payload CRC.
  if((flags&(CRC_ERROR|TIMEOUT))||((flags&HEADER_ERROR)&&!(flags&HEADER_VALID)))return Event::Error;
  return Event::None; // A transmit-complete interrupt is not a received packet.
}
}
