#include "ble_obd.h"
#include "hw_sys.h"

#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEClient.h>
#include <string.h>
#include <ctype.h>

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
};

static BLEClient *sClient = nullptr;
static BLERemoteCharacteristic *sRxChar = nullptr;
static BLERemoteCharacteristic *sTxChar = nullptr;

static volatile bool sReqScan = false;
static volatile bool sReqDisconnect = false;
static volatile bool sReqClearDtc = false;
static volatile bool sReqConnect = false;
static char sTargetMac[20] = "";
static char sTargetName[28] = "";

// Response accumulator from BLE Notify callback
static portMUX_TYPE sRxMux = portMUX_INITIALIZER_UNLOCKED;
static char sRxBuf[256];
static volatile int sRxLen = 0;
static volatile bool sRxDone = false;

static void onNotifyCb(BLERemoteCharacteristic *, uint8_t *data, size_t len, bool) {
  portENTER_CRITICAL(&sRxMux);
  for (size_t i = 0; i < len; i++) {
    char c = (char)data[i];
    if (c == '>') {
      sRxDone = true;
    } else if (sRxLen < (int)sizeof(sRxBuf) - 1) {
      sRxBuf[sRxLen++] = c;
      sRxBuf[sRxLen] = '\0';
    }
  }
  portEXIT_CRITICAL(&sRxMux);
}

static bool sendElmCmd(const char *cmd, char *out, size_t outSz, uint32_t timeoutMs = 650) {
  if (!sClient || !sClient->isConnected() || !sTxChar) return false;
  portENTER_CRITICAL(&sRxMux);
  sRxLen = 0;
  sRxBuf[0] = '\0';
  sRxDone = false;
  portEXIT_CRITICAL(&sRxMux);

  String payload = String(cmd) + "\r";
  uint32_t t0 = millis();
  sTxChar->writeValue((uint8_t *)payload.c_str(), payload.length(), false);

  while (!sRxDone && (millis() - t0) < timeoutMs) {
    if (!sClient->isConnected()) return false;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  if (!sRxDone) return false;

  gObd.latencyMs = (int)(millis() - t0);
  portENTER_CRITICAL(&sRxMux);
  strncpy(out, sRxBuf, outSz - 1);
  out[outSz - 1] = '\0';
  portEXIT_CRITICAL(&sRxMux);
  return true;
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

static void parseDtcResponse(const char *resp) {
  char clean[128];
  int cl = 0;
  for (int i = 0; resp[i] && cl < (int)sizeof(clean) - 1; i++) {
    if (isxdigit((unsigned char)resp[i])) clean[cl++] = toupper((unsigned char)resp[i]);
  }
  clean[cl] = '\0';
  const char *pos = strstr(clean, "43");
  if (!pos || strlen(pos) < 6) {
    gObd.dtcCount = 0;
    gObd.dtcCode[0] = '\0';
    return;
  }
  pos += 2;
  uint8_t b1 = 0, b2 = 0;
  if (hexByte(pos, b1) && hexByte(pos + 2, b2) && (b1 != 0 || b2 != 0)) {
    static const char kPfx[4] = {'P', 'C', 'B', 'U'};
    snprintf(gObd.dtcCode, sizeof(gObd.dtcCode), "%c%01X%01X%02X",
             kPfx[(b1 >> 6) & 0x03], (b1 >> 4) & 0x03, b1 & 0x0F, b2);
    gObd.dtcCount = 1;
  } else {
    gObd.dtcCount = 0;
    gObd.dtcCode[0] = '\0';
  }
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
      tmp[n].likelyObd = isObd;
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

  gObd.scanning = false;
  snprintf(gObd.statusText, sizeof(gObd.statusText),
           gBleCount > 0 ? "找到 %d 个设备" : "未发现 OBD 设备", gBleCount);
}

static bool connectToMac(const char *mac, const char *name) {
  if (!mac || !mac[0]) return false;
  gObd.connecting = true;
  snprintf(gObd.statusText, sizeof(gObd.statusText), "连接 %s...", name[0] ? name : "OBD");

  if (sClient) {
    if (sClient->isConnected()) sClient->disconnect();
  } else {
    sClient = BLEDevice::createClient();
  }

  BLEAddress addr(mac);
  if (!sClient->connect(addr)) {
    gObd.connecting = false;
    snprintf(gObd.statusText, sizeof(gObd.statusText), "连接失败");
    return false;
  }

  sRxChar = nullptr;
  sTxChar = nullptr;
  const char *matchedTag = "";
  for (const auto &p : kProfiles) {
    BLERemoteService *svc = sClient->getService(BLEUUID(p.svc));
    if (!svc) continue;
    BLERemoteCharacteristic *rx = svc->getCharacteristic(BLEUUID(p.rxNotify));
    BLERemoteCharacteristic *tx = svc->getCharacteristic(BLEUUID(p.txWrite));
    if (rx && tx) {
      sRxChar = rx;
      sTxChar = tx;
      matchedTag = p.tag;
      break;
    }
  }

  if (!sRxChar || !sTxChar) {
    sClient->disconnect();
    gObd.connecting = false;
    snprintf(gObd.statusText, sizeof(gObd.statusText), "未找到 OBD 服务");
    return false;
  }

  snprintf(gObd.statusText, sizeof(gObd.statusText), "握手 %s...", matchedTag);
  if (sRxChar->canNotify()) sRxChar->registerForNotify(onNotifyCb);

  char resp[128];
  sendElmCmd("ATZ", resp, sizeof(resp), 1200);
  vTaskDelay(pdMS_TO_TICKS(180));
  sendElmCmd("ATE0", resp, sizeof(resp), 500);
  sendElmCmd("ATL0", resp, sizeof(resp), 500);
  sendElmCmd("ATS0", resp, sizeof(resp), 500);
  sendElmCmd("ATH0", resp, sizeof(resp), 500);
  sendElmCmd("ATSP0", resp, sizeof(resp), 800);

  gObd.connected = true;
  gObd.connecting = false;
  strncpy(gObd.activeName, name[0] ? name : "BLE OBD", sizeof(gObd.activeName) - 1);
  snprintf(gObd.statusText, sizeof(gObd.statusText), "已连 %s", gObd.activeName);

  // Persist bound adapter into NVS and disable desk demo mode automatically
  strncpy(gCfg.obdMac, mac, sizeof(gCfg.obdMac) - 1);
  strncpy(gCfg.obdName, gObd.activeName, sizeof(gCfg.obdName) - 1);
  gCfg.demoMode = false;
  cfgSave();
  audioPlay(SFX_OK);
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

static void bleObdTask(void *) {
  BLEDevice::init("RoundOBD");
  gObd.voltageV = 14.1f;
  gObd.coolantC = 88;
  gObd.oilTempC = 92;
  gObd.intakeTempC = 32;
  gObd.hvSocPct = 68;

  uint32_t lastAutoTry = 0;
  uint32_t slowTick = 0;
  int prevGear = 0;

  for (;;) {
    if (sReqDisconnect) {
      sReqDisconnect = false;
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
      connectToMac(sTargetMac, sTargetName);
    }

    // Auto-reconnect in CAR mode when a paired MAC exists
    if (!gObd.connected && !gObd.scanning && gCfg.appMode == 0 &&
        gCfg.autoReconnect && !gCfg.demoMode && gCfg.obdMac[0] != '\0') {
      if (millis() - lastAutoTry > 5000) {
        lastAutoTry = millis();
        connectToMac(gCfg.obdMac, gCfg.obdName);
      }
    }

    if (gObd.connected) {
      if (!sClient || !sClient->isConnected()) {
        gObd.connected = false;
        snprintf(gObd.statusText, sizeof(gObd.statusText), "连接中断");
        vTaskDelay(pdMS_TO_TICKS(500));
        continue;
      }

      char resp[128];
      uint8_t b[4];

      if (sReqClearDtc) {
        sReqClearDtc = false;
        sendElmCmd("04", resp, sizeof(resp), 900);
        gObd.dtcCount = 0;
        gObd.dtcCode[0] = '\0';
        audioPlay(SFX_OK);
      }

      // Fast loop: RPM (010C1) + Speed (010D1)
      if (sendElmCmd("010C1", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x0C, b, 2) == 2) {
        gObd.rpm = ((b[0] * 256.0f) + b[1]) * 0.25f;
        gObd.evActive = (gCfg.driveMode == 2 && gObd.rpm < 150.0f);
      }
      if (sendElmCmd("010D1", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x0D, b, 1) == 1) {
        gObd.speedKmh = (float)b[0];
      }

      int newGear = estimateGear(gObd.rpm, gObd.speedKmh);
      if (gCfg.driveMode != 2 && newGear > 0 && prevGear > 0 && newGear != prevGear) {
        if (newGear > prevGear) audioPlay(gObd.rpm > 4500 ? SFX_SHIFT_PERFECT : SFX_SHIFT_UP);
        else audioPlay(SFX_SHIFT_DOWN);
      }
      prevGear = newGear;
      gObd.gear = newGear;

      // Slow PIDs interleaved every ~10 cycles so RPM/Speed stay snappy
      switch (slowTick++ % 16) {
        case 0:
          if (sendElmCmd("01051", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x05, b, 1) == 1)
            gObd.coolantC = (int)b[0] - 40;
          break;
        case 3:
          if (sendElmCmd("01111", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x11, b, 1) == 1)
            gObd.throttlePct = (b[0] * 100) / 255;
          break;
        case 6:
          if (sendElmCmd("01041", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x04, b, 1) == 1)
            gObd.loadPct = (b[0] * 100) / 255;
          break;
        case 9:
          if (sendElmCmd("010B1", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x0B, b, 1) == 1)
            gObd.mapKpa = b[0];
          break;
        case 11:
          if (sendElmCmd("010F1", resp, sizeof(resp), 300) && parsePidBytes(resp, 0x0F, b, 1) == 1)
            gObd.intakeTempC = (int)b[0] - 40;
          break;
        case 13:
          if (sendElmCmd("ATRV", resp, sizeof(resp), 300)) {
            float v = atof(resp);
            if (v > 6.0f && v < 20.0f) gObd.voltageV = v;
          }
          break;
        case 15:
          if (sendElmCmd("03", resp, sizeof(resp), 500)) parseDtcResponse(resp);
          break;
      }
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
  strncpy(sTargetMac, gBleList[idx].mac, sizeof(sTargetMac) - 1);
  strncpy(sTargetName, gBleList[idx].name, sizeof(sTargetName) - 1);
  sReqConnect = true;
}

void bleObdDisconnect() {
  sReqDisconnect = true;
}

void bleObdRequestClearDtc() {
  sReqClearDtc = true;
}
