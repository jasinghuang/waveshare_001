#include <assert.h>
#include <atomic>
#include <deque>
#include <string>
#include <vector>
#include "Arduino.h"
#include "pin_config.h"
#include "diagnostic_log.h"

uint32_t hostMs=0;
constexpr int pdTRUE=1;
int pdMS_TO_TICKS(int ms) { return ms; }
struct Stop {};
bool locked=false, busy=false, finished=false;
void vTaskDelay(int ms) { if(ms==1500) assert(locked);hostMs+=ms;if((ms>=200 && ms!=600 && ms!=1500) || finished) throw Stop{}; }
bool i2cLock(uint32_t) { if(busy) return false;assert(!locked);locked=true;return true; }
void i2cUnlock() { assert(locked);locked=false; }
struct { bool gpsFix=false,gpsOk=false,tcaOk=false,rtcSyncedFromGps=false;int gpsSats=0; } gHw;
struct {
  template<class... A> void printf(const char*,A...) {}
  void println(const char* = "") {}
} Serial;
void *sNmeaQ=(void*)1;
std::vector<std::string> sentences;
int xQueueSend(void*,const void *p,int) { sentences.emplace_back((const char*)p);return pdTRUE; }
void xQueueReset(void*) {}

struct FakeWire {
  enum Fault { None, WriteFail, LengthFail, BodyFail, InvalidLength } fault=None;
  std::deque<uint8_t> fifo,rx;
  std::vector<uint8_t> command;
  unsigned writes=0,reads=0,maxBody=0;
  uint16_t reg=0;
  uint8_t address=0,expanderReg=0,output=0xff,config=0xff;
  uint32_t resetStarted=0,resetDuration=0;
  uint32_t readyForCommand=0;
  uint32_t count=0;
  uint32_t getClock() { return 100000; }
  void beginTransmission(uint8_t target) { assert(locked && (target==0x50 || target==0x20));address=target;command.clear(); }
  void write(uint8_t byte) { command.push_back(byte); }
  void write(const uint8_t *bytes,size_t n) { command.insert(command.end(),bytes,bytes+n); }
  uint8_t endTransmission(bool = true) {
    if(address==0x20) {
      assert(locked && (command.size()==1 || command.size()==2));
      expanderReg=command[0];assert(expanderReg==1 || expanderReg==3);
      if(command.size()==2) {
        if(expanderReg==1) output=command[1];
        else {
          if((config&0x80) && !(command[1]&0x80)) { assert(!(output&0x80));resetStarted=hostMs; }
          if(!(config&0x80) && (command[1]&0x80)) resetDuration=hostMs-resetStarted;
          config=command[1];
        }
      }
      return 0;
    }
    ++writes;assert(locked && command.size()==8 && hostMs>=readyForCommand);
    assert(command[2]==0x51 && command[3]==0xaa && command[6]==0 && command[7]==0);
    reg=command[0]|command[1]<<8;count=command[4]|command[5]<<8;
    assert(reg==8 || reg==0x2000);
    return fault==WriteFail?2:0;
  }
  size_t requestFrom(uint8_t address,size_t n) {
    if(address==0x20) { assert(locked && n==1);rx={expanderReg==1?output:config};return 1; }
    ++reads;assert(locked && address==0x54 && n==count);rx.clear();
    if((reg==8 && fault==LengthFail) || (reg==0x2000 && (fault==BodyFail || fault==InvalidLength))) return 0;
    if(reg==8) {
      assert(n==4);uint32_t size=fault==InvalidLength?UINT32_MAX:fifo.size();
      for(int i=0;i<4;++i) rx.push_back(size>>(8*i));
    } else {
      assert(n<=128 && n<=fifo.size());maxBody=max(maxBody,(unsigned)n);
      for(size_t i=0;i<n;++i) {rx.push_back(fifo.front());fifo.pop_front();}
      if(fifo.empty()) finished=true;
    }
    readyForCommand=hostMs+10;
    return rx.size();
  }
  int read() { assert(locked && !rx.empty());int v=rx.front();rx.pop_front();return v; }
} Wire;

using esp_err_t=int;
constexpr int ESP_OK=0;
extern "C" int round_i2c_gnss_status(void) { return 0; }
int i2cRead(uint8_t bus,uint16_t address,uint8_t *bytes,size_t size,uint32_t timeout,size_t *got) {
  assert(bus==0 && timeout==500);*got=Wire.requestFrom(address,size);
  for(size_t i=0;i<*got;++i) bytes[i]=Wire.read();
  return *got==size?ESP_OK:0x108;
}

#include "gps_transport_generated.inc"

static void run() { try { gpsTask(nullptr); } catch(Stop&) {} assert(!locked); }
static void reset(FakeWire::Fault fault=FakeWire::None) {
  Wire=FakeWire{};Wire.fault=fault;sentences.clear();hostMs=0;finished=busy=false;
  gHw.tcaOk=false;
  sGpsPolls=0;sGpsTxErrors=0;sGpsLenErrors=0;sGpsDataErrors=0;sGpsReadLength=0;
  sGpsBytes=0;sGpsQueued=0;sGpsDropped=0;
}

int main() {
  reset();gHw.tcaOk=true;Wire.output=0xd5;
  gpsResetModule();assert(Wire.config==0xff && Wire.output==0x55 && Wire.resetDuration>=100 && hostMs==1620 && !locked);
  // Firmware revisions can queue more than 4KiB; backlog size never controls allocation size.
  reset();std::string line="$GNGGA,123456.00,,,,,0,00,99.99,,,,,,*00\r\n",payload;
  for(int i=0;i<230;++i) payload+=line;
  assert(payload.size()>9202);
  Wire.fifo.assign(payload.begin(),payload.end());run();
  assert(sGpsBytes==payload.size() && sentences.size()==230 && Wire.maxBody==128);
  for(const auto &sentence:sentences) assert(sentence==line.substr(0,line.size()-2));
  assert(sGpsTxErrors==0 && sGpsLenErrors==0 && sGpsDataErrors==0);
  reset(FakeWire::WriteFail);run();assert(sGpsTxErrors==1 && Wire.reads==0);
  reset(FakeWire::LengthFail);run();assert(sGpsLenErrors==1 && sGpsBytes==0);
  reset(FakeWire::BodyFail);Wire.fifo.assign(line.begin(),line.end());run();
  assert(sGpsDataErrors==1 && sentences.empty());
  reset(FakeWire::InvalidLength);run();assert(Wire.reads==2 && sGpsDataErrors==1 && sGpsBytes==0);
  reset();busy=true;run();assert(Wire.writes==0 && sGpsBytes==0);
  puts("PASS: actual LC76G transport keeps command/response locked, drains >2KB in bounded reads, preserves split NMEA and reports I2C failures");
}
