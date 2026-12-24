#pragma once

#include <Arduino.h>
#include <stdint.h>

// Persisted system & user configuration (stored in NVS "roundobd")
struct SysConfig {
  uint8_t appMode;        // 0 = CAR, 1 = HIKE
  uint8_t carSkin;        // 0 = LEICA, 1 = BRAUN, 2 = MONO
  uint8_t hikeTheme;      // 0 = PAPER (MUJI Daylight), 1 = NIGHT (Warm Camp)
  uint8_t carClockFace;   // 0 = BOLD, 1 = BRAUN, 2 = VIGNELLI
  uint8_t hikeClockFace;  // 0 = MUJI_PARK, 1 = NITORI_CAL, 2 = IKEA_SUNDIAL
  uint8_t rpmScaleIdx;    // 0 = 8000, 1 = 7000, 2 = 6000
  uint8_t driveMode;      // 0 = AT, 1 = MT, 2 = HEV
  uint8_t brightIdx;      // 0 = 100%, 1 = 75%, 2 = 45%, 3 = 20%
  uint8_t rotation;       // 0 = 0deg, 1 = 90deg, 2 = 180deg, 3 = 270deg
  uint8_t sleepTimeout;   // 0 = Never, 1 = 30s, 2 = 2min, 3 = 5min
  uint8_t ignOffAction;   // 0 = Ignore, 1 = Sleep 15s, 2 = PowerOff 15s
  uint8_t volume;         // 0 = Mute, 1 = Low, 2 = Med, 3 = High
  uint8_t tempWarnIdx;    // 0 = 105C, 1 = 100C, 2 = 110C, 3 = Off
  uint8_t speedWarnIdx;   // 0 = 120, 1 = 100, 2 = 140, 3 = Off
  uint8_t shiftWarnIdx;   // 0 = Auto, 1 = 5500, 2 = 6000, 3 = 6500, 4 = 7000
  int8_t  tzOffset;       // -12..+14, default +8 (Beijing)
  bool    autoReconnect;
  bool    hudMirror;
  bool    hikeGpxLog;
  bool    hikeOffAlert;
  bool    demoMode;       // Built-in desk simulator when no car OBD connected
  float   imuZeroX;
  float   imuZeroY;
  float   imuZeroZ;
  float   pb100;
  char    obdMac[20];
  char    obdName[24];
  uint8_t obdAddressType;
};

// Live telemetry from onboard sensors & power management
struct HwStatus {
  bool pmuOk;
  bool rtcOk;
  bool imuOk;
  bool touchOk;
  bool audioOk;
  bool gpsOk;
  bool sdOk;
  bool tcaOk;

  // Power (AXP2101)
  int   batPct;
  int   batMv;
  bool  batPresent;
  bool  charging;
  bool  usbPresent;
  float pmuTempC;

  // SD Card
  uint32_t sdTotalMB;
  uint32_t sdUsedMB;
  uint32_t gpxPointsSaved;

  // IMU (QMI8658)
  float latG;
  float longG;
  float peakG;
  uint32_t steps;

  // GNSS (LC76G)
  bool   gpsFix;
  int    gpsSats;
  double lat;
  double lon;
  float  altM;
  float  gpsSpeedKmh;
  float  gpsCourseDeg;
  bool   rtcSyncedFromGps;
  uint32_t gpsFixMs;
};

struct BreadcrumbPt {
  float x;    // local meters East from origin
  float y;    // local meters North from origin
  float alt;  // meters
  bool  mark; // user waypoint
  char  tag[10];
};

static constexpr int MAX_CRUMBS = 512;

enum SfxId : uint8_t {
  SFX_TAP = 0,
  SFX_OK,
  SFX_BACK,
  SFX_SHIFT_UP,
  SFX_SHIFT_PERFECT,
  SFX_SHIFT_EARLY,
  SFX_SHIFT_LATE,
  SFX_SHIFT_DOWN,
  SFX_F1_LIGHT,
  SFX_F1_GO,
  SFX_FINISH,
  SFX_WARN,
  SFX_SOS_DOT,
  SFX_SOS_DASH,
  SFX_COUNT
};

extern SysConfig gCfg;
extern HwStatus  gHw;
extern BreadcrumbPt gCrumbs[MAX_CRUMBS];
extern int gCrumbCount;
extern double gOriginLat;
extern double gOriginLon;
extern bool gOriginSet;

// UI Color Theme (defined in header so Arduino .ino auto-prototypes see it)
struct Theme {
  bool isLight;
  uint16_t bg, surface, surfaceHi, rim, hairline;
  uint16_t tickDim, tickMid, tickMajor;
  uint16_t muted, subText, bone;
  uint16_t signal, signalDim;
  uint16_t danger, dangerDim;
  uint16_t amber, go;
  uint16_t contour, hillFar, hillMid, earthBand, btnText;
};

// Shared I2C bus lock (protects Wire across UI loop & background GPS task)
bool i2cLock(uint32_t timeoutMs = 40);
void i2cUnlock();

// NVS Config
void cfgLoad();
void cfgSave();
void cfgResetDefaults();

// Hardware lifecycle
void hwEarlyPowerInit();   // Call BEFORE gfx->begin() (enables BLDO1 3.3V AMOLED rail)
void hwInitPeripherals();  // Call AFTER gfx->begin()
void hwPoll(float dt, bool uiBusy = false);     // Call from main loop (~50 Hz)

// Power & Buttons
bool hwPwrShortPressed(bool uiBusy = false);
void hwPowerOff();
void hwRestart();
uint8_t hwBrightnessValue();

// IMU calibration
void hwCalibrateImuZero();
void hwResetPeakG();

// RTC time helpers (local time with gCfg.tzOffset)
void hwGetLocalTime(int &year, int &mon, int &day, int &wday, int &hour, int &min, int &sec, int *millisecond = nullptr);
void hwAdjustClockMinutes(int deltaMin);

// Hiking breadcrumb & GPX logging
void hwDropWaypoint(const char *label = nullptr);
void hwClearTrack();

// Audio (ES8311 + NS4150B PCM synth on Core 0)
void audioBegin();
void audioPlay(SfxId id);
void audioApplyVolume();
void audioStop();
void audioPrintStatus();
void gpsPrintStatus();
void gpsRecordStatus(bool usb = false);
void gpsSetTrace(bool enabled);
void gpsRequestReset();
