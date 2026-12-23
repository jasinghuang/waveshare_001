#pragma once
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include "Arduino.h"
class String : public std::string {
public:
  using std::string::string;
  String(const std::string &s):std::string(s) {}
  void toUpperCase() { std::transform(begin(),end(),begin(),[](unsigned char c){return std::toupper(c);}); }
  int indexOf(const char *s) const { auto n=find(s); return n==npos?-1:int(n); }
};
struct FakeSerial { template<class... T> void printf(const char *,T...) {} void println(const char*) {} };
inline FakeSerial Serial;
using portMUX_TYPE=int;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) ((void)0)
#define portEXIT_CRITICAL(x) ((void)0)
#define pdMS_TO_TICKS(x) (x)
inline void vTaskDelay(unsigned ms) { hostMs+=ms; }
inline void xTaskCreatePinnedToCore(void (*)(void*),const char*,int,void*,int,void*,int) {}
constexpr int BLE_GAP_EVENT_CONNECT=1, BLE_GAP_EVENT_DISCONNECT=2;
struct ble_gap_event { int type; struct { int status; } connect; struct { int reason; } disconnect; };
class BLERemoteCharacteristic;
using Notify=void (*)(BLERemoteCharacteristic*,uint8_t*,size_t,bool);
namespace fake {
inline bool link=true, service=true, notify=true, noResponse=false, writeOK=true, reply=true;
inline bool subscribedNotifications=false, lastWriteResponse=false;
inline int addressType=-1, writes=0;
inline std::string reject;
inline Notify callback=nullptr;
}
struct BLEUUID { std::string value; BLEUUID(const char *s):value(s) {} };
struct BLEAddress {
  std::string value;
  BLEAddress(const char *s):value(s) {}
  String toString() const { return value; }
};
class BLERemoteCharacteristic {
  bool rx;
public:
  BLERemoteCharacteristic(bool receive):rx(receive) {}
  bool canNotify() { return rx && fake::notify; }
  bool canIndicate() { return rx && !fake::notify; }
  bool canWrite() { return !rx; }
  bool canWriteNoResponse() { return !rx && fake::noResponse; }
  void registerForNotify(Notify cb,bool notifications=true) { fake::callback=cb; fake::subscribedNotifications=notifications; }
  bool writeValue(uint8_t *bytes,size_t len,bool response) {
    ++fake::writes; fake::lastWriteResponse=response;
    if (!fake::writeOK) return false;
    if (fake::reply && fake::callback) {
      std::string cmd((char*)bytes,len-1);
      std::string result=cmd==fake::reject?"?":cmd=="ATZ"?"ELM327 v2.3":"OK";
      result+="\r>";
      fake::callback(this,(uint8_t*)result.data(),result.size(),true);
    }
    return true;
  }
};
class BLERemoteService {
public:
  BLERemoteCharacteristic rx{true},tx{false};
  BLERemoteCharacteristic *getCharacteristic(BLEUUID uuid) {
    return uuid.value.find("2af0")!=std::string::npos?&rx:&tx;
  }
};
class BLEClient {
  bool connected=false;
  BLERemoteService service;
public:
  bool isConnected() { return connected; }
  uint16_t getConnId() { return connected?1:65535; }
  int getRssi() { return -42; }
  bool connect(BLEAddress,uint8_t type,uint32_t=0) { fake::addressType=type; return connected=fake::link; }
  int disconnect() { connected=false; return 0; }
  BLERemoteService *getService(BLEUUID uuid) { return fake::service && uuid.value.find("18f0")!=std::string::npos?&service:nullptr; }
};
class BLEAdvertisedDevice {
public:
  bool haveName() { return true; }
  String getName() { return "IOS-VLINK"; }
  BLEAddress getAddress() { return BLEAddress("c0:11:22:33:44:55"); }
  uint8_t getAddressType() { return 1; }
  bool haveServiceUUID() { return false; }
  bool isAdvertisingService(BLEUUID) { return false; }
  int getRSSI() { return -42; }
};
class BLEScanResults {
public:
  int getCount() { return 1; }
  BLEAdvertisedDevice getDevice(int) { return {}; }
};
class BLEScan {
  BLEScanResults results;
public:
  void setActiveScan(bool) {} void setInterval(int) {} void setWindow(int) {} void clearResults() {}
  BLEScanResults *start(int,bool) { return &results; }
};
class BLEDevice {
public:
  static void init(const char*) {}
  static BLEScan *getScan() { static BLEScan scan; return &scan; }
  static BLEClient *createClient() { static BLEClient client; return &client; }
  static void setCustomGapHandler(int (*)(ble_gap_event*,void*)) {}
};
