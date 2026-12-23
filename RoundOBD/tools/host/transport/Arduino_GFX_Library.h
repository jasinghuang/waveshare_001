#pragma once
#include "Arduino.h"
struct FakeSerial {template<class... T> void printf(const char*,T...) {}};
inline FakeSerial Serial;
enum {BEGIN_WRITE,END_WRITE,DELAY,WRITE_COMMAND_8,WRITE_C8_D8};
class Arduino_DataBus {
public:
  virtual bool begin(int32_t,int8_t)=0;
  virtual void beginWrite()=0;virtual void endWrite()=0;
  virtual void writeCommand(uint8_t)=0;virtual void writeCommand16(uint16_t)=0;
  virtual void writeCommandBytes(uint8_t*,uint32_t)=0;
  virtual void write(uint8_t)=0;virtual void write16(uint16_t)=0;
  virtual void writeC8D8(uint8_t,uint8_t)=0;virtual void writeC8D16(uint8_t,uint16_t)=0;
  virtual void writeC8D16D16(uint8_t,uint16_t,uint16_t)=0;virtual void writeC8D16D16Split(uint8_t,uint16_t,uint16_t)=0;
  virtual void writeRepeat(uint16_t,uint32_t)=0;virtual void writeBytes(uint8_t*,uint32_t)=0;
  virtual void writePixels(uint16_t*,uint32_t)=0;virtual void batchOperation(const uint8_t*,size_t)=0;
};
class Arduino_CO5300 {
  Arduino_DataBus *bus;
public:
  Arduino_CO5300(Arduino_DataBus *b,int,int,int,int,int,int,int,int):bus(b) {}
  void startWrite(){bus->beginWrite();}void endWrite(){bus->endWrite();}
  void writeAddrWindow(int x,int y,int w,int h) {
    bus->writeC8D16D16(0x2a,x+6,x+6+w-1);bus->writeC8D16D16(0x2b,y,y+h-1);bus->writeCommand(0x2c);
  }
  virtual void draw16bitBeRGBBitmap(int16_t,int16_t,uint16_t*,int16_t,int16_t) {}
};
