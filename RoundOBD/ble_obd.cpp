#include "ble_obd.h"
#include "hw_sys.h"
#include "diagnostic_log.h"

#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEClient.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

ObdData gObd = {};
BleScanItem gBleList[MAX_BLE_SCAN];
int gBleCount = 0;

struct GattProfile {
  const char *svc;
  const char *rxNotify;
  const char *txWrite;
  const char *tag;
};

// Vgate iCar Pro 2S (0x18F0) first, followed by universal BLE ELM327 adapters
static const GattProfile kProfiles[] = {
  { "000018f0-0000-1000-8000-00805f9b34fb", "00002af0-0000-1000-8000-00805f9b34fb", "00002af1-0000-1000-8000-00805f9b34fb", "0x18F0" },
  { "0000fff0-0000-1000-8000-00805f9b34fb", "0000fff1-0000-1000-8000-00805f9b34fb", "0000fff2-0000-1000-8000-00805f9b34fb", "0xFFF0" },
  { "0000ffe0-0000-1000-8000-00805f9b34fb", "0000ffe1-0000-1000-8000-00805f9b34fb", "0000ffe1-0000-1000-8000-00805f9b34fb", "0xFFE0" },
  { "6e400001-b5a3-f393-e0a9-e50e24dcca9e", "6e400003-b5a3-f393-e0a9-e50e24dcca9e", "6e400002-b5a3-f393-e0a9-e50e24dcca9e", "NUS"    },
  { "e7810a71-73ae-499d-8c15-faa9aef0c3f2", "bef8d6c9-9c21-4c9e-b632-bd58c1009f9f", "bef8d6c9-9c21-4c9e-b632-bd58c1009f9f", "VLINK" },
};

static BLEClient *sClient = nullptr;
static BLERemoteCharacteristic *sRxChar = nullptr;
static BLERemoteCharacteristic *sTxChar = nullptr;
static bool sWriteResponse = false;
static bool sAutoConnectAllowed = true;

static volatile bool sReqScan = false;
static volatile bool sReqDisconnect = false;
static volatile bool sReqClearDtc = false;
static volatile bool sReqConnect = false;
static char sTargetMac[20] = "";
static char sTargetName[28] = "";
static uint8_t sTargetAddressType = 0;

static int onGapEvent(ble_gap_event *event, void *) {
  if (event->type == BLE_GAP_EVENT_CONNECT)
    diagnosticPrintf("[BLE] LINK status=%d\n", event->connect.status);
  else if (event->type == BLE_GAP_EVENT_DISCONNECT)
    diagnosticPrintf("[BLE] DISCONNECT reason=%d\n", event->disconnect.reason);
  return 0;
}

// Response accumulator from BLE Notify callback
static portMUX_TYPE sRxMux = portMUX_INITIALIZER_UNLOCKED;
static char sRxBuf[256];
static volatile int sRxLen = 0;
static volatile bool sRxDone = false;
static bool sRxOverflow = false;
static int sDtcProtocol = 0;

static void onNotifyCb(BLERemoteCharacteristic *, uint8_t *data, size_t len, bool) {
  portENTER_CRITICAL(&sRxMux);
  for (size_t i = 0; i < len; i++) {
    char c = (char)data[i];
    if (c == '>') {
      sRxDone = true;
    } else if (sRxLen < (int)sizeof(sRxBuf) - 1) {
      sRxBuf[sRxLen++] = c;
      sRxBuf[sRxLen] = '\0';
    } else sRxOverflow = true;
  }
  portEXIT_CRITICAL(&sRxMux);
}

static bool sendElmCmd(const char *cmd, char *out, size_t outSz, uint32_t timeoutMs = 650) {
  if (!sClient || !sClient->isConnected() || !sTxChar) return false;
  portENTER_CRITICAL(&sRxMux);
  sRxLen = 0;
  sRxBuf[0] = '\0';
  sRxDone = false;
  sRxOverflow = false;
  portEXIT_CRITICAL(&sRxMux);

  diagnosticLog("ELM_TX", "%s", cmd);
  String payload = String(cmd) + "\r";
  uint32_t t0 = millis();
  if (!sTxChar->writeValue((uint8_t *)payload.c_str(), payload.length(), sWriteResponse)) {
    diagnosticPrintf("[BLE] WRITE failed cmd=%s response=%d\n", cmd, sWriteResponse);
    return false;
  }

  while (!sRxDone && (millis() - t0) < timeoutMs) {
    if (!sClient->isConnected()) { diagnosticLog("ELM_FAIL", "cmd=%s disconnected elapsed_ms=%lu",cmd,(unsigned long)(millis()-t0));return false; }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  if (!sRxDone) {
    portENTER_CRITICAL(&sRxMux);
    strncpy(out,sRxBuf,outSz-1);out[outSz-1]='\0';
    portEXIT_CRITICAL(&sRxMux);
    diagnosticLog("ELM_FAIL", "cmd=%s timeout_ms=%lu partial=%s",cmd,(unsigned long)(millis()-t0),out);
    return false;
  }

  gObd.latencyMs = (int)(millis() - t0);
  portENTER_CRITICAL(&sRxMux);
  bool complete = !sRxOverflow && sRxLen < (int)outSz;
  strncpy(out, sRxBuf, outSz - 1);
  out[outSz - 1] = '\0';
  portEXIT_CRITICAL(&sRxMux);
  diagnosticLog("ELM_RX", "cmd=%s complete=%d elapsed_ms=%d raw=%s",cmd,complete,gObd.latencyMs,out);
  return complete;
}

static bool hexByte(const char *p, uint8_t &val) {
  auto h = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    return -1;
  };
  int hi = h(p[0]), lo = h(p[1]);
  if (hi < 0 || lo < 0) return false;
  val = (uint8_t)((hi << 4) | lo);
  return true;
}

// Extract clean hex bytes from an ELM327 response matching header "41 XX ..."
static int parsePidBytes(const char *resp, uint8_t expectedPid, uint8_t *bytes, int maxBytes) {
  char clean[128];
  int cl = 0;
  for (int i = 0; resp[i] && cl < (int)sizeof(clean) - 1; i++) {
    if (isxdigit((unsigned char)resp[i])) clean[cl++] = toupper((unsigned char)resp[i]);
  }
  clean[cl] = '\0';

  char needle[5];
  snprintf(needle, sizeof(needle), "41%02X", expectedPid);
  const char *pos = strstr(clean, needle);
  if (!pos) return 0;
  pos += 4;
  int n = 0;
  while (n < maxBytes && pos[0] && pos[1]) {
    if (!hexByte(pos, bytes[n])) break;
    n++;
    pos += 2;
  }
  return n;
}

static bool parseDtcResponse(const char *resp, bool canProtocol = true) {
  uint8_t message[128];
  uint16_t codes[64];
  int size=0, count=0, expected=0, sequence=-1, responses=0;
  bool valid=true;
  auto consume=[&]() {
    if(!size) return;
    if(message[0]!=0x43) { size=0;return; }
    int start=canProtocol?2:1;
    int pairs=canProtocol && size>=2?message[1]:(size-1)/2;
    if(size<start || start+2*pairs>size || (!canProtocol && (size-1)%2)) valid=false;
    else {
      // CAN adds a count byte; each ECU owns a separate response and padding is not a DTC.
      for(int i=start+2*pairs;i<size;++i) if(message[i]) valid=false;
      for(int i=start;i<start+2*pairs;i+=2) {
        uint16_t code=(uint16_t(message[i])<<8)|message[i+1];
        if(!code) continue;
        bool duplicate=false;
        for(int j=0;j<count;++j) if(codes[j]==code) duplicate=true;
        if(!duplicate && count<64) codes[count++]=code;
      }
      ++responses;
    }
    size=0;
  };
  for(const char *p=resp;*p;) {
    char line[256];int n=0;bool overflow=false;
    while(*p && *p!='\r' && *p!='\n' && *p!='>') {
      if(!isspace((unsigned char)*p)) {
        if(n<255) line[n++]=*p;else overflow=true;
      }
      ++p;
    }
    if(*p) ++p;
    line[n]='\0';if(!n) continue;
    if(overflow) return false;
    bool hex=true;
    for(int i=0;i<n;++i) if(!isxdigit((unsigned char)line[i]) && !(i==1 && line[i]==':')) hex=false;
    if(!hex) { if(sequence>=0) return false;continue; }
    if(n==3 && line[1]!=':') {
      if(sequence>=0) return false;
      consume();expected=(int)strtol(line,nullptr,16);continue;
    }
    int offset=0;
    if(n>1 && line[1]==':') {
      int index=line[0]<='9'?line[0]-'0':toupper(line[0])-'A'+10;
      if(sequence<0) { if(index!=0 || expected<=0 || expected>128) return false;sequence=0; }
      if(index!=(sequence++ & 15)) return false;
      offset=2;
    } else {
      if(sequence>=0) return false;
      consume();expected=0;
    }
    if((n-offset)%2) return false;
    for(int i=offset;i<n;i+=2) {
      if(size==128 || !hexByte(line+i,message[size])) return false;
      ++size;
    }
    if(sequence>=0) {
      if(size>expected) return false;
      if(size==expected) { consume();sequence=-1;expected=0; }
    } else consume();
  }
  if(sequence>=0 || !valid || !responses) return false;
  gObd.dtcCount=count;gObd.dtcCode[0]='\0';
  if(count) {
    uint8_t b1=codes[0]>>8,b2=codes[0];
    snprintf(gObd.dtcCode,sizeof(gObd.dtcCode),"%c%01X%01X%02X",
             "PCBU"[b1>>6],(b1>>4)&3,b1&15,b2);
  }
  return true;
}

static bool nameLooksLikeObd(const String &name) {
  String u = name;
  u.toUpperCase();
  return u.indexOf("VLINK") >= 0 || u.indexOf("V-LINK") >= 0 ||
         u.indexOf("VGATE") >= 0 || u.indexOf("ICAR") >= 0 ||
         u.indexOf("OBD") >= 0   || u.indexOf("ELM") >= 0 ||
         u.indexOf("VEEPEAK") >= 0 || u.indexOf("CARISTA") >= 0;
}

static void runBleScan() {
  gObd.scanning = true;
  snprintf(gObd.statusText, sizeof(gObd.statusText), "扫描 BLE OBD...");
  BLEScan *scan = BLEDevice::getScan();
  scan->setActiveScan(true);
  scan->setInterval(100);
  scan->setWindow(80);
  BLEScanResults *res = scan->start(3, false);

  BleScanItem tmp[16];
  int n = 0;
  if (res) {
    int count = res->getCount();
    for (int i = 0; i < count && n < 16; i++) {
      BLEAdvertisedDevice dev = res->getDevice(i);
      String nm = dev.haveName() ? dev.getName().c_str() : "";
      bool isObd = nameLooksLikeObd(nm);
      if (dev.haveServiceUUID()) {
        for (const auto &p : kProfiles) {
          if (dev.isAdvertisingService(BLEUUID(p.svc))) { isObd = true; break; }
        }
      }
      if (!isObd && nm.length() == 0) continue;
      if (nm.length() == 0) nm = "OBD BLE";
      strncpy(tmp[n].name, nm.c_str(), sizeof(tmp[n].name) - 1);
      tmp[n].name[sizeof(tmp[n].name) - 1] = '\0';
      strncpy(tmp[n].mac, dev.getAddress().toString().c_str(), sizeof(tmp[n].mac) - 1);
      tmp[n].mac[sizeof(tmp[n].mac) - 1] = '\0';
      tmp[n].rssi = dev.getRSSI();
      tmp[n].addressType = dev.getAddressType();
      tmp[n].likelyObd = isObd;
      diagnosticPrintf("[BLE] SCAN name=%s mac=%s type=%u rssi=%d\n",
                    tmp[n].name, tmp[n].mac, tmp[n].addressType, tmp[n].rssi);
      n++;
    }
  }
  scan->clearResults();

  // Sort: likely OBD adapters first, then strongest RSSI
  for (int i = 0; i < n; i++) {
    for (int j = i + 1; j < n; j++) {
      bool swap = false;
      if (tmp[j].likelyObd != tmp[i].likelyObd) swap = tmp[j].likelyObd;
      else if (tmp[j].rssi > tmp[i].rssi) swap = true;
      if (swap) { BleScanItem t = tmp[i]; tmp[i] = tmp[j]; tmp[j] = t; }
    }
  }

  gBleCount = (n > MAX_BLE_SCAN) ? MAX_BLE_SCAN : n;
  for (int i = 0; i < gBleCount; i++) gBleList[i] = tmp[i];

  // A connected peripheral may stop advertising; keep its existing green row.
  if(gObd.connected && sClient && sClient->isConnected()) {
    BleScanItem active={};
    strncpy(active.name,gObd.activeName,sizeof(active.name)-1);
    strncpy(active.mac,gCfg.obdMac,sizeof(active.mac)-1);
    active.addressType=gCfg.obdAddressType;active.rssi=sClient->getRssi();active.likelyObd=true;
    int old=-1;
    for(int i=0;i<gBleCount;++i) if(!strcmp(gBleList[i].mac,active.mac)) old=i;
    if(old<0) {old=min(gBleCount,MAX_BLE_SCAN-1);gBleCount=min(gBleCount+1,MAX_BLE_SCAN);}
    for(int i=old;i>0;--i) gBleList[i]=gBleList[i-1];
    gBleList[0]=active;
  }

  gObd.scanning = false;
  if(gObd.connected) snprintf(gObd.statusText,sizeof(gObd.statusText),"已连 %s",gObd.activeName);
  else snprintf(gObd.statusText, sizeof(gObd.statusText),
                gBleCount > 0 ? "找到 %d 个设备" : "未发现 OBD 设备", gBleCount);
  diagnosticPrintf("[BLE] SCAN_END listed=%d total=%d\n",gBleCount,n);
}

static bool connectToMac(const char *mac, const char *name, uint8_t addressType) {
  if (!mac || !mac[0]) return false;
  gObd.connected = false;
  gObd.connecting = true;
  snprintf(gObd.statusText, sizeof(gObd.statusText), "连接 %s...", name[0] ? name : "OBD");

  if (sClient) {
    if (sClient->isConnected()) {
      sClient->disconnect();
      uint32_t started = millis();
      // NimBLE releases the connection asynchronously; reconnecting early returns busy.
      while (sClient->isConnected() && millis() - started < 2000)
        vTaskDelay(pdMS_TO_TICKS(10));
    }
  } else {
    sClient = BLEDevice::createClient();
  }

  BLEAddress addr(mac);
  diagnosticPrintf("[BLE] CONNECT name=%s mac=%s type=%u\n", name, mac, addressType);
  // The address string alone loses the public/random type reported by scanning.
  uint32_t startedMs=millis();
  if (!sClient->connect(addr, addressType, 12000)) {
    diagnosticPrintf("[BLE] CONNECT_FAIL elapsed=%lums handle=%u connected=%d\n",
                  (unsigned long)(millis()-startedMs),sClient->getConnId(),sClient->isConnected());
    gObd.connecting = false;
    snprintf(gObd.statusText, sizeof(gObd.statusText), "蓝牙连接失败");
    return false;
  }

  sRxChar = nullptr;
  sTxChar = nullptr;
  const char *matchedTag = "";
  diagnosticPrintf("[BLE] CONNECT_OK elapsed=%lums handle=%u\n",(unsigned long)(millis()-startedMs),sClient->getConnId());
  for (const auto &p : kProfiles) {
    diagnosticPrintf("[BLE] DISCOVER profile=%s\n",p.tag);
    BLERemoteService *svc = sClient->getService(BLEUUID(p.svc));
    if (!svc) continue;
    BLERemoteCharacteristic *rx = svc->getCharacteristic(BLEUUID(p.rxNotify));
    BLERemoteCharacteristic *tx = svc->getCharacteristic(BLEUUID(p.txWrite));
    if (rx && tx && (rx->canNotify() || rx->canIndicate()) &&
        (tx->canWrite() || tx->canWriteNoResponse())) {
      sRxChar = rx;
      sTxChar = tx;
      matchedTag = p.tag;
      sWriteResponse = !tx->canWriteNoResponse();
      break;
    }
  }

  if (!sRxChar || !sTxChar) {
    diagnosticPrintln("[BLE] GATT_FAIL no supported serial characteristics");
    sClient->disconnect();
    gObd.connecting = false;
    snprintf(gObd.statusText, sizeof(gObd.statusText), "未找到 OBD 服务");
    return false;
  }

  snprintf(gObd.statusText, sizeof(gObd.statusText), "握手 %s...", matchedTag);
  diagnosticPrintf("[BLE] GATT profile=%s notify=%d indicate=%d write_response=%d\n",
                matchedTag, sRxChar->canNotify(), sRxChar->canIndicate(), sWriteResponse);
  sRxChar->registerForNotify(onNotifyCb, sRxChar->canNotify());

  char resp[128];
  const char *commands[] = {"ATZ", "ATE0", "ATL0", "ATS0", "ATH0", "ATSP0"};
  for (int i = 0; i < 6; ++i) {
    bool received = sendElmCmd(commands[i], resp, sizeof(resp), i == 0 ? 2500 : 1000);
    // ATZ identifies the adapter; subsequent setup commands must acknowledge OK.
    bool accepted = received && (i == 0 ? resp[0] != '\0' && !strchr(resp, '?') : strstr(resp, "OK") != nullptr);
    diagnosticPrintf("[BLE] ELM cmd=%s received=%d accepted=%d\n", commands[i], received, accepted);
    if (!accepted) {
      sClient->disconnect();
      gObd.connected = gObd.connecting = false;
      snprintf(gObd.statusText, sizeof(gObd.statusText), received ? "OBD 初始化失败" : "OBD 握手超时");
      return false;
    }
    if (i == 0) vTaskDelay(pdMS_TO_TICKS(200));
  }

  memset(gObd.rowUpdatedMs, 0, sizeof(gObd.rowUpdatedMs));
  sDtcProtocol=0;
  gObd.speedMs = gObd.rpmMs = 0;
  gObd.connected = true;
  gObd.connecting = false;
  strncpy(gObd.activeName, name[0] ? name : "BLE OBD", sizeof(gObd.activeName) - 1);
  snprintf(gObd.statusText, sizeof(gObd.statusText), "已连 %s", gObd.activeName);

  // Persist bound adapter into NVS and disable desk demo mode automatically
  strncpy(gCfg.obdMac, mac, sizeof(gCfg.obdMac) - 1);
  strncpy(gCfg.obdName, gObd.activeName, sizeof(gCfg.obdName) - 1);
  gCfg.obdAddressType = addressType;
  gCfg.demoMode = false;
  cfgSave();
  audioPlay(SFX_OK);
  diagnosticPrintln("[BLE] READY ELM initialized");
  return true;
}

static int estimateGear(float rpm, float spd) {
  if (spd < 3.0f || rpm < 950.0f) return 0;
  float ratio = rpm / spd;
  if (ratio > 105.0f) return 1;
  if (ratio > 64.0f)  return 2;
  if (ratio > 44.0f)  return 3;
  if (ratio > 33.0f)  return 4;
  if (ratio > 25.0f)  return 5;
  return 6;
}

static void recordObdTelemetry(uint32_t now) {
  if (!diagnosticEnabled()) return;
  static uint32_t last=0;
  if (now-last<500) return;
  last=now;
  uint16_t valid=0;
  for (int i=0;i<16;++i)
    if (gObd.connected && gObd.rowUpdatedMs[i] && now-gObd.rowUpdatedMs[i]<(i==4||i==5?2000U:30000U)) valid|=1U<<i;
  diagnosticLog("OBD", "connected=%d connecting=%d scanning=%d name=%s status=%s valid_mask=%04x rpm=%.1f speed_kmh=%.1f gear_est=%d coolant_c=%d oil_c=%d intake_c=%d voltage_v=%.2f throttle_pct=%d load_pct=%d map_kpa=%d maf_gs=%.2f timing_deg=%.1f stft=%.1f ltft=%.1f lambda=%.3f fuel_lh=%.2f latency_ms=%d dtc_count=%d dtc=%s",
    gObd.connected,gObd.connecting,gObd.scanning,gObd.activeName,gObd.statusText,valid,
    gObd.rpm,gObd.speedKmh,gObd.gear,gObd.coolantC,gObd.oilTempC,gObd.intakeTempC,gObd.voltageV,
    gObd.throttlePct,gObd.loadPct,gObd.mapKpa,gObd.mafGs,gObd.timingDeg,gObd.stft,gObd.ltft,gObd.lambda,
    gObd.fuelRateLh,gObd.latencyMs,gObd.dtcCount,gObd.dtcCode);
  diagnosticLog("OBD_AGE", "row_age_ms=[%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld] rpm_age_ms=%ld speed_age_ms=%ld",
    gObd.rowUpdatedMs[0]?(long)(now-gObd.rowUpdatedMs[0]):-1L,gObd.rowUpdatedMs[1]?(long)(now-gObd.rowUpdatedMs[1]):-1L,gObd.rowUpdatedMs[2]?(long)(now-gObd.rowUpdatedMs[2]):-1L,gObd.rowUpdatedMs[3]?(long)(now-gObd.rowUpdatedMs[3]):-1L,
    gObd.rowUpdatedMs[4]?(long)(now-gObd.rowUpdatedMs[4]):-1L,gObd.rowUpdatedMs[5]?(long)(now-gObd.rowUpdatedMs[5]):-1L,gObd.rowUpdatedMs[6]?(long)(now-gObd.rowUpdatedMs[6]):-1L,gObd.rowUpdatedMs[7]?(long)(now-gObd.rowUpdatedMs[7]):-1L,
    gObd.rowUpdatedMs[8]?(long)(now-gObd.rowUpdatedMs[8]):-1L,gObd.rowUpdatedMs[9]?(long)(now-gObd.rowUpdatedMs[9]):-1L,gObd.rowUpdatedMs[10]?(long)(now-gObd.rowUpdatedMs[10]):-1L,gObd.rowUpdatedMs[11]?(long)(now-gObd.rowUpdatedMs[11]):-1L,
    gObd.rowUpdatedMs[12]?(long)(now-gObd.rowUpdatedMs[12]):-1L,gObd.rowUpdatedMs[13]?(long)(now-gObd.rowUpdatedMs[13]):-1L,gObd.rowUpdatedMs[14]?(long)(now-gObd.rowUpdatedMs[14]):-1L,gObd.rowUpdatedMs[15]?(long)(now-gObd.rowUpdatedMs[15]):-1L,
    gObd.rpmMs?(long)(now-gObd.rpmMs):-1L,gObd.speedMs?(long)(now-gObd.speedMs):-1L);
}

static void bleObdTask(void *) {
  BLEDevice::init("RoundOBD");
  BLEDevice::setCustomGapHandler(onGapEvent);
  gObd.voltageV = 14.1f;
  gObd.coolantC = 88;
  gObd.oilTempC = 92;
  gObd.intakeTempC = 32;
  gObd.hvSocPct = 68;

  uint32_t lastAutoTry = 0;
  uint32_t slowTick = 0;
  int prevGear = 0;

  for (;;) {
    recordObdTelemetry(millis());
    if (sReqDisconnect) {
      sReqDisconnect = false;
      diagnosticLog("BLE", "user disconnect requested");
      sAutoConnectAllowed = false;
      if (sClient && sClient->isConnected()) sClient->disconnect();
      gObd.connected = false;
      gObd.connecting = false;
      snprintf(gObd.statusText, sizeof(gObd.statusText), "已断开");
    }

    if (sReqScan) {
      sReqScan = false;
      runBleScan();
    }

    if (sReqConnect) {
      sReqConnect = false;
      sAutoConnectAllowed = true;
      connectToMac(sTargetMac, sTargetName, sTargetAddressType);
      lastAutoTry = millis();
    }

    // Auto-reconnect in CAR mode when a paired MAC exists
    if (!gObd.connected && !gObd.scanning && gCfg.appMode == 0 &&
        sAutoConnectAllowed && gCfg.autoReconnect && !gCfg.demoMode && gCfg.obdMac[0] != '\0') {
      if (millis() - lastAutoTry > 5000) {
        connectToMac(gCfg.obdMac, gCfg.obdName, gCfg.obdAddressType);
        lastAutoTry = millis();
      }
    }

    if (gObd.connected) {
      if (!sClient || !sClient->isConnected()) {
        gObd.connected = false;
        snprintf(gObd.statusText, sizeof(gObd.statusText), "连接中断");
        vTaskDelay(pdMS_TO_TICKS(500));
        continue;
      }

      char resp[256];
      uint8_t b[4];

      if (sReqClearDtc) {
        sReqClearDtc = false;
        if (sendElmCmd("04", resp, sizeof(resp), 900) && strstr(resp, "44")) {
          gObd.dtcCount = 0;
          gObd.dtcCode[0] = '\0';
          gObd.rowUpdatedMs[0] = millis();
          audioPlay(SFX_OK);
        } else audioPlay(SFX_WARN);
      }

      // Fast loop: RPM (010C1) + Speed (010D1)
      if (sendElmCmd("010C1", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x0C, b, 2) == 2) {
        gObd.rpm = ((b[0] * 256.0f) + b[1]) * 0.25f;
        gObd.rpmMs = millis();
        gObd.rowUpdatedMs[4] = gObd.rpmMs;
        gObd.evActive = (gCfg.driveMode == 2 && gObd.rpm < 150.0f);
      }
      if (sendElmCmd("010D1", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x0D, b, 1) == 1) {
        gObd.speedKmh = (float)b[0];
        gObd.speedMs = millis();
        gObd.rowUpdatedMs[5] = gObd.speedMs;
      }

      int newGear = estimateGear(gObd.rpm, gObd.speedKmh);
      if (gCfg.appMode == 0 && gCfg.driveMode != 2 && newGear > 0 && prevGear > 0 && newGear != prevGear) {
        if (newGear > prevGear) audioPlay(gObd.rpm > 4500 ? SFX_SHIFT_PERFECT : SFX_SHIFT_UP);
        else audioPlay(SFX_SHIFT_DOWN);
      }
      prevGear = newGear;
      gObd.gear = newGear;

      // One slow request per fast RPM/speed pair bounds latency, including unsupported PIDs.
      const uint8_t pids[] = {0x05,0x5C,0x00,0x0B,0x10,0x04,0x11,0x0F,0x0E,0x06,0x07,0x44,0x5E,0x00};
      const uint8_t rows[] = {1,2,3,6,7,8,9,10,11,12,13,14,15,0};
      int item = slowTick++ % 14;
      int row = rows[item];
      bool valid = false;
      if (item == 2) {
        if (sendElmCmd("ATRV", resp, sizeof(resp), 300)) {
          float v = atof(resp);
          valid = v > 6 && v < 20;
          if (valid) gObd.voltageV = v;
        }
      } else if (item == 13) {
        if(!sDtcProtocol && sendElmCmd("ATDPN",resp,sizeof(resp),300)) {
          const char *p=resp;while(isspace((unsigned char)*p)) ++p;
          if(toupper((unsigned char)*p)=='A') ++p;
          char *end=nullptr;long protocol=strtol(p,&end,16);
          while(isspace((unsigned char)*end)) ++end;
          if(end!=p && !*end && protocol>=1 && protocol<=9) sDtcProtocol=protocol;
        }
        if(sDtcProtocol && sendElmCmd("03", resp, sizeof(resp), 500)) {
          valid=parseDtcResponse(resp,sDtcProtocol>=6);
          for(char *p=resp;*p;++p) if(*p=='\r'||*p=='\n') *p='|';
          diagnosticPrintf("[OBD DTC] protocol=%d parsed=%d count=%d first=%s raw=%s\n",sDtcProtocol,valid,gObd.dtcCount,gObd.dtcCode,resp);
        }
        if(!valid) gObd.rowUpdatedMs[0]=0;
      } else {
        char cmd[8]; snprintf(cmd, sizeof(cmd), "01%02X1", pids[item]);
        int needed = item == 4 || item == 11 || item == 12 ? 2 : 1;
        if (sendElmCmd(cmd, resp, sizeof(resp), 300) &&
            parsePidBytes(resp, pids[item], b, needed) == needed) {
          valid = true;
          switch (item) {
            case 0: gObd.coolantC = b[0] - 40; break;
            case 1: gObd.oilTempC = b[0] - 40; break;
            case 3: gObd.mapKpa = b[0]; break;
            case 4: gObd.mafGs = (256 * b[0] + b[1]) / 100.0f; break;
            case 5: gObd.loadPct = b[0] * 100 / 255; break;
            case 6: gObd.throttlePct = b[0] * 100 / 255; break;
            case 7: gObd.intakeTempC = b[0] - 40; break;
            case 8: gObd.timingDeg = b[0] / 2.0f - 64; break;
            case 9: gObd.stft = (b[0] - 128) * 100.0f / 128; break;
            case 10: gObd.ltft = (b[0] - 128) * 100.0f / 128; break;
            case 11: gObd.lambda = (256 * b[0] + b[1]) / 32768.0f; break;
            case 12: gObd.fuelRateLh = (256 * b[0] + b[1]) / 20.0f; break;
          }
        }
      }
      if (valid) gObd.rowUpdatedMs[row] = millis();
      vTaskDelay(pdMS_TO_TICKS(15));
    } else {
      vTaskDelay(pdMS_TO_TICKS(120));
    }
  }
}

void bleObdBegin() {
  xTaskCreatePinnedToCore(bleObdTask, "ble_obd", 8192, nullptr, 1, nullptr, 0);
}

void bleObdStartScan() {
  sReqScan = true;
}

void bleObdConnectIndex(int idx) {
  if (idx < 0 || idx >= gBleCount) return;
  if(gObd.connected && !strcmp(gBleList[idx].mac,gCfg.obdMac)) return;
  strncpy(sTargetMac, gBleList[idx].mac, sizeof(sTargetMac) - 1);
  strncpy(sTargetName, gBleList[idx].name, sizeof(sTargetName) - 1);
  sTargetAddressType = gBleList[idx].addressType;
  sReqConnect = true;
}

bool bleObdConnectName(const char *name) {
  if(gObd.scanning || gObd.connecting || sReqScan || sReqConnect) return false;
  for(int i=0;i<gBleCount;++i) if(!strcasecmp(name,gBleList[i].name)) {
    bleObdConnectIndex(i);return true;
  }
  return false;
}

void bleObdDisconnect() {
  sReqDisconnect = true;
}

void bleObdRequestClearDtc() {
  sReqClearDtc = true;
}
