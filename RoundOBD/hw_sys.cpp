#include "hw_sys.h"
#include "pin_config.h"

#include <Wire.h>
#include <Preferences.h>
#include <XPowersLib.h>
#include <SensorPCF85063.hpp>
#include <ESP_I2S.h>
#include <SD_MMC.h>
#include <FS.h>
#include <math.h>
#include <time.h>

SysConfig gCfg = {};
HwStatus  gHw  = {};
BreadcrumbPt gCrumbs[MAX_CRUMBS];
int gCrumbCount = 0;
double gOriginLat = 30.9812;
double gOriginLon = 102.9005;
bool gOriginSet = false;

static SemaphoreHandle_t sI2cMux = nullptr;
static XPowersPMU sPmu;
static SensorPCF85063 sRtc;
static I2SClass sI2s;

// Direct minimal QMI8658 I2C driver (avoids SensorLib 0.5.2 deprecated SensorQMI8658 NULL HAL panic)
static bool qmiW(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(I2C_ADDR_QMI8658);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}
static bool qmiR(uint8_t reg, uint8_t *buf, uint8_t len) {
  Wire.beginTransmission(I2C_ADDR_QMI8658);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)I2C_ADDR_QMI8658, len) != len) return false;
  for (uint8_t i = 0; i < len; i++) buf[i] = Wire.read();
  return true;
}
static bool qmiInitDirect() {
  uint8_t who = 0;
  if (!qmiR(0x00, &who, 1) || who != 0x05) return false;
  qmiW(0x02, 0x40); // CTRL1: address auto-increment, little-endian
  qmiW(0x03, 0x15); // CTRL2: Accel +/-4g (8192 LSB/g), 250 Hz
  qmiW(0x06, 0x01); // CTRL5: Accel LPF enabled
  qmiW(0x08, 0x01); // CTRL7: Enable accelerometer
  return true;
}
static bool qmiReadAccelDirect(float &ax, float &ay, float &az) {
  uint8_t raw[6];
  if (!qmiR(0x35, raw, 6)) return false;
  int16_t rx = (int16_t)((raw[1] << 8) | raw[0]);
  int16_t ry = (int16_t)((raw[3] << 8) | raw[2]);
  int16_t rz = (int16_t)((raw[5] << 8) | raw[4]);
  constexpr float kScale = 1.0f / 8192.0f;
  ax = rx * kScale;
  ay = ry * kScale;
  az = rz * kScale;
  return true;
}

static bool sAudioReady = false;
static bool sAudioIdle = false;
static uint32_t sAmpHoldUntil = 0;
static uint32_t sAmpOnAt = 0;
static QueueHandle_t sAudioQ = nullptr;
static File sGpxFile;
static bool sGpxOpen = false;
static uint32_t sLastPmuPoll = 0;
static uint32_t sLastImuPoll = 0;
static float sStepFilt = 1.0f;
static bool sStepHigh = false;
static uint32_t sLastStepMs = 0;

bool i2cLock(uint32_t timeoutMs) {
  if (!sI2cMux) return true;
  return xSemaphoreTake(sI2cMux, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
}

void i2cUnlock() {
  if (sI2cMux) xSemaphoreGive(sI2cMux);
}

// ============================================================================
// NVS CONFIGURATION
// ============================================================================
static void cfgSetDefaults() {
  memset(&gCfg, 0, sizeof(gCfg));
  gCfg.appMode = 0;
  gCfg.carSkin = 0;
  gCfg.hikeTheme = 0;       // MUJI Daylight Cotton Paper default
  gCfg.carClockFace = 0;
  gCfg.hikeClockFace = 0;
  gCfg.rpmScaleIdx = 1;     // 7000 RPM
  gCfg.driveMode = 0;       // AT
  gCfg.brightIdx = 0;       // 100%
  gCfg.rotation = 0;
  gCfg.sleepTimeout = 0;    // Always on by default while testing
  gCfg.ignOffAction = 1;    // Auto-sleep 15s after car USB power loss
  gCfg.volume = 2;          // Medium volume
  gCfg.tempWarnIdx = 0;     // 105 C
  gCfg.speedWarnIdx = 0;    // 120 km/h
  gCfg.shiftWarnIdx = 0;    // Auto
  gCfg.tzOffset = 8;        // UTC+8
  gCfg.autoReconnect = true;
  gCfg.hudMirror = false;
  gCfg.hikeGpxLog = true;
  gCfg.hikeOffAlert = true;
  gCfg.demoMode = true;     // Active on desk until user pairs real OBD
  gCfg.imuZeroX = 0.0f;
  gCfg.imuZeroY = 0.0f;
  gCfg.imuZeroZ = 1.0f;
  gCfg.pb100 = 6.20f;
  gCfg.obdMac[0] = '\0';
  gCfg.obdName[0] = '\0';
}

void cfgLoad() {
  cfgSetDefaults();
  Preferences p;
  if (!p.begin("roundobd", true)) return;
  if (p.getUChar("ver", 0) != 2) {
    p.end();
    cfgSave();
    return;
  }
  gCfg.appMode       = p.getUChar("mode", 0) % 2;
  gCfg.carSkin       = p.getUChar("skin", 0) % 3;
  gCfg.hikeTheme     = p.getUChar("hthm", 0) % 2;
  gCfg.carClockFace  = p.getUChar("cclk", 0) % 3;
  gCfg.hikeClockFace = p.getUChar("hclk", 0) % 3;
  gCfg.rpmScaleIdx   = p.getUChar("rscale", 1) % 3;
  gCfg.driveMode     = p.getUChar("drv", 0) % 3;
  gCfg.brightIdx     = p.getUChar("brt", 0) % 4;
  gCfg.rotation      = p.getUChar("rot", 0) % 4;
  gCfg.sleepTimeout  = p.getUChar("slp", 0) % 4;
  gCfg.ignOffAction  = p.getUChar("ign", 1) % 3;
  gCfg.volume        = p.getUChar("vol", 2) % 4;
  gCfg.tempWarnIdx   = p.getUChar("twarn", 0) % 4;
  gCfg.speedWarnIdx  = p.getUChar("swarn", 0) % 4;
  gCfg.shiftWarnIdx  = p.getUChar("shwrn", 0) % 5;
  gCfg.tzOffset      = p.getChar("tz", 8);
  gCfg.autoReconnect = p.getBool("arec", true);
  gCfg.hudMirror     = p.getBool("hud", false);
  gCfg.hikeGpxLog    = p.getBool("gpx", true);
  gCfg.hikeOffAlert  = p.getBool("offa", true);
  gCfg.demoMode      = p.getBool("demo", true);
  gCfg.imuZeroX      = p.getFloat("izx", 0.0f);
  gCfg.imuZeroY      = p.getFloat("izy", 0.0f);
  gCfg.imuZeroZ      = p.getFloat("izz", 1.0f);
  gCfg.pb100         = p.getFloat("pb100", 6.20f);
  String mac = p.getString("omac", "");
  String nam = p.getString("onam", "");
  strncpy(gCfg.obdMac, mac.c_str(), sizeof(gCfg.obdMac) - 1);
  strncpy(gCfg.obdName, nam.c_str(), sizeof(gCfg.obdName) - 1);
  p.end();
}

void cfgSave() {
  Preferences p;
  if (!p.begin("roundobd", false)) return;
  p.putUChar("ver", 2);
  p.putUChar("mode", gCfg.appMode);
  p.putUChar("skin", gCfg.carSkin);
  p.putUChar("hthm", gCfg.hikeTheme);
  p.putUChar("cclk", gCfg.carClockFace);
  p.putUChar("hclk", gCfg.hikeClockFace);
  p.putUChar("rscale", gCfg.rpmScaleIdx);
  p.putUChar("drv", gCfg.driveMode);
  p.putUChar("brt", gCfg.brightIdx);
  p.putUChar("rot", gCfg.rotation);
  p.putUChar("slp", gCfg.sleepTimeout);
  p.putUChar("ign", gCfg.ignOffAction);
  p.putUChar("vol", gCfg.volume);
  p.putUChar("twarn", gCfg.tempWarnIdx);
  p.putUChar("swarn", gCfg.speedWarnIdx);
  p.putUChar("shwrn", gCfg.shiftWarnIdx);
  p.putChar("tz", gCfg.tzOffset);
  p.putBool("arec", gCfg.autoReconnect);
  p.putBool("hud", gCfg.hudMirror);
  p.putBool("gpx", gCfg.hikeGpxLog);
  p.putBool("offa", gCfg.hikeOffAlert);
  p.putBool("demo", gCfg.demoMode);
  p.putFloat("izx", gCfg.imuZeroX);
  p.putFloat("izy", gCfg.imuZeroY);
  p.putFloat("izz", gCfg.imuZeroZ);
  p.putFloat("pb100", gCfg.pb100);
  p.putString("omac", gCfg.obdMac);
  p.putString("onam", gCfg.obdName);
  p.end();
}

void cfgResetDefaults() {
  cfgSetDefaults();
  cfgSave();
}

uint8_t hwBrightnessValue() {
  static const uint8_t kBrt[4] = {255, 195, 120, 56};
  return kBrt[gCfg.brightIdx % 4];
}

// ============================================================================
// TCA9554 I/O EXPANDER (0x20) — Releases LC76G GPS_RST (P7)
// ============================================================================
static bool tcaInit() {
  Wire.beginTransmission(I2C_ADDR_TCA9554);
  if (Wire.endTransmission() != 0) return false;
  // Set P7 (GPS_RST) HIGH before switching it to output; keep P0..P6 as inputs
  Wire.beginTransmission(I2C_ADDR_TCA9554);
  Wire.write(0x01); // Output port register
  Wire.write(1 << EXIO_GPS_RST);
  Wire.endTransmission();

  Wire.beginTransmission(I2C_ADDR_TCA9554);
  Wire.write(0x03); // Configuration register: 1=input, 0=output
  Wire.write((uint8_t)(~(1 << EXIO_GPS_RST)));
  Wire.endTransmission();
  return true;
}

// ============================================================================
// EARLY POWER INIT (Must run BEFORE CO5300 gfx->begin())
// ============================================================================
void hwEarlyPowerInit() {
  sI2cMux = xSemaphoreCreateMutex();
  Wire.begin(IIC_SDA, IIC_SCL);
  Wire.setClock(100000);
  Wire.setTimeOut(50);
  Wire.setTimeout(20);

  if (sPmu.begin(Wire, AXP2101_SLAVE_ADDRESS, IIC_SDA, IIC_SCL)) {
    gHw.pmuOk = true;
    // AMOLED panel VDD is fed by AXP2101 BLDO1 (3.3V) on Waveshare 1.75 / 1.75-G (leave ALDOs at board defaults)
    sPmu.setBLDO1Voltage(3300);
    sPmu.enableBLDO1();

    // Explicit LiPo battery charging configuration for 2-pin MX1.25 battery (no NTC thermistor wire)
    sPmu.disableTSPinMeasure();
    sPmu.enableBattDetection();
    sPmu.enableBattVoltageMeasure();
    sPmu.enableVbusVoltageMeasure();
    sPmu.enableSystemVoltageMeasure();
    sPmu.enableTemperatureMeasure();
    sPmu.setPrechargeCurr(XPOWERS_AXP2101_PRECHARGE_50MA);
    sPmu.setChargerConstantCurr(XPOWERS_AXP2101_CHG_CUR_300MA);
    sPmu.setChargerTerminationCurr(XPOWERS_AXP2101_CHG_ITERM_25MA);
    sPmu.setChargeTargetVoltage(XPOWERS_AXP2101_CHG_VOL_4V2);
    sPmu.enableCellbatteryCharge();
    sPmu.setChargingLedMode(XPOWERS_CHG_LED_CTRL_CHG);

    sPmu.setSysPowerDownVoltage(3100);
    sPmu.setPowerKeyPressOffTime(XPOWERS_POWEROFF_4S);
    sPmu.disableIRQ(XPOWERS_AXP2101_ALL_IRQ);
    sPmu.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ);
    sPmu.clearIrqStatus();
  } else {
    gHw.pmuOk = false;
    Serial.println("[PMU] AXP2101 not found");
  }

  gHw.tcaOk = tcaInit();
  delay(20);
}

// ============================================================================
// RTC PCF85063 + TIME HELPERS
// ============================================================================
static uint32_t civilToEpoch(int y, int m, int d, int H, int M, int S) {
  struct tm t = {};
  t.tm_year = y - 1900;
  t.tm_mon  = m - 1;
  t.tm_mday = d;
  t.tm_hour = H;
  t.tm_min  = M;
  t.tm_sec  = S;
  // Portable UTC conversion without TZ side-effects
  int yr = y - (m <= 2);
  int era = (yr >= 0 ? yr : yr - 399) / 400;
  unsigned yoe = (unsigned)(yr - era * 400);
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
  return (uint32_t)(days * 86400LL + H * 3600LL + M * 60LL + S);
}

static uint32_t rtcReadUtcEpoch() {
  if (!gHw.rtcOk) return 0;
  RTC_DateTime dt;
  if (i2cLock(25)) {
    dt = sRtc.getDateTime();
    i2cUnlock();
  } else {
    return 0;
  }
  if (dt.getYear() < 2024 || dt.getYear() > 2100) return 0;
  return civilToEpoch(dt.getYear(), dt.getMonth(), dt.getDay(),
                      dt.getHour(), dt.getMinute(), dt.getSecond());
}

static void rtcWriteUtcEpoch(uint32_t utc) {
  if (!gHw.rtcOk || utc < 1700000000UL) return;
  time_t tt = (time_t)utc;
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  if (i2cLock(30)) {
    sRtc.setDateTime(RTC_DateTime(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                                  tmv.tm_hour, tmv.tm_min, tmv.tm_sec));
    i2cUnlock();
  }
}

void hwGetLocalTime(int &year, int &mon, int &day, int &wday, int &hour, int &min, int &sec) {
  static uint32_t sCachedUtc = 0;
  static uint32_t sCachedMs = 0;
  uint32_t nowMs = millis();
  if (sCachedUtc == 0 || (nowMs - sCachedMs) > 15000) {
    uint32_t e = rtcReadUtcEpoch();
    if (e > 1700000000UL) {
      sCachedUtc = e;
      sCachedMs = nowMs;
    } else if (sCachedUtc == 0) {
      // Fallback to compile-time seed until GPS or manual sync sets RTC
      sCachedUtc = 1766196000UL;
      sCachedMs = nowMs;
    }
  }
  uint32_t utcNow = sCachedUtc + (nowMs - sCachedMs) / 1000;
  int64_t localSec = (int64_t)utcNow + (int64_t)gCfg.tzOffset * 3600LL;
  time_t tt = (time_t)localSec;
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  year = tmv.tm_year + 1900;
  mon  = tmv.tm_mon + 1;
  day  = tmv.tm_mday;
  wday = tmv.tm_wday;
  hour = tmv.tm_hour;
  min  = tmv.tm_min;
  sec  = tmv.tm_sec;
}

void hwAdjustClockMinutes(int deltaMin) {
  uint32_t e = rtcReadUtcEpoch();
  if (e < 1700000000UL) e = 1766196000UL;
  int64_t next = (int64_t)e + (int64_t)deltaMin * 60LL;
  if (next > 1700000000LL) rtcWriteUtcEpoch((uint32_t)next);
}

// ============================================================================
// MICROSD + GPX TRACK LOGGER
// ============================================================================
static void sdInit() {
  SD_MMC.setPins(SDMMC_CLK, SDMMC_CMD, SDMMC_DATA);
  if (SD_MMC.begin("/sdcard", true, false, SDMMC_FREQ_DEFAULT)) {
    gHw.sdOk = true;
    gHw.sdTotalMB = (uint32_t)(SD_MMC.totalBytes() / (1024ULL * 1024ULL));
    gHw.sdUsedMB  = (uint32_t)(SD_MMC.usedBytes() / (1024ULL * 1024ULL));
    if (!SD_MMC.exists("/gpx")) SD_MMC.mkdir("/gpx");
    Serial.printf("[SD] Mounted: %lu / %lu MB\n",
                  (unsigned long)gHw.sdUsedMB, (unsigned long)gHw.sdTotalMB);
  } else {
    gHw.sdOk = false;
    Serial.println("[SD] No TF card present");
  }
}

static void gpxAppendPoint(double lat, double lon, float alt) {
  if (!gHw.sdOk || !gCfg.hikeGpxLog) return;
  if (!sGpxOpen) {
    int y, m, d, wd, H, M, S;
    hwGetLocalTime(y, m, d, wd, H, M, S);
    char fname[48];
    snprintf(fname, sizeof(fname), "/gpx/hike_%04d%02d%02d_%02d%02d.gpx", y, m, d, H, M);
    sGpxFile = SD_MMC.open(fname, FILE_WRITE);
    if (sGpxFile) {
      sGpxFile.println("<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
      sGpxFile.println("<gpx version=\"1.1\" creator=\"RoundOBD\">");
      sGpxFile.println("<trk><name>WarmTrail</name><trkseg>");
      sGpxFile.flush();
      sGpxOpen = true;
    }
  }
  if (sGpxOpen && sGpxFile) {
    sGpxFile.printf("<trkpt lat=\"%.6f\" lon=\"%.6f\"><ele>%.1f</ele></trkpt>\n", lat, lon, alt);
    sGpxFile.flush();
    gHw.gpxPointsSaved++;
  }
}

void hwDropWaypoint(const char *tag) {
  float x = 0, y = 0, alt = gHw.altM;
  if (gCrumbCount > 0) {
    x = gCrumbs[gCrumbCount - 1].x;
    y = gCrumbs[gCrumbCount - 1].y;
    alt = gCrumbs[gCrumbCount - 1].alt;
  }
  if (gCrumbCount < MAX_CRUMBS) {
    BreadcrumbPt &pt = gCrumbs[gCrumbCount++];
    pt.x = x; pt.y = y; pt.alt = alt;
    pt.mark = true;
    if (tag && tag[0]) strncpy(pt.tag, tag, sizeof(pt.tag) - 1);
    else snprintf(pt.tag, sizeof(pt.tag), "WP%d", gCrumbCount);
    pt.tag[sizeof(pt.tag) - 1] = '\0';
  }
}

void hwClearTrack() {
  gCrumbCount = 0;
  gOriginSet = false;
  gHw.steps = 0;
}

// ============================================================================
// LC76G GNSS I2C DRIVER (Official Waveshare 0x50 / 0x54 Quectel Protocol)
// ============================================================================
static double nmeaToDeg(const char *s, char hemi) {
  if (!s || !s[0]) return 0.0;
  double v = atof(s);
  int deg = (int)(v / 100.0);
  double mins = v - deg * 100.0;
  double res = deg + mins / 60.0;
  if (hemi == 'S' || hemi == 'W') res = -res;
  return res;
}

static void parseNmeaSentence(const char *line) {
  if (line[0] != '$') return;
  char buf[128];
  strncpy(buf, line, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = '\0';
  char *fields[18];
  int nf = 0;
  char *p = buf;
  while (nf < 18) {
    fields[nf++] = p;
    char *comma = strchr(p, ',');
    if (!comma) break;
    *comma = '\0';
    p = comma + 1;
  }
  if (nf < 10) return;

  // $GNGGA / $GPGGA: fix, sats, lat, lon, alt
  if (strstr(fields[0], "GGA")) {
    int fixQ = atoi(fields[6]);
    gHw.gpsSats = atoi(fields[7]);
    gHw.gpsFix = (fixQ > 0);
    if (gHw.gpsFix && fields[2][0] && fields[4][0]) {
      gHw.lat = nmeaToDeg(fields[2], fields[3][0]);
      gHw.lon = nmeaToDeg(fields[4], fields[5][0]);
      if (fields[9][0]) gHw.altM = atof(fields[9]);

      if (!gOriginSet) {
        gOriginLat = gHw.lat;
        gOriginLon = gHw.lon;
        gOriginSet = true;
      }
      float lx = (float)((gHw.lon - gOriginLon) * 111111.0 * cos(gOriginLat * 0.0174532925));
      float ly = (float)((gHw.lat - gOriginLat) * 111111.0);
      bool needAdd = (gCrumbCount == 0);
      if (!needAdd) {
        float dx = lx - gCrumbs[gCrumbCount - 1].x;
        float dy = ly - gCrumbs[gCrumbCount - 1].y;
        if (dx * dx + dy * dy >= 64.0f) needAdd = true; // record every >= 8m
      }
      if (needAdd && gCrumbCount < MAX_CRUMBS) {
        BreadcrumbPt &pt = gCrumbs[gCrumbCount++];
        pt.x = lx; pt.y = ly; pt.alt = gHw.altM;
        pt.mark = false; pt.tag[0] = '\0';
        gpxAppendPoint(gHw.lat, gHw.lon, gHw.altM);
      }
    }
  }
  // $GNRMC / $GPRMC: speed, course, UTC date+time -> auto-sync PCF85063 RTC
  else if (strstr(fields[0], "RMC")) {
    if (fields[2][0] == 'A') {
      if (fields[7][0]) gHw.gpsSpeedKmh = atof(fields[7]) * 1.852f;
      if (fields[8][0]) gHw.gpsCourseDeg = atof(fields[8]);
      if (!gHw.rtcSyncedFromGps && strlen(fields[1]) >= 6 && strlen(fields[9]) == 6) {
        int H = (fields[1][0] - '0') * 10 + (fields[1][1] - '0');
        int M = (fields[1][2] - '0') * 10 + (fields[1][3] - '0');
        int S = (fields[1][4] - '0') * 10 + (fields[1][5] - '0');
        int D = (fields[9][0] - '0') * 10 + (fields[9][1] - '0');
        int Mo = (fields[9][2] - '0') * 10 + (fields[9][3] - '0');
        int Y = 2000 + (fields[9][4] - '0') * 10 + (fields[9][5] - '0');
        if (Y >= 2025 && Mo >= 1 && Mo <= 12 && D >= 1 && D <= 31) {
          rtcWriteUtcEpoch(civilToEpoch(Y, Mo, D, H, M, S));
          gHw.rtcSyncedFromGps = true;
          Serial.printf("[GPS] Synced RTC UTC %04d-%02d-%02d %02d:%02d:%02d\n", Y, Mo, D, H, M, S);
        }
      }
    }
  }
}

static void gpsTask(void *) {
  static char nmeaLine[128];
  int linePos = 0;

  // Probe LC76G presence on I2C
  vTaskDelay(pdMS_TO_TICKS(600));
  for (;;) {
    uint8_t lenBuf[4] = {0};
    bool ok = false;
    if (i2cLock(40)) {
      const uint8_t reqLen[8] = {0x08, 0x00, 0x51, 0xAA, 0x04, 0x00, 0x00, 0x00};
      Wire.beginTransmission(I2C_ADDR_LC76G_W);
      Wire.write(reqLen, sizeof(reqLen));
      ok = (Wire.endTransmission() == 0);
      i2cUnlock();
    }
    if (!ok) {
      vTaskDelay(pdMS_TO_TICKS(2000));
      continue;
    }
    gHw.gpsOk = true;
    vTaskDelay(pdMS_TO_TICKS(60));

    if (i2cLock(40)) {
      if (Wire.requestFrom((uint8_t)I2C_ADDR_LC76G_R, (uint8_t)4) == 4) {
        for (int i = 0; i < 4; i++) lenBuf[i] = Wire.read();
      }
      i2cUnlock();
    }

    uint32_t dataLen = (uint32_t)lenBuf[0] | ((uint32_t)lenBuf[1] << 8) |
                       ((uint32_t)lenBuf[2] << 16) | ((uint32_t)lenBuf[3] << 24);
    if (dataLen == 0 || dataLen > 2048) {
      vTaskDelay(pdMS_TO_TICKS(900));
      continue;
    }

    if (i2cLock(40)) {
      uint8_t cmd[8] = {0x00, 0x20, 0x51, 0xAA, lenBuf[0], lenBuf[1], lenBuf[2], lenBuf[3]};
      Wire.beginTransmission(I2C_ADDR_LC76G_W);
      Wire.write(cmd, sizeof(cmd));
      ok = (Wire.endTransmission() == 0);
      i2cUnlock();
    }
    if (!ok) {
      vTaskDelay(pdMS_TO_TICKS(900));
      continue;
    }
    vTaskDelay(pdMS_TO_TICKS(50));

    // Read NMEA stream in safe 64-byte Wire chunks so we never exceed RX buffer
    uint32_t remaining = dataLen;
    while (remaining > 0) {
      uint8_t chunk = (remaining > 64) ? 64 : (uint8_t)remaining;
      uint8_t tmp[64];
      uint8_t got = 0;
      if (i2cLock(40)) {
        got = Wire.requestFrom((uint8_t)I2C_ADDR_LC76G_R, chunk);
        for (uint8_t i = 0; i < got; i++) tmp[i] = Wire.read();
        i2cUnlock();
      }
      if (got == 0) break;
      for (uint8_t i = 0; i < got; i++) {
        char c = (char)tmp[i];
        if (c == '\r') continue;
        if (c == '\n') {
          nmeaLine[linePos] = '\0';
          if (linePos > 6) parseNmeaSentence(nmeaLine);
          linePos = 0;
        } else if (linePos < (int)sizeof(nmeaLine) - 1) {
          nmeaLine[linePos++] = c;
        }
      }
      remaining -= got;
    }
    vTaskDelay(pdMS_TO_TICKS(850));
  }
}

// ============================================================================
// ES8311 + NS4150B PCM AUDIO SYNTH (Verified Waveshare 1.75 BCLK-derived init)
// ============================================================================
static constexpr int AUDIO_SR = 16000;

static bool esW(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(I2C_ADDR_ES8311);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static uint8_t esR(uint8_t reg) {
  Wire.beginTransmission(I2C_ADDR_ES8311);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom((uint8_t)I2C_ADDR_ES8311, (uint8_t)1);
  return Wire.available() ? Wire.read() : 0;
}

static bool es8311Init() {
  Wire.beginTransmission(I2C_ADDR_ES8311);
  if (Wire.endTransmission() != 0) return false;
  esW(0x0D, 0xFA); esW(0x44, 0x08); esW(0x44, 0x08);
  esW(0x01, 0x30); esW(0x02, 0x00); esW(0x03, 0x10); esW(0x16, 0x24);
  esW(0x04, 0x10); esW(0x05, 0x00); esW(0x0B, 0x00); esW(0x0C, 0x00);
  esW(0x10, 0x1F); esW(0x11, 0x7F);
  esW(0x00, 0x80); esW(0x00, 0x80);
  esW(0x01, 0xBF); // Clock derived from BCLK
  { uint8_t r = esR(0x06); r &= ~0x20; esW(0x06, r); }
  esW(0x13, 0x10); esW(0x1B, 0x0A); esW(0x1C, 0x6A);
  esW(0x44, 0x58); // Internal ref -> DAC
  esW(0x02, 0x18); esW(0x05, 0x00); esW(0x03, 0x10); esW(0x04, 0x20);
  { uint8_t r = esR(0x07); r &= 0xC0; esW(0x07, r); }
  esW(0x08, 0xFF);
  { uint8_t r = esR(0x06); r &= 0xE0; r |= 0x03; esW(0x06, r); }
  esW(0x09, 0x0C); esW(0x0A, 0x0C);
  esW(0x00, 0x80); esW(0x01, 0xBF); esW(0x09, 0x0C); esW(0x0A, 0x0C);
  esW(0x17, 0xBF); esW(0x0E, 0x02); esW(0x12, 0x00); esW(0x14, 0x1A);
  esW(0x0D, 0x01); esW(0x15, 0x40); esW(0x37, 0x08); esW(0x45, 0x00);
  esW(0x32, 0xBF);
  { uint8_t r = esR(0x31); r &= 0x9F; esW(0x31, r); }
  return true;
}

static void updatePaPin() {
  static int last = -1;
  bool hold = (int32_t)(sAmpHoldUntil - millis()) > 0;
  int want = (sAudioReady && gCfg.volume > 0 && (!sAudioIdle || hold)) ? HIGH : LOW;
  if (want != last) {
    last = want;
    if (want == HIGH) sAmpOnAt = millis();
    digitalWrite(AUDIO_PA, want);
  }
}

static float volGain() {
  static const float kG[4] = {0.0f, 0.28f, 0.58f, 0.95f};
  return kG[gCfg.volume % 4];
}

static int16_t sPcmBuf[256 * 2];
static uint32_t sRng = 0x12345678u;
static inline float fastNoise() {
  sRng ^= sRng << 13; sRng ^= sRng >> 17; sRng ^= sRng << 5;
  return ((int32_t)(sRng & 0xFFFF) - 32768) / 32768.0f;
}

static void writePcmSamples(const float *mono, int count) {
  float g = volGain() * 22000.0f;
  int off = 0;
  while (off < count) {
    int n = count - off;
    if (n > 256) n = 256;
    for (int i = 0; i < n; i++) {
      float v = mono[off + i] * g;
      if (v > 32000.0f) v = 32000.0f;
      if (v < -32000.0f) v = -32000.0f;
      int16_t s = (int16_t)v;
      sPcmBuf[i * 2] = s;
      sPcmBuf[i * 2 + 1] = s;
    }
    sI2s.write((uint8_t *)sPcmBuf, n * 4);
    off += n;
  }
}

static void synthTone(float freq, int ms, float amp = 0.55f, bool square = false) {
  int total = AUDIO_SR * ms / 1000;
  if (total <= 0) return;
  float ph = 0.0f;
  float inc = 2.0f * 3.1415926f * freq / AUDIO_SR;
  float block[256];
  int done = 0;
  while (done < total) {
    int n = total - done; if (n > 256) n = 256;
    for (int i = 0; i < n; i++) {
      int idx = done + i;
      float env = 1.0f;
      if (idx < 48) env = idx / 48.0f;
      else if (idx > total - 96) env = (total - idx) / 96.0f;
      float w = square ? (sinf(ph) >= 0 ? 1.0f : -1.0f) : sinf(ph);
      block[i] = w * amp * env;
      ph += inc;
    }
    writePcmSamples(block, n);
    done += n;
  }
}

// Real PCM NFS9 Upshift: sequential clunk + exhaust pop + 3-pulse turbo BOV flutter
static void synthNfsUpshift(int quality) {
  const int total = AUDIO_SR * 250 / 1000; // 250ms
  static float mix[AUDIO_SR * 260 / 1000];
  float phC = 0.0f, phP = 0.0f, lp = 0.0f, hp = 0.0f, prev = 0.0f;
  for (int i = 0; i < total; i++) {
    float t = (float)i / AUDIO_SR;
    float s = 0.0f;

    // 1. Dog-box mechanical clunk (0..50ms)
    if (t < 0.055f) {
      float f = 175.0f * expf(-t * 26.0f);
      phC += 2.0f * 3.14159f * f / AUDIO_SR;
      s += sinf(phC) * expf(-t * 48.0f) * 0.72f;
    }
    // 2. Exhaust upshift pop (16..70ms)
    if (t >= 0.014f && t < 0.080f) {
      float tp = t - 0.014f;
      float fp = 115.0f * expf(-tp * 24.0f);
      phP += 2.0f * 3.14159f * fp / AUDIO_SR;
      s += (sinf(phP) * 0.55f + fastNoise() * 0.45f) * expf(-tp * 52.0f) * (quality == 1 ? 0.72f : 0.48f);
    }
    // 3. Signature 3-pulse Turbo BOV flutter "tsu-tu-tu" (24..230ms)
    if (t >= 0.024f) {
      float tb = t - 0.024f;
      float pulse = 0.5f + 0.5f * cosf(2.0f * 3.14159f * 17.5f * tb);
      float env = expf(-tb * 10.5f) * (0.28f + 0.72f * pulse);
      float n = fastNoise();
      // Simple resonant band-pass approximation for crisp BOV air hiss
      hp = 0.75f * (hp + n - prev); prev = n;
      lp += 0.35f * (hp - lp);
      s += lp * env * (quality == 1 ? 0.95f : 0.65f);
    }
    mix[i] = tanhf(s * 1.4f);
  }
  writePcmSamples(mix, total);
  if (quality == 1) { synthTone(988, 45, 0.28f); synthTone(1480, 80, 0.30f); }
  else if (quality == 2) { synthTone(320, 65, 0.25f); }
  else if (quality == 3) { synthTone(220, 95, 0.32f, true); }
}

// Real PCM NFS9 Downshift: heavy clunk + overdriven rev-match blip + 3 overrun pops
static void synthNfsDownshift() {
  const int total = AUDIO_SR * 310 / 1000;
  static float mix[AUDIO_SR * 320 / 1000];
  float ph1 = 0.0f, ph2 = 0.0f, lp = 0.0f;
  const float popT[3] = {0.105f, 0.168f, 0.232f};
  for (int i = 0; i < total; i++) {
    float t = (float)i / AUDIO_SR;
    float s = 0.0f;

    // 1. Heavy mechanical engagement thud
    if (t < 0.060f) {
      s += sinf(2.0f * 3.14159f * (135.0f * expf(-t * 20.0f)) * t) * expf(-t * 44.0f) * 0.68f;
    }
    // 2. Heel-toe rev-match throttle blip (12..210ms)
    if (t >= 0.012f && t < 0.220f) {
      float tb = t - 0.012f;
      float f = (tb < 0.068f) ? (95.0f + (tb / 0.068f) * 125.0f)
                              : (220.0f - ((tb - 0.068f) / 0.140f) * 85.0f);
      ph1 += f / AUDIO_SR; if (ph1 >= 1.0f) ph1 -= 1.0f;
      ph2 += (f * 1.505f) / AUDIO_SR; if (ph2 >= 1.0f) ph2 -= 1.0f;
      float saw = (ph1 * 2.0f - 1.0f) * 0.65f + (ph2 * 2.0f - 1.0f) * 0.35f;
      lp += 0.26f * (saw - lp);
      float env = (tb < 0.020f) ? (tb / 0.020f) : expf(-(tb - 0.020f) * 10.5f);
      s += tanhf(lp * 2.8f) * env * 0.56f;
    }
    // 3. Three staggered exhaust overrun pops
    for (int p = 0; p < 3; p++) {
      if (t >= popT[p] && t < popT[p] + 0.042f) {
        float tp = t - popT[p];
        float env = expf(-tp * 65.0f) * (0.58f - p * 0.12f);
        s += (sinf(2.0f * 3.14159f * 95.0f * tp) * 0.5f + fastNoise() * 0.5f) * env;
      }
    }
    mix[i] = tanhf(s * 1.3f);
  }
  writePcmSamples(mix, total);
}

static void audioTask(void *) {
  uint8_t id;
  for (;;) {
    if (xQueueReceive(sAudioQ, &id, pdMS_TO_TICKS(250)) == pdTRUE) {
      if (!sAudioReady || gCfg.volume == 0) continue;
      sAmpHoldUntil = millis() + 3500;
      updatePaPin();
      int32_t since = (int32_t)(millis() - sAmpOnAt);
      if (since >= 0 && since < 48) vTaskDelay(pdMS_TO_TICKS(48 - since));

      switch ((SfxId)id) {
        case SFX_TAP:           synthTone(820, 26, 0.35f); break;
        case SFX_OK:            synthTone(880, 48, 0.42f); synthTone(1320, 82, 0.45f); break;
        case SFX_BACK:          synthTone(560, 32, 0.32f); break;
        case SFX_SHIFT_UP:      synthNfsUpshift(0); break;
        case SFX_SHIFT_PERFECT: synthNfsUpshift(1); break;
        case SFX_SHIFT_EARLY:   synthNfsUpshift(2); break;
        case SFX_SHIFT_LATE:    synthNfsUpshift(3); break;
        case SFX_SHIFT_DOWN:    synthNfsDownshift(); break;
        case SFX_F1_LIGHT:      synthTone(440, 105, 0.42f, true); break;
        case SFX_F1_GO:         synthTone(880, 110, 0.55f); synthTone(1320, 180, 0.55f); break;
        case SFX_FINISH:        synthTone(784, 65, 0.48f); synthTone(1046, 65, 0.48f); synthTone(1568, 160, 0.52f); break;
        case SFX_WARN:          synthTone(460, 75, 0.45f, true); synthTone(310, 110, 0.45f, true); break;
        case SFX_SOS_DOT:       synthTone(2680, 130, 0.85f, true); break;
        case SFX_SOS_DASH:      synthTone(2680, 340, 0.85f, true); break;
        default: break;
      }
    } else {
      updatePaPin();
    }
  }
}

void audioBegin() {
  pinMode(AUDIO_PA, OUTPUT);
  digitalWrite(AUDIO_PA, LOW);

  sI2s.setPins(I2S_BCK_IO, I2S_WS_IO, I2S_DO_IO, I2S_DI_IO, I2S_MCK_IO);
  if (!sI2s.begin(I2S_MODE_STD, AUDIO_SR, I2S_DATA_BIT_WIDTH_16BIT,
                  I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.println("[AUDIO] I2S begin failed");
    return;
  }
  bool ok = false;
  if (i2cLock(50)) {
    ok = es8311Init();
    i2cUnlock();
  }
  if (!ok) {
    Serial.println("[AUDIO] ES8311 not found");
    return;
  }
  gHw.audioOk = true;
  sAudioReady = true;
  sAudioQ = xQueueCreate(8, sizeof(uint8_t));
  xTaskCreatePinnedToCore(audioTask, "audio", 6144, nullptr, 1, nullptr, 0);
}

void audioPlay(SfxId id) {
  if (!sAudioReady || gCfg.volume == 0 || !sAudioQ) return;
  uint8_t v = (uint8_t)id;
  xQueueSend(sAudioQ, &v, 0);
}

void audioSetIdle(bool idle) {
  sAudioIdle = idle;
  updatePaPin();
}

void audioApplyVolume() {
  updatePaPin();
}

// ============================================================================
// INIT REMAINING PERIPHERALS & RUNTIME POLLING
// ============================================================================
void hwInitPeripherals() {
  if (i2cLock(50)) {
    gHw.rtcOk = sRtc.begin(Wire, IIC_SDA, IIC_SCL);
    gHw.imuOk = qmiInitDirect();
    i2cUnlock();
  }
  sdInit();
  audioBegin();
  xTaskCreatePinnedToCore(gpsTask, "lc76g", 4096, nullptr, 1, nullptr, 0);
}

void hwPoll(float dt) {
  uint32_t now = millis();

  // 1. Poll AXP2101 telemetry every 1.5s
  if (gHw.pmuOk && (now - sLastPmuPoll >= 1500)) {
    sLastPmuPoll = now;
    if (i2cLock(15)) {
      gHw.batMv      = (int)sPmu.getBattVoltage();
      gHw.batPresent = sPmu.isBatteryConnect() || (gHw.batMv > 2500);
      gHw.charging   = sPmu.isCharging();
      gHw.usbPresent = sPmu.isVbusIn();
      gHw.batPct     = gHw.batPresent ? sPmu.getBatteryPercent() : 100;
      gHw.pmuTempC   = sPmu.getTemperature();
      i2cUnlock();
    }
  }

  // 2. Poll QMI8658 6-axis IMU at ~25Hz for G-meter & step counter
  if (gHw.imuOk && (now - sLastImuPoll >= 40)) {
    sLastImuPoll = now;
    float ax = 0, ay = 0, az = 1.0f;
    bool got = false;
    if (i2cLock(10)) {
      got = qmiReadAccelDirect(ax, ay, az);
      i2cUnlock();
    }
    if (got) {
      float dx = ax - gCfg.imuZeroX;
      float dy = ay - gCfg.imuZeroY;
      // Exponential smoothing to reject engine vibration while keeping crisp G response
      float alpha = (dt * 12.0f > 1.0f) ? 1.0f : (dt * 12.0f);
      gHw.latG  += (dx - gHw.latG) * alpha;
      gHw.longG += (dy - gHw.longG) * alpha;
      float mag = sqrtf(gHw.latG * gHw.latG + gHw.longG * gHw.longG);
      if (mag > gHw.peakG) gHw.peakG = mag;

      // Simple hiking step cadence detector on total accel magnitude
      float tot = sqrtf(ax * ax + ay * ay + az * az);
      sStepFilt += (tot - sStepFilt) * 0.25f;
      if (!sStepHigh && sStepFilt > 1.18f && (now - sLastStepMs) > 320) {
        sStepHigh = true;
        sLastStepMs = now;
        gHw.steps++;
      } else if (sStepHigh && sStepFilt < 1.03f) {
        sStepHigh = false;
      }
    }
  }
}

bool hwPwrShortPressed() {
  if (!gHw.pmuOk) return false;
  static uint32_t sLastCheck = 0;
  uint32_t now = millis();
  if (now - sLastCheck < 100) return false;
  sLastCheck = now;
  bool hit = false;
  if (i2cLock(10)) {
    // Direct INTSTS2 read avoids XPowersLib 0.3.3 getIrqStatus() I2C error -1 -> 0xFF bug
    int st = sPmu.readRegister(XPOWERS_AXP2101_INTSTS2);
    if (st >= 0 && (st & (XPOWERS_AXP2101_PKEY_SHORT_IRQ >> 8))) {
      sPmu.clearIrqStatus();
      hit = true;
    }
    i2cUnlock();
  }
  return hit;
}

void hwPowerOff() {
  if (sGpxOpen && sGpxFile) {
    sGpxFile.println("</trkseg></trk></gpx>");
    sGpxFile.close();
    sGpxOpen = false;
  }
  cfgSave();
  delay(80);
  if (gHw.pmuOk && i2cLock(50)) {
    sPmu.shutdown();
    i2cUnlock();
  }
}

void hwRestart() {
  cfgSave();
  delay(80);
  ESP.restart();
}

void hwCalibrateImuZero() {
  if (!gHw.imuOk) return;
  float sx = 0, sy = 0, sz = 0;
  int n = 0;
  for (int i = 0; i < 8; i++) {
    float ax, ay, az;
    if (i2cLock(15)) {
      if (qmiReadAccelDirect(ax, ay, az)) { sx += ax; sy += ay; sz += az; n++; }
      i2cUnlock();
    }
    delay(12);
  }
  if (n > 0) {
    gCfg.imuZeroX = sx / n;
    gCfg.imuZeroY = sy / n;
    gCfg.imuZeroZ = sz / n;
    gHw.latG = 0; gHw.longG = 0; gHw.peakG = 0;
    cfgSave();
  }
}

void hwResetPeakG() {
  gHw.peakG = 0.0f;
}
