#pragma once

#include <Arduino.h>
#include <stdint.h>

struct BleScanItem {
  char name[28];
  char mac[20];
  int  rssi;
  bool likelyObd;
};

static constexpr int MAX_BLE_SCAN = 6;

struct ObdData {
  bool connected;
  bool scanning;
  bool connecting;
  char statusText[36];
  char activeName[28];
  int  latencyMs;

  // Live SAE J1979 OBD-II telemetry
  float rpm;
  float speedKmh;
  int   gear;        // Derived 1..6 (0 = N)
  int   coolantC;
  int   intakeTempC;
  int   oilTempC;
  int   throttlePct;
  int   loadPct;
  int   mapKpa;
  float voltageV;
  bool  evActive;
  int   hvSocPct;

  // Diagnostic Trouble Code (Mode 03)
  int   dtcCount;
  char  dtcCode[8];
};

extern ObdData gObd;
extern BleScanItem gBleList[MAX_BLE_SCAN];
extern int gBleCount;

void bleObdBegin();
void bleObdStartScan();
void bleObdConnectIndex(int idx);
void bleObdDisconnect();
void bleObdRequestClearDtc();
