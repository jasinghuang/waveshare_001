#include "hw_sys.h"
#include "pin_config.h"
#include "build_info.h"
#include "continuous_clock.h"
#include "audio_assets.h"
#include <atomic>
#include <esp_timer.h>
#include <esp32-hal-i2c.h>

#include <Wire.h>
#include <Preferences.h>
#include <XPowersLib.h>
#include <SensorPCF85063.hpp>
#include <ESP_I2S.h>
#include <SD_MMC.h>
#include <FS.h>
#include <math.h>
#include <time.h>
extern "C" int round_i2c_gnss_status(void);

SysConfig gCfg = {};
HwStatus  gHw  = {};
BreadcrumbPt gCrumbs[MAX_CRUMBS];
int gCrumbCount = 0;
double gOriginLat = 30.9812;
double gOriginLon = 102.9005;
bool gOriginSet = false;

static SemaphoreHandle_t sI2cMux = nullptr;
static void gpsResetModule();
static void gpsInit();
static XPowersPMU sPmu;
static SensorPCF85063 sRtc;
static ContinuousClock sClock;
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
static uint32_t sAmpHoldUntil = 0;
static uint32_t sAmpOnAt = 0;
static QueueHandle_t sAudioQ = nullptr;
static QueueHandle_t sNmeaQ = nullptr;
static std::atomic<uint32_t> sAudioGeneration{0};
static std::atomic<uint8_t> sAudioVolume{0};
static std::atomic<uint32_t> sAudioPlayed{0}, sAudioDropped{0}, sAudioWriteErrors{0};
struct AudioEvent { uint8_t id; uint32_t queuedAt, generation; };
static uint32_t sPlayingGeneration = 0;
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
  gCfg.pb100 = 0.0f;
  gCfg.obdMac[0] = '\0';
  gCfg.obdName[0] = '\0';
  gCfg.obdAddressType = 0;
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
  gCfg.pb100         = p.getFloat("pb100", 0.0f);
  String mac = p.getString("omac", "");
  String nam = p.getString("onam", "");
  gCfg.obdAddressType = p.getUChar("oatype", 0) % 4;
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
  p.putUChar("oatype", gCfg.obdAddressType);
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
  // RESET_N has its own pull-up; release it instead of driving it high.
  Wire.beginTransmission(I2C_ADDR_TCA9554);
  Wire.write(0x03);
  Wire.write(0xff);
  if(Wire.endTransmission()!=0) return false;

  Wire.beginTransmission(I2C_ADDR_TCA9554);
  Wire.write(0x01);
  Wire.write(0x00);
  return Wire.endTransmission()==0;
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
  gpsInit();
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
  if (dt.getYear() < 2024 || dt.getYear() > 2100 || dt.getMonth() < 1 || dt.getMonth() > 12 ||
      dt.getDay() < 1 || dt.getDay() > 31 || dt.getHour() > 23 || dt.getMinute() > 59 || dt.getSecond() > 59) return 0;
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
    sClock.setUtcSeconds(utc, esp_timer_get_time() / 1000);
  }
}

void hwGetLocalTime(int &year, int &mon, int &day, int &wday, int &hour, int &min, int &sec, int *millisecond) {
  if (!sClock.initialized) {
    uint32_t utc = rtcReadUtcEpoch();
    sClock.setUtcSeconds(utc > 1700000000UL ? utc : FW_BUILD_EPOCH, esp_timer_get_time() / 1000);
  }
  uint64_t utcMs = sClock.nowMs(esp_timer_get_time() / 1000);
  if (millisecond) *millisecond = utcMs % 1000;
  int64_t localSec = (int64_t)(utcMs / 1000) + (int64_t)gCfg.tzOffset * 3600LL;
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
  if (e < 1700000000UL) e = FW_BUILD_EPOCH;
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
    snprintf(fname, sizeof(fname), "/gpx/hike_%04d%02d%02d_%02d%02d%02d.gpx", y, m, d, H, M, S);
    sGpxFile = SD_MMC.open(fname, FILE_WRITE);
    if (sGpxFile) {
      sGpxFile.println("<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
      sGpxFile.println("<gpx version=\"1.1\" creator=\"RoundOBD\" xmlns=\"http://www.topografix.com/GPX/1/1\">");
      sGpxFile.println("<trk><name>WarmTrail</name><trkseg>");
      sGpxFile.flush();
      sGpxOpen = true;
    }
  }
  if (sGpxOpen && sGpxFile) {
    sGpxFile.printf("<trkpt lat=\"%.6f\" lon=\"%.6f\"><ele>%.1f</ele></trkpt>\n", lat, lon, alt);
    // Keep a complete XML document at every checkpoint, including after a reset.
    size_t tail = sGpxFile.position();
    sGpxFile.print("</trkseg></trk></gpx>\n");
    sGpxFile.flush();
    sGpxFile.seek(tail);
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
static std::atomic<uint32_t> sGpsPolls{0}, sGpsTxErrors{0}, sGpsLenErrors{0}, sGpsDataErrors{0};
static std::atomic<uint32_t> sGpsReadLength{0}, sGpsBytes{0}, sGpsQueued{0}, sGpsDropped{0};
static std::atomic<uint32_t> sGpsValid{0}, sGpsBadChecksum{0}, sGpsLastRxMs{0}, sGpsLastValidMs{0};
static std::atomic<uint32_t> sGpsLastReadError{0}, sGpsLastReadMs{0};
static std::atomic<bool> sGpsTrace{false}, sGpsResetPending{false}, sGpsResetReady{false};

void gpsRequestReset() { gHw.gpsFix=false;gHw.gpsOk=false;sGpsResetPending.store(true); }

void gpsSetTrace(bool enabled) { sGpsTrace.store(enabled); }

void gpsPrintStatus() {
  uint32_t now=millis(), rx=sGpsLastRxMs.load(), valid=sGpsLastValidMs.load();
  Serial.printf("[GPS] polls=%lu tx_errors=%lu len_errors=%lu data_errors=%lu pending=%lu bytes=%lu queued=%lu dropped=%lu valid=%lu bad_checksum=%lu rx_age=%ld valid_age=%ld fix=%d used=%d rtc_sync=%d read_error=%lu read_ms=%lu bus_status=%d\n",
    (unsigned long)sGpsPolls.load(),(unsigned long)sGpsTxErrors.load(),(unsigned long)sGpsLenErrors.load(),
    (unsigned long)sGpsDataErrors.load(),(unsigned long)sGpsReadLength.load(),(unsigned long)sGpsBytes.load(),
    (unsigned long)sGpsQueued.load(),(unsigned long)sGpsDropped.load(),(unsigned long)sGpsValid.load(),
    (unsigned long)sGpsBadChecksum.load(),rx?(long)(now-rx):-1L,valid?(long)(now-valid):-1L,
    gHw.gpsFix,gHw.gpsSats,gHw.rtcSyncedFromGps,
    (unsigned long)sGpsLastReadError.load(),(unsigned long)sGpsLastReadMs.load(),round_i2c_gnss_status());
}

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
  if(sGpsTrace.load()) Serial.printf("[GPS NMEA] %s\n",line);
  if (line[0] != '$') { ++sGpsBadChecksum; return; }
  const char *star = strchr(line, '*');
  if (!star || strlen(star + 1) != 2) { ++sGpsBadChecksum; return; }
  uint8_t sum = 0;
  for (const char *c = line + 1; c < star; c++) sum ^= (uint8_t)*c;
  char *end = nullptr;
  unsigned long expected = strtoul(star + 1, &end, 16);
  if (*end || expected != sum) { ++sGpsBadChecksum; return; }
  ++sGpsValid;sGpsLastValidMs.store(millis());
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

      gHw.gpsFixMs = millis();
      if (gCfg.appMode != 1) return;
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

enum class GpsIoResult { Ok, Busy, WriteError, ReadError };

static GpsIoResult gpsReadRegister(uint16_t offset, uint8_t *bytes, size_t count) {
  // LC76G needs turnaround time after a response before accepting another command.
  // Wait outside the shared-bus lock so touch and telemetry remain responsive.
  vTaskDelay(pdMS_TO_TICKS(10));
  if(!i2cLock(40)) return GpsIoResult::Busy;
  const uint8_t command[]={uint8_t(offset),uint8_t(offset>>8),0x51,0xaa,
                           uint8_t(count),uint8_t(count>>8),0,0};
  Wire.beginTransmission(I2C_ADDR_LC76G_W);Wire.write(command,sizeof(command));
  uint8_t error=Wire.endTransmission();
  size_t got=0;
  esp_err_t readError=ESP_OK;
  if(!error) {
    // A split-address response belongs to its command; other peripherals must not interleave.
    vTaskDelay(pdMS_TO_TICKS(10));
    uint32_t started=millis();
    // GNSS may stretch the clock; use a per-device wait without slowing other Wire callers.
    readError=i2cRead(0,I2C_ADDR_LC76G_R,bytes,count,500,&got);
    sGpsLastReadError.store(readError);sGpsLastReadMs.store(millis()-started);
  }
  i2cUnlock();
  if(sGpsTrace.load() && (error || got!=count))
    Serial.printf("[GPS IO] reg=%04x tx=%u got=%u want=%u read_error=%d read_ms=%lu\n",
      offset,error,(unsigned)got,(unsigned)count,readError,(unsigned long)sGpsLastReadMs.load());
  return error?GpsIoResult::WriteError:(!readError && got==count)?GpsIoResult::Ok:GpsIoResult::ReadError;
}

static void gpsResetModule() {
  uint8_t output=0;
  bool asserted=false,released=false;
  if(gHw.tcaOk && i2cLock(40)) {
    Wire.beginTransmission(I2C_ADDR_TCA9554);Wire.write(0x01);
    if(Wire.endTransmission(false)==0 && Wire.requestFrom((uint8_t)I2C_ADDR_TCA9554,(size_t)1)==1) {
      output=Wire.read();Wire.beginTransmission(I2C_ADDR_TCA9554);
      Wire.write(0x01);Wire.write(output & ~(1<<EXIO_GPS_RST));
      if(Wire.endTransmission()==0) {
        Wire.beginTransmission(I2C_ADDR_TCA9554);Wire.write(0x03);
        Wire.write((uint8_t)~(1<<EXIO_GPS_RST));asserted=Wire.endTransmission()==0;
      }
    }
    // LC76G requires >=100ms low. Retain the lock until release so other callers
    // cannot prevent deassertion; this runs only at startup or on explicit reset.
    if(asserted) vTaskDelay(pdMS_TO_TICKS(120));
    Wire.beginTransmission(I2C_ADDR_TCA9554);Wire.write(0x03);Wire.write(0xff);
    released=Wire.endTransmission()==0;
    // The module can pulse SDA while starting. Keep other I2C users out until boot settles.
    if(asserted && released) vTaskDelay(pdMS_TO_TICKS(1500));
    i2cUnlock();
  }
  Serial.printf("[GPS] module reset asserted=%d released=%d low_ms=%d settle_ms=%d\n",asserted,released,asserted?120:0,asserted&&released?1500:0);
}

static void gpsInit() {
  gpsResetModule();
  uint8_t length[4]={};
  GpsIoResult result=gpsReadRegister(8,length,sizeof(length));
  Serial.printf("[GPS] init result=%d clock=%lu read_error=%lu\n",int(result),(unsigned long)Wire.getClock(),(unsigned long)sGpsLastReadError.load());
}

static void gpsTask(void *) {
  static char nmeaLine[128];
  int linePos=0;
  vTaskDelay(pdMS_TO_TICKS(600));
  for(;;) {
    if(sGpsResetPending.load()) {
      sGpsResetReady.store(true);
      while(sGpsResetPending.load()) vTaskDelay(pdMS_TO_TICKS(10));
      sGpsResetReady.store(false);
      linePos=0;if(sNmeaQ) xQueueReset(sNmeaQ);
    }
    ++sGpsPolls;
    uint8_t lengthBytes[4]={};
    GpsIoResult result=gpsReadRegister(0x0008,lengthBytes,sizeof(lengthBytes));
    if(result!=GpsIoResult::Ok) {
      if(result==GpsIoResult::WriteError) ++sGpsTxErrors;
      else if(result==GpsIoResult::ReadError) ++sGpsLenErrors;
      vTaskDelay(pdMS_TO_TICKS(1000));continue;
    }
    gHw.gpsOk=true;
    uint32_t available=(uint32_t)lengthBytes[0]|((uint32_t)lengthBytes[1]<<8)|
                        ((uint32_t)lengthBytes[2]<<16)|((uint32_t)lengthBytes[3]<<24);
    sGpsReadLength.store(available);
    if(!available) { vTaskDelay(pdMS_TO_TICKS(200));continue; }
    // Bound each complete read to Wire's buffer and keep shared-bus occupancy short.
    uint8_t bytes[128];
    size_t count=min(available,(uint32_t)sizeof(bytes));
    result=gpsReadRegister(0x2000,bytes,count);
    if(result!=GpsIoResult::Ok) {
      ++sGpsDataErrors;vTaskDelay(pdMS_TO_TICKS(1000));continue;
    }
    sGpsBytes.fetch_add(count);sGpsLastRxMs.store(millis());
    if(sGpsTrace.load()) {
      static uint32_t lastHead=0;
      if(millis()-lastHead>=1000) {
        Serial.printf("[GPS DATA] pending=%lu got=%u head=",(unsigned long)available,(unsigned)count);
        for(size_t i=0;i<min(count,(size_t)24);++i) Serial.printf("%02x",bytes[i]);
        Serial.println();lastHead=millis();
      }
    }
    for(size_t i=0;i<count;++i) {
      char c=bytes[i];
      if(c=='\r') continue;
      if(c=='\n') {
        nmeaLine[linePos]='\0';
        if(linePos>6 && sNmeaQ) {
          if(xQueueSend(sNmeaQ,nmeaLine,0)==pdTRUE) ++sGpsQueued;
          else ++sGpsDropped;
        }
        linePos=0;
      } else if(linePos<(int)sizeof(nmeaLine)-1) nmeaLine[linePos++]=c;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ============================================================================
// ES8311 + NS4150B PCM AUDIO SYNTH (Verified Waveshare 1.75 BCLK-derived init)
// ============================================================================
static constexpr int AUDIO_SR = AUDIO_SAMPLE_RATE;
static_assert(AUDIO_CLIP_COUNT == SFX_COUNT, "Audio clip order must match SfxId");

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
  esW(0x01, 0x3F); // Use the wired 256fs MCLK, matching the vendor ES8311 coefficient table.
  esW(0x02, 0x00); esW(0x03, 0x10); esW(0x04, 0x10);
  esW(0x05, 0x00); esW(0x06, 0x03); esW(0x07, 0x00); esW(0x08, 0xFF);
  esW(0x32, 0xBF);
  { uint8_t r = esR(0x31); r &= 0x9F; esW(0x31, r); }
  return true;
}

static void updatePaPin() {
  static int last = -1;
  bool hold = (int32_t)(sAmpHoldUntil - millis()) > 0;
  int want = (sAudioReady && sAudioVolume.load() > 0 && hold) ? HIGH : LOW;
  if (want != last) {
    last = want;
    if (want == HIGH) sAmpOnAt = millis();
    digitalWrite(AUDIO_PA, want);
  }
}

static float volGain() {
  static const float kG[4] = {0.0f, 0.28f, 0.58f, 0.95f};
  return kG[sAudioVolume.load() % 4];
}

static int16_t sPcmBuf[256 * 2];

static bool writeStereo(int count) {
  const uint8_t *bytes = (const uint8_t *)sPcmBuf;
  size_t size = count * 4, written = 0;
  while (written < size) {
    size_t n = sI2s.write(bytes + written, size - written);
    if (!n) { ++sAudioWriteErrors; return false; }
    written += n;
  }
  return true;
}

static void playClip(const AudioClip &clip) {
  int16_t last = 0;
  for (uint32_t offset = 0; offset < clip.count;) {
    if (sPlayingGeneration != sAudioGeneration.load() || !sAudioVolume.load()) {
      // Bring an interrupted clip to zero before its queued DMA tail reaches the DAC.
      for (int i = 0; i < 240; ++i) sPcmBuf[i*2] = sPcmBuf[i*2+1] = last * (239-i) / 239;
      writeStereo(240);
      return;
    }
    int n = min(256UL, clip.count - offset);
    float gain = volGain();
    for (int i = 0; i < n; ++i) {
      last = (int16_t)(clip.samples[offset + i] * gain);
      sPcmBuf[i*2] = sPcmBuf[i*2+1] = last;
    }
    if (!writeStereo(n)) return;
    offset += n;
  }
}

static void audioTask(void *) {
  AudioEvent event;
  for (;;) {
    if (xQueueReceive(sAudioQ, &event, pdMS_TO_TICKS(50)) == pdTRUE) {
      uint32_t maxAge = event.id <= SFX_BACK ? 150 : 220;
      if (event.generation != sAudioGeneration.load() || millis() - event.queuedAt > maxAge || !sAudioVolume.load()) {
        ++sAudioDropped;
        continue;
      }
      sPlayingGeneration = event.generation;
      sAmpHoldUntil = millis() + 3500;
      updatePaPin();
      int32_t since = (int32_t)(millis() - sAmpOnAt);
      if (since >= 0 && since < 48) vTaskDelay(pdMS_TO_TICKS(48 - since));
      playClip(kAudioClips[event.id]);
      ++sAudioPlayed;
    }
    updatePaPin();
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
  sAudioVolume.store(gCfg.volume);
  sAudioQ = xQueueCreate(3, sizeof(AudioEvent));
  uint32_t pcmBytes = 0;
  for (const AudioClip &clip : kAudioClips) pcmBytes += clip.count * sizeof(int16_t);
  Serial.printf("[AUDIO] PCM %luHz 16bit clips=%u flash=%luB MCLK=%luHz\n",
                (unsigned long)AUDIO_SAMPLE_RATE, AUDIO_CLIP_COUNT, (unsigned long)pcmBytes,
                (unsigned long)AUDIO_SAMPLE_RATE * 256);
  xTaskCreatePinnedToCore(audioTask, "audio", 6144, nullptr, 1, nullptr, 0);
}

void audioPlay(SfxId id) {
  if (!sAudioReady || gCfg.volume == 0 || !sAudioQ) return;
  AudioEvent event = {(uint8_t)id, millis(), sAudioGeneration.load()};
  if (xQueueSend(sAudioQ, &event, 0) != pdTRUE) ++sAudioDropped;
}

void audioApplyVolume() {
  sAudioVolume.store(gCfg.volume);
}

void audioStop() {
  ++sAudioGeneration;
  if (sAudioQ) xQueueReset(sAudioQ);
}

void audioPrintStatus() {
  Serial.printf("[AUDIO] rate=%lu volume=%u played=%lu dropped=%lu write_errors=%lu\n",
                (unsigned long)AUDIO_SAMPLE_RATE, sAudioVolume.load(), (unsigned long)sAudioPlayed.load(),
                (unsigned long)sAudioDropped.load(), (unsigned long)sAudioWriteErrors.load());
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
  sNmeaQ = xQueueCreate(16, 128);
  xTaskCreatePinnedToCore(gpsTask, "lc76g", 4096, nullptr, 1, nullptr, 0);
}

void hwPoll(float dt, bool uiBusy) {
  // Reinitialization and its first exchange use the same owner as shared-bus startup.
  if(sGpsResetPending.load() && sGpsResetReady.load()) {
    gpsInit();
    sGpsResetPending.store(false);
  }
  uint32_t now = millis();
  // Publish GNSS, breadcrumb and SD updates on the UI thread to avoid torn track reads.
  char sentence[128];
  for (int i = 0; i < 6 && sNmeaQ && xQueueReceive(sNmeaQ, sentence, 0) == pdTRUE; ++i)
    parseNmeaSentence(sentence);
  now = millis();
  if (gHw.gpsFix && now - gHw.gpsFixMs > 5000) gHw.gpsFix = false;

  // 1. Poll AXP2101 telemetry every 1.5s
  if (gHw.pmuOk && (now - sLastPmuPoll >= 1500)) {
    sLastPmuPoll = now;
    if (i2cLock(uiBusy ? 0 : 15)) {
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
    float imuDt = (now - sLastImuPoll) / 1000.0f;
    sLastImuPoll = now;
    float ax = 0, ay = 0, az = 1.0f;
    bool got = false;
    if (i2cLock(uiBusy ? 0 : 10)) {
      got = qmiReadAccelDirect(ax, ay, az);
      i2cUnlock();
    }
    if (got) {
      float dx = ax - gCfg.imuZeroX;
      float dy = ay - gCfg.imuZeroY;
      // Exponential smoothing to reject engine vibration while keeping crisp G response
      float alpha = min(1.0f, imuDt * 12.0f);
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

bool hwPwrShortPressed(bool uiBusy) {
  if (!gHw.tcaOk) return false;
  static uint32_t sLastCheck = 0;
  static uint32_t pressedAt = 0;
  static bool pressed = false;
  uint32_t now = millis();
  if (now - sLastCheck < 20) return false;
  sLastCheck = now;
  bool hit = false;
  if (i2cLock(uiBusy ? 0 : 10)) {
    // SYS_OUT on EXIO4 is active high; a failed read must never generate a key event.
    Wire.beginTransmission(I2C_ADDR_TCA9554);
    Wire.write(0x00);
    if (Wire.endTransmission(false) == 0 &&
        Wire.requestFrom((uint8_t)I2C_ADDR_TCA9554, (uint8_t)1) == 1) {
      bool down = (Wire.read() & (1 << EXIO_PWR_BTN)) != 0;
      if (down && !pressed) pressedAt = now;
      if (!down && pressed) hit = now - pressedAt >= 30 && now - pressedAt < 1200;
      pressed = down;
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
  if (sGpxOpen && sGpxFile) {
    sGpxFile.print("</trkseg></trk></gpx>\n");
    sGpxFile.close();
  }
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
