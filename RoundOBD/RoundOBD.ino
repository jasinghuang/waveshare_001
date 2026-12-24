// RoundOBD — Dual-Mode Firmware (Car BLE OBD-II × Outdoor Hike)
// Target: Waveshare ESP32-S3-Touch-AMOLED-1.75-G (SKU 31264, 466x466 CO5300, 376 PPI)
// Flash:  ./RoundOBD/flash.sh

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <Arduino_GFX_Library.h>
#include <TouchDrvCSTXXX.hpp>
#include <utility>

#include "pin_config.h"
#include "hw_sys.h"
#include "ble_obd.h"
#include "aa_fonts.h"
#include "aa_gfx.h"
#include "ui_swipe.h"
#include "sun_times.h"
#include "frame_metrics.h"
#include "touch_report.h"
#include "diagnostic_log.h"
#include "log_export.h"

// ============================================================================
// DISPLAY (CO5300 466x466 QSPI) & TOUCH (CST9217)
// ============================================================================
static RoundQspi *sBus = new RoundQspi();
static RoundDisplay *sPanel = new RoundDisplay(sBus);

static AaCanvas cv;
static SwipeFrames swipe;
static TouchDrvCST92xx sTouch;
static volatile bool sTouchIrq = false;
static void IRAM_ATTR onTouchIsr() { sTouchIrq = true; }

static constexpr int CX = 233;
static constexpr int CY = 233;
static constexpr float DEG2RAD = 0.0174532925f;
static bool sTouchEnabled=true,sTouchTrace=false;
static uint32_t sTouchPressed=0,sTouchReleased=0,sTouchInvalid=0,sTouchIdle=0;
static uint8_t sTouchRaw[15]={};

#ifdef ARDUINO
static volatile uint32_t sTeEdgeUs = 0, sTePeriodUs = 0, sTeEdges = 0;
static uint32_t sTePresentedUs = 0, sTeSyncCount = 0, sTeMisses = 0, sTeMaxLeadUs = 0;

static void IRAM_ATTR onDisplayTear() {
  uint32_t edge = micros();
  sTePeriodUs = edge - sTeEdgeUs;
  sTeEdgeUs = edge;
  ++sTeEdges;
}

static uint32_t displayRefreshStamp(uint32_t now) {
  uint32_t edge = sTeEdgeUs, period = sTePeriodUs;
  // Unsigned timestamps wrap; a just-arrived edge may be newer than the caller's timestamp.
  int32_t age = (int32_t)(now-edge);
  return period >= 10000 && period <= 23000 && age >= -100 && age <= (int32_t)(period*2) ? edge : 0;
}
#endif

static void waitDisplayRefresh() {
#ifdef ARDUINO
  uint32_t started = micros();
  if (!displayRefreshStamp(started)) { ++sTeMisses; return; }
  uint32_t budget = sTePeriodUs + 1800;
  // Start the RAM write near the blanking edge, even when preparing the frame crossed an edge.
  while (true) {
    uint32_t edge = sTeEdgeUs, now = micros();
    uint32_t age = now - edge;
    if (edge != sTePresentedUs && age <= 2000) {
      sTePresentedUs = edge;
      ++sTeSyncCount;
      sTeMaxLeadUs = max(sTeMaxLeadUs,age);
      return;
    }
    if (now-started >= budget) { ++sTeMisses; return; }
    if (age+1700 < sTePeriodUs) delay(1);
    else delayMicroseconds(60);
  }
#endif
}

static inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return AaCanvas::rgb(r, g, b); }

// ============================================================================
// UNIFIED COLOR THEMES (Car: Dieter Rams x Leica | Hike: MUJI x NITORI x IKEA)
// ============================================================================
static const Theme kCarSkins[3] = {
  { false, rgb(0,0,0), rgb(17,17,17), rgb(28,28,28), rgb(31,31,31), rgb(40,40,40),
    rgb(60,59,57), rgb(124,122,116), rgb(247,245,240), rgb(140,137,130), rgb(207,204,197),
    rgb(247,245,240), rgb(255,36,36), rgb(76,13,13), rgb(255,36,36), rgb(76,13,13),
    rgb(255,184,0), rgb(18,232,101), rgb(0,0,0), rgb(0,0,0), rgb(0,0,0),
    rgb(0,0,0), rgb(0,0,0) },
  { false, rgb(0,0,0), rgb(19,18,16), rgb(32,30,26), rgb(35,33,29), rgb(45,42,37),
    rgb(66,62,55), rgb(130,125,115), rgb(250,246,238), rgb(145,140,130), rgb(212,207,197),
    rgb(250,246,238), rgb(255,184,0), rgb(74,51,0), rgb(255,40,32), rgb(76,16,12),
    rgb(255,122,0), rgb(20,235,106), rgb(0,0,0), rgb(0,0,0), rgb(0,0,0),
    rgb(0,0,0), rgb(0,0,0) },
  { false, rgb(0,0,0), rgb(16,16,16), rgb(28,28,28), rgb(29,29,29), rgb(38,38,38),
    rgb(56,56,56), rgb(118,118,118), rgb(255,255,255), rgb(136,136,136), rgb(212,212,212),
    rgb(255,255,255), rgb(255,255,255), rgb(48,48,48), rgb(255,36,36), rgb(74,13,13),
    rgb(224,224,224), rgb(20,235,106), rgb(0,0,0), rgb(0,0,0), rgb(0,0,0),
    rgb(0,0,0), rgb(0,0,0) }
};

static const Theme kHikeThemes[2] = {
  { true, rgb(244,239,230), rgb(251,248,242), rgb(234,225,210), rgb(223,214,199), rgb(210,198,180),
    rgb(194,182,163), rgb(138,126,110), rgb(43,37,31), rgb(122,111,97), rgb(76,67,57),
    rgb(43,37,31), rgb(200,91,50), rgb(242,222,213), rgb(198,61,48), rgb(245,220,216),
    rgb(212,141,31), rgb(70,115,78), rgb(227,217,199), rgb(220,227,218), rgb(230,220,203),
    rgb(234,225,210), rgb(251,248,242) },
  { false, rgb(22,19,16), rgb(34,29,24), rgb(47,40,33), rgb(48,41,34), rgb(65,56,46),
    rgb(80,69,57), rgb(148,135,118), rgb(243,236,224), rgb(166,154,136), rgb(223,214,198),
    rgb(243,236,224), rgb(224,109,59), rgb(74,35,18), rgb(223,85,73), rgb(76,26,21),
    rgb(232,180,76), rgb(120,184,114), rgb(38,32,26), rgb(33,39,32), rgb(41,35,29),
    rgb(33,28,23), rgb(251,248,242) }
};

static const Theme &activeTheme() {
  return (gCfg.appMode == 1) ? kHikeThemes[gCfg.hikeTheme % 2] : kCarSkins[gCfg.carSkin % 3];
}

// ============================================================================
// SCREEN IDS, LIST CONSTANTS & DEMO TRAIL
// ============================================================================
static const ScreenId kCarScreens[]  = { SCR_CLOCK, SCR_DIGITAL, SCR_ANALOG, SCR_RPM, SCR_DRAG, SCR_CHRONO, SCR_GMETER, SCR_OBD };
static const int kCarScreenCount     = sizeof(kCarScreens) / sizeof(kCarScreens[0]);
static const ScreenId kHikeScreens[] = { SCR_CLOCK, SCR_HIKE_NAV, SCR_HIKE_ALT, SCR_CHRONO, SCR_HIKE_SOS };
static const int kHikeScreenCount    = sizeof(kHikeScreens) / sizeof(kHikeScreens[0]);

enum SetupSub : uint8_t { SUB_NONE = 0, SUB_BLE = 1, SUB_HWCHECK = 2 };
enum class TouchGesture : uint8_t { Pending, Page, Scroll, OpenSetup, CloseSetup, Back, Ignore };
enum DragPhase : uint8_t { DRAG_WARN = 0, DRAG_SELECT, DRAG_STAGING, DRAG_ARMED, DRAG_RUN, DRAG_DONE };

// Exact 3-row unboxed hairline list geometry matching approved browser prototype
static constexpr int LIST_TOP       = 96;
static constexpr int SETUP_LIST_TOP = 102;
static constexpr int LIST_BOT       = 420;
static constexpr int LIST_VIEW_H    = LIST_BOT - LIST_TOP;
static constexpr int SETUP_VIEW_H   = LIST_BOT - SETUP_LIST_TOP;
static constexpr int OBD_ROW_H      = 108;
static constexpr int SETUP_ROW_H    = 106;

// Built-in scenic demonstration ridge trail (used when indoors without GPS fix)
struct DemoTrailPt { float x, y, alt; const char *name; };
static const DemoTrailPt kDemoTrail[] = {
  {0, 0, 1840, "停车点"},
  {25, 85, 1862, nullptr},
  {80, 155, 1890, nullptr},
  {42, 240, 1925, nullptr},
  {-35, 310, 1960, nullptr},
  {-18, 405, 2002, nullptr},
  {55, 470, 2045, nullptr},
  {140, 520, 2090, "水源"},
  {185, 605, 2135, nullptr},
  {130, 690, 2178, nullptr},
  {65, 765, 2220, nullptr},
  {95, 860, 2265, nullptr},
  {180, 925, 2305, nullptr},
  {245, 1005, 2345, "垭口"},
  {210, 1105, 2390, nullptr},
  {145, 1185, 2438, nullptr},
  {190, 1280, 2485, nullptr},
  {275, 1345, 2530, nullptr},
  {330, 1435, 2582, nullptr},
  {285, 1530, 2630, nullptr},
  {250, 1625, 2680, "山顶"},
};
static constexpr int kDemoTrailN = sizeof(kDemoTrail) / sizeof(kDemoTrail[0]);
static const int kHikeScales[4] = { 150, 300, 600, 1200 };

// SOS is one prosign. Leave one unit between elements and seven between repetitions.
static constexpr uint32_t kSosUnitMs = 220;
static constexpr uint8_t kSosUnits[] = {1,1,1,1,1,1,3,1,3,1,3,1,1,1,1,1,1,7};
static constexpr int kSosSteps = sizeof(kSosUnits);
static constexpr uint32_t kSosCycleMs = 30*kSosUnitMs;

struct AppState {
  ScreenId screen = SCR_CLOCK;
  SetupSub setupSub = SUB_NONE;
  bool screenOff = false;
  uint32_t lastActivityMs = 0;

  // Live / Demo telemetry
  float speedKmh = 0.0f;
  float rpm = 820.0f;
  float displayRpm = 820.0f;
  float coolantC = 90.0f;
  int   gear = 1;
  int   prevGear = 1;
  float demoPhase = 0.0f;

  // Drag mode
  DragPhase dragPhase = DRAG_WARN;
  bool dragTreeMode = true;
  float stageTimer = 0.0f;
  float stageHoldDur = 1.4f;
  int stageStep = 0;
  uint32_t lightsOutAt = 0;
  float dragTime = 0.0f;
  uint32_t dragStartMs = 0;
  uint32_t lastSpeedMs = 0;
  float lastSpeed = 0;
  float split60 = 0.0f;
  float split100 = 0.0f;
  float split120 = 0.0f;
  float dragPeakG = 0.0f;
  int perfectShifts = 0;
  int totalShifts = 0;
  char calloutText[24] = "";
  uint16_t calloutCol = 0;
  uint32_t calloutUntil = 0;

  // Chrono
  bool swRunning = false;
  uint32_t swStartMs = 0;
  uint32_t swAccumMs = 0;
  bool swHoldActive = false;
  bool swHoldLocked = false;
  uint32_t swHoldStart = 0;
  bool swDidLongReset = false;
  uint32_t swResetNoticeUntil = 0;

  // G-Meter trail
  float gTrailX[12] = {};
  float gTrailY[12] = {};
  int gTrailCount = 0;
  uint32_t gTrailLastMs = 0;

  // Scrollable lists (OBD Diagnostics, Setup, Hardware Self-Test)
  float obdScroll = 0.0f, obdVel = 0.0f;
  float setupScroll = 0.0f, setupVel = 0.0f;
  float hwScroll = 0.0f, hwVel = 0.0f;

  // Outdoor Hike runtime
  int hikeScaleIdx = 1; // 300m
  bool hikeTrackBack = false;
  int hikeReturnCount = 0;
  float hikeOffM = 0, hikeReturnM = 0;
  uint32_t lastNavCheck = 0;
  float demoHikeProg = 7.4f; // near 水源 -> 垭口
  float hikeHeading = 0.25f;
  bool sosActive = false;
  int sosStepIdx = 0;
  uint32_t sosStartedMs = 0, sosPulseMs = 0;
  bool sosHasPulse = false;
  char hikeToast[28] = "";
  uint16_t hikeToastCol = 0;
  uint32_t hikeToastUntil = 0;

  // Touch gesture state
  bool touchDown = false;
  bool wakeTouch = false;
  bool ignoreTouch = false;
  int tStartX = 0, tStartY = 0, tLastX = 0, tLastY = 0;
  uint32_t touchStartedMs = 0, tLastMoveMs = 0;
  TouchGesture gesture = TouchGesture::Pending;
  bool moved = false;
  bool tapBlocked = false;
  ScreenId setupReturn = SCR_CLOCK;

  // Physical BOOT button state
  bool bootDown = false;
  bool bootWakeOnly = false;
  uint32_t bootDownMs = 0;
  bool bootFired5s = false;
  bool bootFired10s = false;
} gApp;

// ============================================================================
// TELEMETRY & CONFIG HELPERS
// ============================================================================
static const AaFont &uiFont34() { return gCfg.appMode == 1 ? font_hike_34 : font_zh_34; }
static const AaFont &uiFont26() { return gCfg.appMode == 1 ? font_hike_26 : font_zh_26; }
static const AaFont &uiFont20() { return gCfg.appMode == 1 ? font_hike_20 : font_zh_20; }

static int getMaxRpm() {
  static const int kScales[3] = { 8000, 7000, 6000 };
  return kScales[gCfg.rpmScaleIdx % 3];
}
static int getRedlineRpm() {
  const int limits[] = {0, 5500, 6000, 6500, 7000};
  int selected = limits[gCfg.shiftWarnIdx % 5];
  return selected ? min(selected, getMaxRpm()) : (int)(getMaxRpm() * 0.85f);
}
static int getShiftLow()   { return (int)(getMaxRpm() * 0.72f); }
static int getShiftHigh()  { return (int)(getMaxRpm() * 0.84f); }
static int getSpeedWarnLimit() {
  const int limits[] = {120, 100, 140, 0};
  return limits[gCfg.speedWarnIdx % 4];
}

static bool obdLive() {
  return gObd.connected && gObd.speedMs && gObd.rpmMs &&
         millis() - gObd.speedMs < 2000 && millis() - gObd.rpmMs < 2000;
}

static bool obdDtcLive() {
  return gObd.connected && gObd.rowUpdatedMs[0];
}

static bool hikeDemo() {
  return gCfg.demoMode && !gHw.gpsFix && gCrumbCount == 0;
}

static bool getSunMinutes(int year, int month, int day, int &rise, int &set) {
  if (hikeDemo()) { rise = 370; set = 1100; return true; }
  if (!gHw.gpsFix && !gOriginSet) { rise = set = -1; return false; }
  static int key = 0, cachedRise = -1, cachedSet = -1;
  static double cachedLat = 999, cachedLon = 999;
  int dateKey = (year*10000 + month*100 + day)*32 + gCfg.tzOffset + 12;
  if (key != dateKey || fabs(gHw.lat - cachedLat) > 0.01 || fabs(gHw.lon - cachedLon) > 0.01) {
    key = dateKey; cachedLat = gHw.lat; cachedLon = gHw.lon;
    calculateSunTimes(year, month, day, cachedLat, cachedLon, gCfg.tzOffset, cachedRise, cachedSet);
  }
  rise = cachedRise; set = cachedSet;
  return rise >= 0 && set >= 0;
}

static void getDriveBadge(const Theme &t, char *outMain, const char *&outSub, uint16_t &outCol) {
  bool avail = obdLive() || (gCfg.demoMode && !gObd.connected);
  if (!avail) {
    strcpy(outMain, "--"); outSub = "挡位"; outCol = t.muted; return;
  }
  if (gCfg.driveMode == 2) {
    if (gObd.evActive || gApp.rpm < 300.0f) { strcpy(outMain, "EV"); outSub = "纯电"; outCol = t.go; }
    else { strcpy(outMain, "HEV"); outSub = "混动"; outCol = t.bone; }
    return;
  }
  if (gApp.speedKmh < 1.5f) {
    strcpy(outMain, "N"); outSub = "空挡"; outCol = t.muted;
  } else {
    snprintf(outMain, 8, "G%d", constrain(gApp.gear, 1, 6));
    outSub = (gCfg.driveMode == 1) ? "手动" : "挡位";
    outCol = (gApp.displayRpm >= getShiftLow()) ? t.amber : t.bone;
  }
}

static void applyHardwareRotation() {
  // 0° and 180° run at ZERO CPU overhead using CO5300 hardware MADCTL flip
  uint8_t rot = gCfg.rotation & 3;
  if (rot == 2) sPanel->setRotation(2);
  else sPanel->setRotation(0);

  // Align CST9217 touch coordinates with active rotation (native 0° is 180° inverted)
  if (!gHw.touchOk) return;
  if (rot == 0)      { sTouch.setSwapXY(false); sTouch.setMirrorXY(true, true); }
  else if (rot == 1) { sTouch.setSwapXY(true);  sTouch.setMirrorXY(true, false); }
  else if (rot == 2) { sTouch.setSwapXY(false); sTouch.setMirrorXY(false, false); }
  else               { sTouch.setSwapXY(true);  sTouch.setMirrorXY(false, true); }
}

static void wakeScreen() {
  gApp.lastActivityMs = millis();
  if (gApp.screenOff) {
    gApp.screenOff = false;
    cv.invalidatePanel();
    sPanel->displayOn();
    sPanel->setBrightness(hwBrightnessValue());
  }
}

static void sleepScreen() {
  if (!gApp.screenOff) {
    gApp.screenOff = true;
    sPanel->setBrightness(0);
    sPanel->displayOff();
  }
}

static void goToScreen(ScreenId target) {
  ScreenId prev = gApp.screen;
  if (target != prev && swipe.active) {
    swipe.active = swipe.settling = false;
    cv.invalidatePanel();
  }
  if (target != prev) diagnosticLog("PAGE", "from=%u to=%u mode=%u",prev,target,gCfg.appMode);
  gApp.screen = target;
  if (target != SCR_SETUP) gApp.setupSub = SUB_NONE;
  if (target == SCR_DRAG && prev != SCR_DRAG && gApp.dragPhase != DRAG_RUN && gApp.dragPhase != DRAG_STAGING) {
    gApp.dragPhase = DRAG_WARN;
  }
}

static void setSos(bool enabled, uint32_t now) {
  audioStop();
  gApp.sosActive = enabled;
  gApp.sosStepIdx = 0;
  gApp.sosStartedMs = gApp.lastActivityMs = now;
  gApp.sosHasPulse = false;
  if (enabled) {
    wakeScreen();
    goToScreen(SCR_HIKE_SOS);
  } else {
    audioPlay(SFX_BACK);
  }
}

static void updateSos(uint32_t now) {
  uint32_t phase = (now-gApp.sosStartedMs) % kSosCycleMs;
  int step = 0;
  while (step < kSosSteps-1 && phase >= kSosUnits[step]*kSosUnitMs)
    phase -= kSosUnits[step++]*kSosUnitMs;
  gApp.sosStepIdx = step;
  uint32_t pulse = now-phase;
  if (!(step & 1) && (!gApp.sosHasPulse || gApp.sosPulseMs != pulse)) {
    gApp.sosHasPulse = true;
    gApp.sosPulseMs = pulse;
    if (phase < 65) audioPlay(kSosUnits[step] == 3 ? SFX_SOS_DASH : SFX_SOS_DOT);
  }
}

static ScreenId adjacentScreen(int delta) {
  const ScreenId *list = (gCfg.appMode == 1) ? kHikeScreens : kCarScreens;
  int count = (gCfg.appMode == 1) ? kHikeScreenCount : kCarScreenCount;
  int idx = 0;
  for (int i = 0; i < count; i++) if (list[i] == gApp.screen) { idx = i; break; }
  return list[(idx + delta + count) % count];
}

static void setAppMode(uint8_t mode) {
  swipe.active = swipe.settling = false;
  gCfg.appMode = mode ? 1 : 0;
  cfgSave();
  gApp.setupScroll = 0;
  gApp.setupSub = SUB_NONE;
  gApp.sosActive = false;
  audioStop();
  gApp.screen = (gCfg.appMode == 1) ? SCR_HIKE_NAV : SCR_CLOCK;
  audioPlay(SFX_OK);
}

// ============================================================================
// SHARED DRAWING HELPERS
// ============================================================================
static inline void polarPt(float cx, float cy, float r, float deg, float &ox, float &oy) {
  float rad = deg * DEG2RAD;
  ox = cx + cosf(rad) * r;
  oy = cy + sinf(rad) * r;
}

static void drawMark(float cy, float deg, float r0, float r1, float w, uint16_t col) {
  float x0, y0, x1, y1;
  polarPt(CX, cy, r0, deg, x0, y0);
  polarPt(CX, cy, r1, deg, x1, y1);
  cv.drawThickLine(x0, y0, x1, y1, w, col, false);
}

static void drawArcScrollbar(const Theme &t, float scroll, float maxScroll) {
  if (maxScroll <= 1.0f) return;
  cv.drawThickArc(CX, CY, 218, -28.0f, 28.0f, 3.0f, t.rim, true);
  float frac = constrain(scroll / maxScroll, 0.0f, 1.0f);
  float t0 = -28.0f + frac * (56.0f - 16.0f);
  cv.drawThickArc(CX, CY, 218, t0, t0 + 16.0f, 3.6f, t.tickMid, true);
}

static void drawPageDots(const Theme &t) {
  if (gApp.screen == SCR_SETUP) return;
  const ScreenId *list = (gCfg.appMode == 1) ? kHikeScreens : kCarScreens;
  int count = (gCfg.appMode == 1) ? kHikeScreenCount : kCarScreenCount;
  int cur = 0;
  for (int i = 0; i < count; i++) if (list[i] == gApp.screen) { cur = i; break; }
  if (gApp.screen == SCR_CLOCK && !swipe.active) return;
  if (gApp.screen == SCR_HIKE_SOS && gApp.sosActive) return;
  float gap = 9.0f;
  float sx = CX - ((count - 1) * gap) * 0.5f;
  for (int i = 0; i < count; i++) {
    bool act = (i == cur);
    cv.fillCircle(sx + i * gap, 444.0f, act ? 2.5f : 1.4f, act ? t.signal : t.tickDim);
  }
}

static void drawHaloArc(float cy, float radius, float start, float end, float width,
                        uint16_t color, bool roundCap = false) {
  // Narrow translucent strokes approximate the prototype's glow without a full-frame blur.
  cv.drawThickArc(CX, cy, radius, start, end, width + 10, color, roundCap, 3);
  cv.drawThickArc(CX, cy, radius, start, end, width + 5, color, roundCap, 6);
  cv.drawThickArc(CX, cy, radius, start, end, width, color, roundCap);
}

static void drawTinySun(float x, float y, float r, uint16_t col) {
  cv.fillCircle(x, y, r, col);
  for (int i = 0; i < 8; i++) {
    float a = i * 45.0f * DEG2RAD;
    cv.drawThickLine(x + cosf(a) * (r + 2.5f), y + sinf(a) * (r + 2.5f),
                     x + cosf(a) * (r + 5.2f), y + sinf(a) * (r + 5.2f), 1.8f, col, true);
  }
}

static void drawTinyMoon(float x, float y, float r, uint16_t col, uint16_t bgCol) {
  cv.fillCircle(x, y, r, col);
  cv.fillCircle(x + r * 0.45f, y - r * 0.25f, r * 0.85f, bgCol);
}

static void drawTinyPine(float x, float y, uint16_t col) {
  cv.drawThickLine(x, y, x, y - 4, 2.0f, col, true);
  cv.fillTriangle(x, y - 16, x - 6, y - 7, x + 6, y - 7, col);
  cv.fillTriangle(x, y - 11, x - 7.5f, y - 3, x + 7.5f, y - 3, col);
}

static void drawLimitedText(AaCanvas &canvas, const char *text, int x, int y, int width,
                            const AaFont &font, uint16_t color, int align) {
  if (canvas.measureText(text,font) <= width) {
    canvas.drawText(text,x,y,font,color,align);
    return;
  }
  // Reserve the continuation mark before copying whole UTF-8 glyphs.
  const char *suffix = strstr(text," ›") ? "... ›" : "...";
  int remaining = width - canvas.measureText(suffix,font);
  char label[64];
  const char *end = text;
  while (*end) {
    const char *next = end;
    const AaGlyph *glyph = canvas.findGlyph(font,canvas.nextUtf8(next));
    int advance = glyph ? glyph->advW : 0;
    if (advance > remaining || size_t(next-text)+strlen(suffix)>=sizeof(label)) break;
    end = next;
    remaining -= advance;
  }
  size_t length = end-text;
  memcpy(label,text,length);
  strcpy(label+length,suffix);
  canvas.drawText(label,x,y,font,color,align);
}

// Reserve space for the label before selecting the largest value font that fits.
static void drawAutoFitRight(AaCanvas &canvas, const char *str, int xR, int cy, int maxW, uint16_t col) {
  if (canvas.measureText(str, uiFont34()) <= maxW) {
    canvas.drawText(str, xR, cy, uiFont34(), col, 1);
  } else if (canvas.measureText(str, uiFont26()) <= maxW) {
    canvas.drawText(str, xR, cy, uiFont26(), col, 1);
  } else {
    drawLimitedText(canvas,str,xR,cy,maxW,uiFont20(),col,1);
  }
}


// ============================================================================
// 00A. CAR CLOCK (3 Master Watchfaces: BOLD / BRAUN / VIGNELLI)
// ============================================================================
static void drawDialCarClock(const Theme &t) {
  int yr, mon, day, wday, hr, mn, sec;
  hwGetLocalTime(yr, mon, day, wday, hr, mn, sec);
  char hh[4], mm[4], dateStr[24];
  snprintf(hh, sizeof(hh), "%02d", hr);
  snprintf(mm, sizeof(mm), "%02d", mn);
  static const char *kDays[7] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
  static const char *kMons[12] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
  snprintf(dateStr, sizeof(dateStr), "%s %02d %s", kDays[wday % 7], day, kMons[(mon - 1) % 12]);

  int face = gCfg.carClockFace % 3;
  if (face == 0) {
    
    // BOLD: Stacked 152px Rubik + Leica red dot & rule
    cv.fillCircle(CX, 40, 4.0f, t.signal);
    cv.drawText(hh, CX, 144, font_rubik_152, t.bone, 0);
    cv.drawThickLine(CX - 22, 230, CX + 22, 230, 5.0f, t.signal, true);
    cv.drawText(mm, CX, 314, font_rubik_152, t.bone, 0);
    cv.drawText(dateStr, CX, 404, uiFont26(), t.muted, 0, 2);
    
  } else if (face == 1) {
    
    // BRAUN: Precision analog dial + 12h red triangle + 3h date window + AA tapered hands
    for (int i = 0; i < 60; i++) {
      float deg = i * 6.0f - 90.0f;
      bool maj = (i % 5 == 0);
      drawMark(CY, deg, maj ? 194 : 200, 212, maj ? 2.6f : 1.2f, maj ? t.bone : t.tickDim);
    }
    cv.fillTriangle(CX, 54, CX - 6, 44, CX + 6, 44, t.signal);
    for (int h = 1; h <= 12; h++) {
      if (h == 3) continue;
      float px, py;
      polarPt(CX, CY, 162, h * 30.0f - 90.0f, px, py);
      char hb[4]; snprintf(hb, sizeof(hb), "%d", h);
      cv.drawText(hb, (int)px, (int)py, uiFont26(), t.bone, 0);
    }
    cv.drawText("ROUNDOBD", CX, 134, uiFont20(), t.tickMid, 0, 2);
    cv.fillRoundRect(352, CY - 21, 52, 42, 6, t.surface);
    cv.drawRoundRect(352, CY - 21, 52, 42, 6, 1.5f, t.tickDim);
    char dom[4]; snprintf(dom, sizeof(dom), "%02d", day);
    cv.drawText(dom, 378, CY, uiFont26(), t.bone, 0);
    

    cv.drawTaperedHand(CX, CY, ((hr % 12) + mn / 60.0f) * 30.0f - 90.0f, 18, 114, 9.0f, 6.8f, t.bone);
    cv.drawTaperedHand(CX, CY, (mn + sec / 60.0f) * 6.0f - 90.0f, 22, 164, 5.8f, 4.8f, t.bone);
    cv.drawTaperedHand(CX, CY, sec * 6.0f - 90.0f, 34, 182, 2.6f, 2.0f, t.signal);
    cv.fillCircle(CX, CY, 9.0f, t.signal);
    cv.fillCircle(CX, CY, 3.5f, t.surface);
  } else {
    
    // VIGNELLI: Optically centered Swiss horizontal bold + Leica square + muted stone minutes
    int wH = cv.measureText(hh, font_inter_138_b);
    int wM = cv.measureText(mm, font_inter_138_l);
    int sq = 11, gap = 14;
    int sx = CX - (wH + gap + sq + gap + wM) / 2;
    cv.drawText(hh, sx, 214, font_inter_138_b, t.bone, -1);
    cv.fillRect(sx + wH + gap, 214 - sq / 2, sq, sq, t.signal);
    cv.drawText(mm, sx + wH + gap + sq + gap, 214, font_inter_138_l, t.muted, -1);
    snprintf(dateStr, sizeof(dateStr), "%s · %02d %s", kDays[wday % 7], day, kMons[(mon - 1) % 12]);
    cv.drawText(dateStr, CX, 330, uiFont26(), t.muted, 0, 2);
    
  }
}

// ============================================================================
// 00B. HIKE CLOCK (3 Bespoke Everyday Timepieces: MUJI / NITORI / IKEA)
// ============================================================================
static void drawDialHikeClock(const Theme &t) {
  int yr, mon, day, wday, hr, mn, sec, clockMs;
  hwGetLocalTime(yr, mon, day, wday, hr, mn, sec, &clockMs);
  uint32_t msNow = millis();
  int riseMin, setMin;
  bool sunKnown = getSunMinutes(yr, mon, day, riseMin, setMin);
  char hh[4], mm[4], dateStr[28];
  snprintf(hh, sizeof(hh), "%02d", hr);
  snprintf(mm, sizeof(mm), "%02d", mn);
  static const char *kWday[7] = {"周日","周一","周二","周三","周四","周五","周六"};
  snprintf(dateStr, sizeof(dateStr), "%d月%d日 · %s", mon, day, kWday[wday % 7]);

  int face = gCfg.hikeClockFace % 3;
  if (face == 0) {
    
    // 1. MUJI PARK WALL CLOCK (bold 34px numerals, 26px date, thick 4.5px sweep second hand)
    for (int i = 0; i < 60; i++) {
      float px, py;
      polarPt(CX, CY, 210, i * 6.0f - 90.0f, px, py);
      bool maj = (i % 5 == 0);
      cv.fillCircle(px, py, maj ? 4.2f : 1.8f, maj ? t.bone : t.tickDim);
    }
    for (int h = 1; h <= 12; h++) {
      float px, py;
      polarPt(CX, CY, 166, h * 30.0f - 90.0f, px, py);
      char hb[4]; snprintf(hb, sizeof(hb), "%d", h);
      cv.drawText(hb, (int)px, (int)py, uiFont34(), t.bone, 0);
    }
    cv.drawText(dateStr, CX, 312, uiFont26(), t.subText, 0);
    

    float smoothSec = sec + clockMs / 1000.0f;
    float hrDeg  = ((hr % 12) + mn / 60.0f + smoothSec / 3600.0f) * 30.0f - 90.0f;
    float minDeg = (mn + smoothSec / 60.0f) * 6.0f - 90.0f;
    float secDeg = smoothSec * 6.0f - 90.0f;

    float hx0, hy0, hx1, hy1, mx0, my0, mx1, my1, sx0, sy0, sx1, sy1, cxDot, cyDot;
    polarPt(CX, CY, -18, hrDeg, hx0, hy0);  polarPt(CX, CY, 102, hrDeg, hx1, hy1);
    polarPt(CX, CY, -22, minDeg, mx0, my0); polarPt(CX, CY, 146, minDeg, mx1, my1);
    polarPt(CX, CY, -36, secDeg, sx0, sy0); polarPt(CX, CY, 166, secDeg, sx1, sy1);
    polarPt(CX, CY, -26, secDeg, cxDot, cyDot);

    cv.drawThickLine(hx0, hy0, hx1, hy1, 10.5f, t.bone, true);
    cv.drawThickLine(mx0, my0, mx1, my1, 7.0f, t.bone, true);
    cv.drawThickLine(sx0, sy0, sx1, sy1, 4.5f, t.signal, true);
    cv.fillCircle(cxDot, cyDot, 6.5f, t.signal);
    cv.fillCircle(CX, CY, 9.0f, t.signal);
    cv.fillCircle(CX, CY, 3.5f, t.surface);

  } else if (face == 1) {
    // 2. NITORI CABIN DESK CALENDAR (balanced optical center: date -> 116px time -> lowered sunrise/sunset over mountains)
    static float farCurve[466], nearCurve[466];
    static bool curvesReady = false;
    if (!curvesReady) {
      for (int x = 0; x < 466; x++) {
        float u = x / 465.0f;
        farCurve[x]  = 318.0f - 26.0f * sinf(u * 3.14159f * 1.15f) - 16.0f * sinf(u * 6.283f * 1.2f);
        nearCurve[x] = 342.0f - 18.0f * sinf(u * 3.14159f * 1.4f + 0.4f);
      }
      curvesReady = true;
    }
    cv.fillBelowCurve(farCurve, 0, 465, 465, t.hillFar);
    cv.fillBelowCurve(nearCurve, 0, 465, 465, t.earthBand);
    drawTinyPine(76, 328, t.go);
    drawTinyPine(90, 334, t.go);
    drawTinyPine(388, 330, t.go);

    cv.drawText(dateStr, CX, 94, uiFont34(), t.go, 0);

    int wH = cv.measureText(hh, font_rubik_132);
    int wM = cv.measureText(mm, font_rubik_132);
    int gap = 28;
    int sx = CX - (wH + gap + wM) / 2;
    uint8_t colA = (uint8_t)(18 + 14 * (0.5f + 0.5f * sinf(msNow * 0.003f)));
    cv.drawText(hh, sx, 206, font_rubik_132, t.bone, -1);
    cv.fillCircle(sx + wH + gap * 0.5f, 188, 6.5f, t.signal, colA);
    cv.fillCircle(sx + wH + gap * 0.5f, 224, 6.5f, t.signal, colA);
    cv.drawText(mm, sx + wH + gap, 206, font_rubik_132, t.bone, -1);

    char sunTag[56];
    if (sunKnown) snprintf(sunTag, sizeof(sunTag), "日出 %02d:%02d · 日落 %02d:%02d", riseMin/60, riseMin%60, setMin/60, setMin%60);
    else strcpy(sunTag, "日出 --:-- · 日落 --:--");
    int tw = cv.measureText(sunTag, uiFont26());
    cv.fillRoundRect(CX - tw / 2 - 22, 318, tw + 44, 56, 28, t.surface);
    cv.drawRoundRect(CX - tw / 2 - 22, 318, tw + 44, 56, 28, 1.5f, t.hairline);
    cv.drawText(sunTag, CX, 346, uiFont26(), t.bone, 0);

  } else {
    // 3. IKEA NORDIC 24-HOUR DAYLIGHT SUNDIAL
    float ringR = 212.0f;
    auto h2d = [](float h) { return (h - 12.0f) * 15.0f - 90.0f; };
    float riseH = sunKnown ? riseMin/60.0f : 6.0f, setH = sunKnown ? setMin/60.0f : 18.0f;
    float curH = hr + mn / 60.0f + sec / 3600.0f;
    float riseDeg = h2d(riseH), setDeg = h2d(setH), curDeg = h2d(curH);

    cv.drawCircle(CX, CY, ringR, 18.0f, t.isLight ? rgb(223,215,200) : rgb(38,33,28));
    if (sunKnown) cv.drawThickArc(CX, CY, ringR, riseDeg, setDeg, 18.0f, t.amber, false, 11);
    if (sunKnown && curH > riseH && curH <= setH) {
      cv.drawThickArc(CX, CY, ringR, riseDeg, curDeg, 18.0f, t.amber, false, 26);
    } else if (sunKnown && curH > setH) {
      if (sunKnown) cv.drawThickArc(CX, CY, ringR, riseDeg, setDeg, 18.0f, t.amber, false, 18);
    }

    float px, py;
    polarPt(CX, CY, ringR, curDeg, px, py);
    bool isDay = (curH >= riseH && curH <= setH);
    cv.fillCircle(px, py, 16.0f, t.surface);
    cv.drawCircle(px, py, 16.0f, 2.0f, isDay ? t.signal : t.tickMid);
    if (isDay) drawTinySun(px, py, 5.2f, t.signal);
    else drawTinyMoon(px, py, 6.0f, t.tickMid, t.surface);

    cv.drawText("正午", CX, 62, uiFont26(), t.muted, 0);
    cv.drawText(dateStr, CX, 126, uiFont26(), t.subText, 0);
    char hm[8]; snprintf(hm, sizeof(hm), "%02d:%02d", hr, mn);
    cv.drawText(hm, CX, 224, font_rubik_124, t.bone, 0);

    int remMin = sunKnown ? setMin - (hr * 60 + mn) : 0;
    uint16_t sCol = (remMin > 0 && remMin <= 45) ? t.danger : (remMin > 0 ? t.go : t.muted);
    char sunset[24];
    if (sunKnown) snprintf(sunset, sizeof(sunset), "日落 %02d:%02d", setMin/60, setMin%60);
    else strcpy(sunset, "日落 --:--");
    cv.drawText(sunset, CX, 326, uiFont26(), sCol, 0);
    cv.drawText("子夜", CX, 396, uiFont26(), t.muted, 0);
  }
}

// ============================================================================
// 01. DIGITAL INSTRUMENT (Coolant Removed, Big 34px Ticks, Centered Gear)
// ============================================================================
static void drawDialDigital(const Theme &t) {
  bool avail = obdLive() || (gCfg.demoMode && !gObd.connected);
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm(), maxK = maxRpm / 1000;
  float start = 142.0f, span = 256.0f;
  float ratio = avail ? constrain(gApp.displayRpm / (float)maxRpm, 0.0f, 1.0f) : 0.0f;
  float redStart = (float)redRpm / (float)maxRpm;
  float curEnd = start + span * ratio;

  
  cv.drawThickArc(CX, CY, 216, start, start + span * redStart, 12.0f, t.rim, false);
  cv.drawThickArc(CX, CY, 216, start + span * redStart, start + span, 12.0f, t.dangerDim, false);

  int totalTicks = maxK * 5;
  for (int i = 0; i <= totalTicks; i++) {
    float a = start + (span * i) / (float)totalTicks;
    bool maj = (i % 5 == 0);
    bool isRed = ((float)i / totalTicks) >= redStart - 0.001f;
    uint16_t col = isRed ? t.danger : (maj ? t.tickMajor : t.tickDim);
    drawMark(CY, a, maj ? 188 : 196, 204, maj ? 3.0f : 1.3f, col);
    if (maj) {
      float px, py;
      polarPt(CX, CY, 158, a, px, py);
      char nb[4]; snprintf(nb, sizeof(nb), "%d", i / 5);
      cv.drawText(nb, (int)px, (int)py, uiFont34(), isRed ? t.danger : t.bone, 0);
    }
  }

  cv.drawText("×1000", CX, 102, uiFont20(), t.muted, 0);
  cv.drawText("km/h", CX, 274, uiFont26(), t.muted, 0);
  cv.drawThickLine(126, 304, 340, 304, 1.4f, t.hairline, false);
  

  if (avail && ratio > 0.005f) {
    float safeEnd = min(curEnd, start + span * redStart);
    bool inHigh = (gApp.displayRpm >= getShiftLow());
    uint16_t barCol = inHigh ? t.amber : t.bone;
    cv.drawThickArc(CX, CY, 216, start, safeEnd, 12.0f, barCol, false);
    if (curEnd > start + span * redStart) {
      drawHaloArc(CY, 216, start + span * redStart, curEnd, 12.5f, t.danger);
    }
    drawMark(CY, curEnd, 210, 222, 2.4f, t.bone);
  }

  if (avail) {
    char sb[8]; snprintf(sb, sizeof(sb), "%d", (int)roundf(gApp.speedKmh));
    bool over = getSpeedWarnLimit() && gApp.speedKmh >= getSpeedWarnLimit();
    const AaFont &speedFont = strlen(sb) >= 3 ? font_num_116 : font_num_144;
    cv.drawText(sb, CX, 198, speedFont, over ? t.danger : t.bone, 0);
  } else {
    cv.drawThickLine(184, 202, 222, 202, 8, t.tickDim, false);
    cv.drawThickLine(244, 202, 282, 202, 8, t.tickDim, false);
  }

  char bMain[8]; const char *bSub = ""; uint16_t bCol = t.bone;
  getDriveBadge(t, bMain, bSub, bCol);
  cv.drawText(bMain, CX, 348, font_num_52, bCol, 0);
  cv.drawText(bSub, CX, 394, uiFont26(), t.muted, 0);
}

// ============================================================================
// 02. ANALOG TACHOMETER (4:1 AA Spear Needle, Big 34px Ticks, No Coolant)
// ============================================================================
static void drawDialAnalog(const Theme &t) {
  bool avail = obdLive() || (gCfg.demoMode && !gObd.connected);
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm(), maxK = maxRpm / 1000;
  float cy = 224.0f, start = 148.0f, span = 244.0f;
  float ratio = avail ? constrain(gApp.displayRpm / (float)maxRpm, 0.0f, 1.0f) : 0.0f;
  float redStart = (float)redRpm / (float)maxRpm;
  float angle = start + span * ratio;

  
  cv.drawThickArc(CX, cy, 210, start, start + span, 1.5f, t.hairline, false);
  drawHaloArc(cy, 210, start + span * redStart, start + span, 6.5f, t.danger);

  int totalTicks = maxK * 10;
  for (int i = 0; i <= totalTicks; i++) {
    float a = start + (span * i) / (float)totalTicks;
    bool isThou = (i % 10 == 0), isHalf = (i % 5 == 0 && !isThou);
    bool isRed = ((float)i / totalTicks) >= redStart - 0.001f;
    float inner = isThou ? 182.0f : (isHalf ? 192.0f : 199.0f);
    uint16_t col = isRed ? t.danger : (isThou ? t.tickMajor : (isHalf ? t.tickMid : t.tickDim));
    drawMark(cy, a, inner, 207, isThou ? 3.2f : (isHalf ? 1.6f : 1.0f), col);
    if (isThou) {
      float px, py;
      polarPt(CX, cy, 152, a, px, py);
      char nb[4]; snprintf(nb, sizeof(nb), "%d", i / 10);
      cv.drawText(nb, (int)px, (int)py, uiFont34(), isRed ? t.danger : t.bone, 0);
    }
  }

  cv.drawText("×1000", CX, 130, uiFont20(), t.muted, 0);
  cv.drawThickLine(136, 362, 330, 362, 1.4f, t.hairline, false);
  cv.fillCircle(232, 392, 3.0f, t.tickDim);
  cv.drawText("KM/H", 286, 392, uiFont26(), t.muted, 0);
  

  if (avail) {
    char sb[8]; snprintf(sb, sizeof(sb), "%d", (int)roundf(gApp.speedKmh));
    bool over = getSpeedWarnLimit() && gApp.speedKmh >= getSpeedWarnLimit();
    cv.drawText(sb, CX, 312, font_num_84, over ? t.danger : t.bone, 0);
  } else {
    cv.drawText("--", CX, 312, font_num_84, t.muted, 0);
  }

  char bMain[8]; const char *bSub = ""; uint16_t bCol = t.bone;
  getDriveBadge(t, bMain, bSub, bCol);
  cv.drawText(bMain, 186, 392, uiFont34(), bCol, 0);

  if (avail) {
    cv.drawTaperedHand(CX, cy, angle, 30, 186, 19.5f, 12.4f, t.signal, 3);
    cv.drawTaperedHand(CX, cy, angle, 30, 186, 14.5f, 7.4f, t.signal, 6);
    cv.drawTaperedHand(CX, cy, angle, 30, 186, 9.5f, 2.4f, t.signal);
    cv.drawTaperedHand(CX, cy, angle, 12, 174, 1.4f, 0.8f, rgb(255,255,255), 13);
  }
  cv.fillCircle(CX, cy, 15.0f, t.surfaceHi);
  cv.drawCircle(CX, cy, 15.0f, 1.6f, t.tickDim);
  cv.fillCircle(CX, cy, 5.0f, t.bone);
}

// ============================================================================
// 03. PURE RPM GAUGE (Dual-Ring + Uppercase 34px RPM)
// ============================================================================
static void drawDialRpm(const Theme &t, uint32_t now) {
  bool avail = obdLive() || (gCfg.demoMode && !gObd.connected);
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm();
  float ratio = avail ? constrain(gApp.displayRpm / (float)maxRpm, 0.0f, 1.0f) : 0.0f;
  float redStart = (float)redRpm / (float)maxRpm;
  bool isHigh = avail && gApp.displayRpm >= getShiftLow();
  bool isRed  = avail && gApp.displayRpm >= redRpm;
  bool isMid  = avail && gApp.displayRpm >= 2200.0f && !isHigh;

  uint16_t ringCol = !avail ? t.tickDim : (isHigh ? t.danger : (isMid ? t.go : t.bone));
  if (avail) drawHaloArc(CY, 224, 0, 360, 6.5f, ringCol);
  else cv.drawCircle(CX, CY, 224, 6.5f, ringCol);

  float start = 135.0f, span = 270.0f;
  cv.drawThickArc(CX, CY, 203, start, start + span, 14.0f, t.rim, false);
  drawMark(CY, start + span * redStart, 196, 210, 3.0f, t.danger);
  if (avail && ratio > 0.005f) {
    drawHaloArc(CY, 203, start, start + span * ratio, 14.0f, isRed ? t.danger : t.signal);
  }

  cv.drawThickLine(CX - 34, 114, CX - 12, 114, 1.5f, t.hairline, true);
  cv.drawThickLine(CX + 12, 114, CX + 34, 114, 1.5f, t.hairline, true);
  cv.fillCircle(CX, 114, 5.0f, isRed ? t.danger : t.signal);

  if (avail) {
    char rb[8]; snprintf(rb, sizeof(rb), "%d", (int)roundf(gApp.displayRpm));
    cv.drawText(rb, CX, 224, font_num_116, isRed ? t.danger : t.bone, 0);
  } else {
    cv.drawThickLine(CX - 44, 224, CX - 10, 224, 8, t.bone, false);
    cv.drawThickLine(CX + 10, 224, CX + 44, 224, 8, t.bone, false);
  }
  cv.drawText("RPM", CX, 308, uiFont34(), t.muted, 0, 4);

  if (isRed) {
    uint8_t a = (uint8_t)(20 + 12 * (0.5f + 0.5f * sinf(now * 0.02f)));
    cv.drawText("高转速", CX, 374, uiFont26(), t.danger, 0, 0, a);
  }
}

// ============================================================================
// 04. DRAG MODE (Pill OK -> Direct 2-Pill Launch -> F1 Run -> Result)
// ============================================================================
static void beginSelectedDragMode() {
  gApp.dragTime = 0; gApp.split60 = 0; gApp.split100 = 0; gApp.split120 = 0;
  gApp.dragPeakG = 0; gApp.perfectShifts = 0; gApp.totalShifts = 0;
  gApp.stageTimer = 0; gApp.stageStep = 0; gApp.calloutUntil = 0;
  gApp.dragStartMs = 0; gApp.lastSpeedMs = 0; gApp.lastSpeed = 0;
  if (!obdLive() && (gObd.connected || !gCfg.demoMode)) {
    strcpy(gApp.calloutText, "等待车辆数据");
    gApp.calloutCol = activeTheme().amber;
    gApp.calloutUntil = millis() + 2000;
    return;
  }
  if (gApp.dragTreeMode) {
    gApp.dragPhase = DRAG_STAGING;
    gApp.stageHoldDur = 1.0f + (esp_random() % 1300) / 1000.0f;
    audioPlay(SFX_OK);
  } else {
    gApp.dragPhase = DRAG_ARMED;
    audioPlay(SFX_OK);
  }
}

static void drawDialDrag(const Theme &t, uint32_t now) {
  if (gApp.dragPhase == DRAG_WARN) {
    cv.drawThickLine(CX, 48, CX + 20, 82, 3.0f, t.danger, true);
    cv.drawThickLine(CX + 20, 82, CX - 20, 82, 3.0f, t.danger, true);
    cv.drawThickLine(CX - 20, 82, CX, 48, 3.0f, t.danger, true);
    cv.drawThickLine(CX, 61, CX, 71, 2.8f, t.danger, true);
    cv.fillCircle(CX, 77, 2.2f, t.danger);

    cv.drawText("安全提示", CX, 108, uiFont26(), t.danger, 0);
    cv.drawThickLine(106, 134, 360, 134, 1.4f, t.hairline, false);
    cv.drawText("请在封闭路段使用", CX, 174, uiFont34(), t.bone, 0);
    cv.drawText("确认路况干燥无行人", CX, 218, uiFont26(), t.subText, 0);
    cv.drawText("严禁公共道路超速", CX, 260, uiFont26(), t.danger, 0);

    cv.fillRoundRect(CX - 110, 308, 220, 76, 38, t.surfaceHi);
    cv.drawRoundRect(CX - 110, 308, 220, 76, 38, 2.4f, t.bone);
    cv.drawText("OK", CX, 346, uiFont34(), t.bone, 0);
    return;
  }

  if (gApp.dragPhase == DRAG_SELECT) {
    cv.fillCircle(CX, 40, 5.0f, t.signal);
    cv.drawText("直线加速 · 选发车方式", CX, 76, uiFont26(), t.muted, 0);

    // 2 direct-launch pill buttons (no 01/02, no extra Start button)
    struct Opt { bool tree; const char *title; const char *sub; int y; };
    Opt opts[2] = {
      { true,  "F1 五灯发车",  "五灯逐亮 · 熄灯起跑", 118 },
      { false, "油门自动起步", "静止待命 · 踩油门即计", 248 },
    };
    for (int i = 0; i < 2; i++) {
      bool act = (gApp.dragTreeMode == opts[i].tree);
      cv.fillRoundRect(58, opts[i].y, 350, 108, 32, act ? t.surfaceHi : t.surface);
      cv.drawRoundRect(58, opts[i].y, 350, 108, 32, act ? 2.4f : 1.5f, act ? t.signal : t.tickDim);
      cv.fillCircle(90, opts[i].y + 54, 7.0f, act ? t.signal : t.tickDim);
      cv.drawText(opts[i].title, 112, opts[i].y + 38, uiFont26(), t.bone, -1);
      cv.drawText(opts[i].sub,   112, opts[i].y + 74, uiFont20(), t.muted, -1);
    }
    return;
  }

  if (gApp.dragPhase == DRAG_DONE) {
    cv.drawText("加速成绩", CX, 62, uiFont26(), t.go, 0);
    char mainBuf[12];
    if (gApp.split100 > 0.01f) snprintf(mainBuf, sizeof(mainBuf), "%.2fs", gApp.split100);
    else strcpy(mainBuf, "--");
    cv.drawText(mainBuf, CX, 134, font_num_84, t.bone, 0);
    char pbBuf[28];
    snprintf(pbBuf, sizeof(pbBuf), "0-100 · 最佳 %.2fs", gCfg.pb100 > 0.1f ? gCfg.pb100 : gApp.split100);
    cv.drawText(pbBuf, CX, 192, uiFont20(), t.muted, 0);

    cv.drawThickLine(92, 216, 374, 216, 1.2f, t.hairline, false);
    cv.drawThickLine(92, 288, 374, 288, 1.2f, t.hairline, false);
    cv.drawThickLine(92, 360, 374, 360, 1.2f, t.hairline, false);
    cv.drawThickLine(CX, 216, CX, 360, 1.2f, t.hairline, false);

    char c1[12], c2[12], c3[12], c4[12];
    if (gApp.split60 > 0) snprintf(c1, sizeof(c1), "%.2fs", gApp.split60); else strcpy(c1, "--");
    if (gApp.split120 > 0) snprintf(c2, sizeof(c2), "%.2fs", gApp.split120); else strcpy(c2, "--");
    snprintf(c3, sizeof(c3), "%.2f G", gApp.dragPeakG);
    snprintf(c4, sizeof(c4), "%d/%d", gApp.perfectShifts, max(1, gApp.totalShifts));

    cv.drawText(c1, 162, 241, uiFont26(), t.bone, 0); cv.drawText("0-60", 162, 271, uiFont20(), t.muted, 0);
    cv.drawText(c2, 304, 241, uiFont26(), t.bone, 0); cv.drawText("0-120", 304, 271, uiFont20(), t.muted, 0);
    cv.drawText(c3, 162, 313, uiFont26(), t.bone, 0); cv.drawText("峰值 G", 162, 343, uiFont20(), t.muted, 0);
    cv.drawText(c4, 304, 313, uiFont26(), t.bone, 0); cv.drawText("完美换挡", 304, 343, uiFont20(), t.muted, 0);
    cv.drawText("轻点屏幕重新测试", CX, 396, uiFont20(), t.muted, 0);
    return;
  }

  // STAGING / ARMED / RUNNING
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm(), maxK = maxRpm / 1000;
  float start = 142.0f, span = 256.0f;
  float ratio = constrain(gApp.displayRpm / (float)maxRpm, 0.0f, 1.0f);
  bool inShift = (gApp.dragPhase == DRAG_RUN && gApp.displayRpm >= getShiftLow() && gApp.displayRpm <= getShiftHigh());
  bool inOver  = (gApp.dragPhase == DRAG_RUN && gApp.displayRpm > getShiftHigh());

  cv.drawThickArc(CX, CY, 215, start, start + span, 11.5f, t.rim, false);
  cv.drawThickArc(CX, CY, 215, start + span * ((float)getShiftLow() / maxRpm),
                  start + span * ((float)getShiftHigh() / maxRpm), 11.5f, t.go, false, 14);
  cv.drawThickArc(CX, CY, 215, start + span * ((float)redRpm / maxRpm), start + span, 11.5f, t.dangerDim, false);
  if (ratio > 0.005f) {
    uint16_t bc = inShift ? t.go : (inOver ? t.danger : t.bone);
    cv.drawThickArc(CX, CY, 215, start, start + span * ratio, 11.5f, bc, false);
  }
  for (int i = 0; i <= maxK * 5; i++) {
    float a = start + (span * i) / (float)(maxK * 5);
    bool maj = (i % 5 == 0);
    drawMark(CY, a, maj ? 188 : 196, 203, maj ? 2.4f : 1.1f, maj ? t.tickMid : t.tickDim);
  }

  // F1 5-Light Gantry (visible ONLY during STAGING + 350ms fade, vanishes once running!)
  if (gApp.dragTreeMode) {
    int fadeMs = (gApp.dragPhase == DRAG_RUN) ? (int)(now - gApp.lightsOutAt) : -1;
    if (gApp.dragPhase == DRAG_STAGING || (fadeMs >= 0 && fadeMs < 350)) {
      int gy = 80;
      uint8_t a32 = (fadeMs >= 0) ? (uint8_t)(32 * max(0, 350 - fadeMs) / 350) : 32;
      cv.drawThickLine(CX - 62, gy, CX + 62, gy, 1.8f, t.rim, false, a32);
      for (int i = 0; i < 5; i++) {
        int lx = CX - 52 + i * 26;
        bool litRed = (gApp.dragPhase == DRAG_STAGING && gApp.stageStep >= (i + 1) && gApp.stageStep <= 5);
        cv.fillCircle(lx, gy, 8.0f, litRed ? t.danger : t.surface, a32);
        cv.drawCircle(lx, gy, 8.0f, 1.5f, litRed ? t.danger : (fadeMs >= 0 ? t.go : t.tickDim), a32);
      }
    }
  } else if (gApp.dragPhase == DRAG_ARMED) {
    cv.fillCircle(CX - 56, 80, 5.0f, t.amber);
    cv.drawText("自动待命", CX + 10, 80, uiFont26(), t.muted, 0);
  }

  if (gApp.dragPhase == DRAG_STAGING) {
    cv.drawText(gApp.stageStep < 5 ? "等待五灯熄灭" : "准备弹射!", CX, 126, uiFont26(), gApp.stageStep < 5 ? t.bone : t.danger, 0);
    char rb[8]; snprintf(rb, sizeof(rb), "%d", (int)roundf(gApp.displayRpm));
    cv.drawText(rb, CX, 198, font_num_84, t.bone, 0);
    cv.drawText("起步转速", CX, 260, uiFont20(), t.muted, 0);
  } else {
    if (now < gApp.calloutUntil && gApp.calloutText[0]) {
      cv.drawText(gApp.calloutText, CX, 118, uiFont26(), gApp.calloutCol, 0);
    } else if (inShift) {
      cv.drawText("立即换挡", CX, 118, uiFont26(), t.go, 0);
    } else if (inOver) {
      cv.drawText("红线超转", CX, 118, uiFont26(), t.danger, 0);
    } else if (gApp.dragPhase == DRAG_ARMED) {
      cv.drawText("踩油门起表", CX, 124, uiFont26(), t.amber, 0);
    }
    char tb[12]; snprintf(tb, sizeof(tb), "%.2fs", gApp.dragTime);
    cv.drawText(tb, CX, 196, font_num_84, gApp.dragPhase == DRAG_RUN ? t.bone : t.muted, 0);
    char sub[28];
    if (gApp.split60 > 0) snprintf(sub, sizeof(sub), "0-60 %.2fs", gApp.split60);
    else snprintf(sub, sizeof(sub), "最佳 %.2fs", gCfg.pb100 > 0.1f ? gCfg.pb100 : 7.80f);
    cv.drawText(sub, CX, 260, uiFont20(), t.muted, 0);
  }

  // Spacious 2-column bottom telemetry (Distance removed!)
  cv.drawThickLine(106, 288, 360, 288, 1.4f, t.hairline, false);
  cv.drawThickLine(CX, 302, CX, 382, 1.4f, t.hairline, false);
  char bMain[8]; const char *bSub = ""; uint16_t bCol = t.bone;
  getDriveBadge(t, bMain, bSub, bCol);
  cv.drawText(bMain, 166, 330, font_num_52, inShift ? t.go : (inOver ? t.danger : bCol), 0);
  cv.drawText(bSub,  166, 372, uiFont20(), t.muted, 0);
  char sb[8]; snprintf(sb, sizeof(sb), "%d", (int)roundf(gApp.speedKmh));
  cv.drawText(sb,    300, 330, font_num_52, t.bone, 0);
  cv.drawText("km/h", 300, 372, uiFont20(), t.muted, 0);

  // 0..120 km/h progress bar
  cv.drawThickLine(146, 404, 320, 404, 4.5f, t.rim, true);
  float frac = constrain(gApp.speedKmh / 120.0f, 0.0f, 1.0f);
  if (frac > 0.01f) cv.drawThickLine(146, 404, 146 + 174 * frac, 404, 4.5f, t.signal, true);
}

// ============================================================================
// 05. CHRONOGRAPH (Thick 7px Red Sweep + Exact Overlapping Reset Track)
// ============================================================================
static uint32_t swElapsedMs(uint32_t now) {
  return gApp.swRunning ? (gApp.swAccumMs + (now - gApp.swStartMs)) : gApp.swAccumMs;
}

static void stepChronoHold(uint32_t now) {
  if (gApp.screen != SCR_CHRONO || !gApp.touchDown || !gApp.swHoldActive || gApp.gesture != TouchGesture::Pending) return;
  uint32_t held = now - gApp.swHoldStart;
  if (held < 180) return;
  // Once the reset affordance starts, this contact owns the gesture until release.
  gApp.swHoldLocked = true;
  if (held < 740 || gApp.swDidLongReset) return;
  bool hadTime = swElapsedMs(now) > 0;
  gApp.swRunning = false; gApp.swAccumMs = 0;
  gApp.swDidLongReset = true; gApp.swHoldActive = false;
  if (hadTime) { gApp.swResetNoticeUntil = now + 900; audioPlay(SFX_BACK); }
}

static void drawDialChrono(const Theme &t, uint32_t now) {
  uint32_t ms = swElapsedMs(now);
  uint32_t totalSec = ms / 1000;
  int mm = (totalSec / 60) % 100;
  int ss = totalSec % 60;
  int cs = (ms % 1000) / 10;
  float secFloat = (ms % 60000) / 1000.0f;

  float holdFrac = 0.0f;
  if (gApp.swHoldActive && !gApp.swDidLongReset && ms > 0) {
    uint32_t held = now - gApp.swHoldStart;
    if (held > 180) holdFrac = constrain((held - 180) / 560.0f, 0.0f, 1.0f);
  }

  for (int i = 0; i < 60; i++) {
    float deg = i * 6.0f - 90.0f;
    bool maj = (i % 5 == 0), card = (i % 15 == 0), passed = (ms > 0 && i <= ss);
    float inner = card ? 184 : (maj ? 190 : 199);
    uint16_t col = card ? (i == 0 ? t.signal : (passed ? t.bone : t.tickMid))
                        : (passed ? (maj ? t.bone : t.muted) : (maj ? t.tickDim : t.rim));
    drawMark(CY, deg, inner, 210, card ? 2.8f : (maj ? 1.8f : 1.0f), col);
  }

  if (ms > 0) {
    float sweepDeg = -90.0f + (secFloat / 60.0f) * 360.0f;
    if (gApp.swRunning) drawHaloArc(CY, 217, -90.0f, sweepDeg, 7.0f, t.signal, true);
    else cv.drawThickArc(CX, CY, 217, -90.0f, sweepDeg, 7.0f, t.muted, true);
    float tx, ty;
    polarPt(CX, CY, 217, sweepDeg, tx, ty);
    cv.fillCircle(tx, ty, 6.0f, gApp.swRunning ? t.signal : t.bone);
  }
  // Exact same r=217, width=7px track for long-press reset (zero separate thin line!)
  if (holdFrac > 0.01f) {
    drawHaloArc(CY, 217, -90.0f, -90.0f + holdFrac * 360.0f, 7.0f, t.signal, true);
  }

  if (holdFrac > 0.01f) cv.drawText("RESET", CX, 114, uiFont20(), t.signal, 0, 3);
  else if (now < gApp.swResetNoticeUntil) cv.drawText("ZEROED", CX, 114, uiFont20(), t.go, 0, 3);
  else {
    cv.fillCircle(CX, 88, 4.5f, gApp.swRunning ? t.signal : (ms > 0 ? t.amber : t.tickDim));
    cv.drawText("CHRONO", CX, 116, uiFont20(), t.tickMid, 0, 3);
  }

  char minutes[4], seconds[4], csStr[6];
  snprintf(minutes, sizeof(minutes), "%02d", mm);
  snprintf(seconds, sizeof(seconds), "%02d", ss);
  snprintf(csStr, sizeof(csStr), ".%02d", cs);
  int colonWidth = cv.measureText(":", font_num_116);
  cv.drawText(minutes, CX - colonWidth / 2, 202, font_num_116, t.bone, 1);
  cv.drawText(":", CX, 194, font_num_84, gApp.swRunning ? t.signal : t.tickDim, 0);
  cv.drawText(seconds, CX + colonWidth / 2, 202, font_num_116, t.bone, -1);
  cv.drawText(csStr, CX, 278, font_num_52, gApp.swRunning ? t.signal : t.muted, 0);

  // Tactile R=36 Braun round start/stop button
  int btnY = 356;
  cv.drawCircle(CX, btnY, 40, 1.2f, t.rim);
  cv.fillCircle(CX, btnY, 36, gApp.swRunning ? t.signalDim : t.surfaceHi);
  cv.drawCircle(CX, btnY, 36, 1.8f, gApp.swRunning ? t.signal : t.tickDim);
  if (gApp.swRunning) cv.fillRoundRect(CX - 9, btnY - 9, 18, 18, 3, t.bone);
  else cv.fillCircle(CX, btnY, 8.5f, t.signal);
}

// ============================================================================
// 06. G-METER (Redesigned Porsche Sport Chrono Precision Instrument)
// ============================================================================
static void drawDialGForce(const Theme &t) {
  float gy = 184.0f, maxR = 118.0f;
  cv.drawText("G 值", CX, 38, uiFont26(), t.muted, 0);

  cv.drawCircle(CX, gy, maxR, 4.0f, t.tickMid);
  cv.drawCircle(CX, gy, maxR * 0.66f, 2.2f, t.tickDim);
  cv.drawCircle(CX, gy, maxR * 0.33f, 1.8f, t.rim);
  cv.drawThickLine(CX - maxR, gy, CX + maxR, gy, 1.8f, t.hairline, false);
  cv.drawThickLine(CX, gy - maxR, CX, gy + maxR, 1.8f, t.hairline, false);

  cv.drawText("1.0", (int)(CX + maxR * 0.66f - 4), (int)(gy - 16), uiFont20(), t.muted, 1);
  cv.drawText("1.5G", (int)(CX + maxR - 8), (int)(gy + 20), uiFont20(), t.subText, 1);

  for (int i = 0; i < gApp.gTrailCount; i++) {
    float tx = gApp.gTrailX[i], ty = gApp.gTrailY[i];
    float m = hypotf(tx, ty);
    if (m > 1.5f) { tx = tx * 1.5f / m; ty = ty * 1.5f / m; }
    cv.fillCircle(CX + (tx / 1.5f) * maxR, gy + (ty / 1.5f) * maxR, 2.5f + i * 0.45f, t.tickMid);
  }

  float gx = gHw.latG, gyv = gHw.longG;
  float mag = hypotf(gx, gyv);
  float clamped = min(1.5f, mag);
  if (mag > 1.5f) { gx = gx * 1.5f / mag; gyv = gyv * 1.5f / mag; }
  float bx = CX + (gx / 1.5f) * maxR, by = gy + (gyv / 1.5f) * maxR;
  cv.drawThickLine(CX, gy, bx, by, 4.5f, t.signal, true);
  cv.fillCircle(bx, by, 11.0f, t.signal);
  cv.fillCircle(bx, by, 4.2f, t.bone);

  cv.drawThickLine(96, 322, 370, 322, 1.4f, t.hairline, false);
  cv.drawThickLine(CX, 336, CX, 404, 1.4f, t.hairline, false);

  char liveG[12], peakG[12];
  snprintf(liveG, sizeof(liveG), "%.2f G", clamped);
  snprintf(peakG, sizeof(peakG), "%.2f G", gHw.peakG);
  cv.drawText(liveG, 158, 356, uiFont34(), t.bone, 0);
  cv.drawText("实时 G 值", 158, 396, uiFont20(), t.muted, 0);
  cv.drawText(peakG, 308, 356, uiFont34(), t.signal, 0);
  cv.drawText("峰值 G 值", 308, 396, uiFont20(), t.muted, 0);
}

// ============================================================================
// 07. OBD DIAGNOSTICS (Unboxed 3-Row Hairline List, 34px Bold)
// ============================================================================
static constexpr int OBD_ITEM_COUNT = 16;

static void getObdRowInfo(int i, const Theme &t, char *lbl, char *val, uint16_t &valCol, bool &hasDot, uint16_t &dotCol) {
  bool av = obdLive() || (gCfg.demoMode && !gObd.connected);
  hasDot = false; dotCol = t.go; valCol = t.bone;
  auto dash = [&]() { strcpy(val, "--"); valCol = t.muted; };
  switch (i) {
    case 0:
      hasDot = true;
      if (obdDtcLive() && gObd.dtcCount > 0) {
        snprintf(lbl, 24, "故障 %s", gObd.dtcCode); strcpy(val, "清除");
        dotCol = t.danger; valCol = t.danger;
      } else {
        bool checked=obdDtcLive() || (gCfg.demoMode && !gObd.connected);
        strcpy(lbl, "故障码"); strcpy(val, checked ? "无故障" : "--");
        dotCol = checked ? t.go : t.muted; valCol = checked ? t.go : t.muted;
      }
      break;
    case 1: strcpy(lbl, "冷却液温度"); if (av) snprintf(val, 20, "%d °C", (int)roundf(gApp.coolantC)); else dash(); break;
    case 2: strcpy(lbl, "机油温度");   if (av) snprintf(val, 20, "%d °C", gObd.connected ? gObd.oilTempC : 94); else dash(); break;
    case 3: strcpy(lbl, "电瓶电压");   if (av) snprintf(val, 20, "%.1f V", gObd.connected ? gObd.voltageV : 14.1f); else dash(); break;
    case 4: strcpy(lbl, "发动机转速"); if (av) snprintf(val, 20, "%d", (int)roundf(gApp.displayRpm)); else dash(); break;
    case 5: strcpy(lbl, "实时车速");   if (av) snprintf(val, 20, "%d km/h", (int)roundf(gApp.speedKmh)); else dash(); break;
    case 6: strcpy(lbl, "进气压力");   if (av) snprintf(val, 20, "%d kPa", gObd.connected ? gObd.mapKpa : 46); else dash(); break;
    case 7: strcpy(lbl, "空气流量"); if (av) snprintf(val, 20, "%.1f g/s", gObd.connected ? gObd.mafGs : 14.6f); else dash(); break;
    case 8: strcpy(lbl, "发动机负荷"); if (av) snprintf(val, 20, "%d %%", gObd.connected ? gObd.loadPct : 28); else dash(); break;
    case 9: strcpy(lbl, "节气门开度"); if (av) snprintf(val, 20, "%d %%", gObd.connected ? gObd.throttlePct : 18); else dash(); break;
    case 10: strcpy(lbl, "进气温度"); if (av) snprintf(val, 20, "%d °C", gObd.connected ? gObd.intakeTempC : 32); else dash(); break;
    case 11: strcpy(lbl, "点火提前角"); if (av) snprintf(val, 20, "%+.1f°", gObd.connected ? gObd.timingDeg : 18.0f); else dash(); break;
    case 12: strcpy(lbl, "短期燃油修正"); if (av) snprintf(val, 20, "%+.1f %%", gObd.connected ? gObd.stft : 1.2f); else dash(); break;
    case 13: strcpy(lbl, "长期燃油修正"); if (av) snprintf(val, 20, "%+.1f %%", gObd.connected ? gObd.ltft : -0.8f); else dash(); break;
    case 14: strcpy(lbl, "空燃比"); if (av) snprintf(val, 20, "%.2f λ", gObd.connected ? gObd.lambda : 1.0f); else dash(); break;
    case 15: strcpy(lbl, "瞬时油耗"); if (av) snprintf(val, 20, "%.1f L/h", gObd.connected ? gObd.fuelRateLh : 3.7f); else dash(); break;
  }
  if (gObd.connected && (!gObd.rowUpdatedMs[i] || millis() - gObd.rowUpdatedMs[i] > 30000)) {
    dash();
    if (i == 0) dotCol = t.muted;
  }
}

static void drawDialOBD(const Theme &t) {
  float maxScroll = max(0.0f, (float)(OBD_ITEM_COUNT * OBD_ROW_H - LIST_VIEW_H));
  cv.fillCircle(CX - 76, 56, 5.5f, gObd.connected ? t.go : (gCfg.demoMode ? t.amber : t.danger));
  cv.drawText("OBD 诊断", CX + 12, 56, uiFont26(), t.bone, 0);
  cv.drawThickLine(78, 92, 388, 92, 1.4f, t.hairline, false);

  cv.setClip(0, LIST_TOP, 465, LIST_BOT - 1);
  for (int i = 0; i < OBD_ITEM_COUNT; i++) {
    float y = LIST_TOP + i * OBD_ROW_H - gApp.obdScroll;
    if (y + OBD_ROW_H < LIST_TOP - 8 || y > LIST_BOT + 8) continue;
    float midY = y + OBD_ROW_H * 0.5f;
    float dist = fabsf((float)midY - CY);
    int halfW = min(176, (int)sqrtf(max(4000.0f, 200.0f * 200.0f - dist * dist)));
    int xL = CX - halfW, xR = CX + halfW;

    char lbl[24], val[20]; uint16_t valCol, dotCol; bool hasDot;
    getObdRowInfo(i, t, lbl, val, valCol, hasDot, dotCol);

    int lblX = hasDot ? (xL + 22) : xL;
    if (hasDot) cv.fillCircle(xL + 7, midY, 5.5f, dotCol);
    cv.drawText(lbl, lblX, (int)midY, uiFont34(), hasDot ? t.bone : t.subText, -1);
    int lw = cv.measureText(lbl, uiFont34());
    drawAutoFitRight(cv, val, xR, (int)midY, max(70, xR - (lblX + lw + 14)), valCol);

    if (i < OBD_ITEM_COUNT - 1) {
      cv.drawThickLine(xL, y + OBD_ROW_H, xR, y + OBD_ROW_H, 1.2f, t.rim, false);
    }
  }
  cv.drawScrollFade(LIST_TOP, LIST_BOT, t.bg);
  cv.resetClip();
  drawArcScrollbar(t, gApp.obdScroll, maxScroll);
}

// ============================================================================
// 08A. HIKE — PAPER TOPOGRAPHIC BREADCRUMB NAV (Bold 10px Path + 2-Line Hero)
// ============================================================================
static HikeSample getHikeSample() {
  HikeSample s = {};
  s.nextName = "等待定位";
  if (!hikeDemo()) {
    if (gOriginSet) {
      s.x = (gHw.lon - gOriginLon) * 111111.0 * cos(gOriginLat * DEG2RAD);
      s.y = (gHw.lat - gOriginLat) * 111111.0;
    }
    s.alt = gHw.altM;
    float d = 0, g = 0;
    for (int i = 1; i < gCrumbCount; i++) {
      d += hypotf(gCrumbs[i].x - gCrumbs[i - 1].x, gCrumbs[i].y - gCrumbs[i - 1].y);
      float da = gCrumbs[i].alt - gCrumbs[i - 1].alt;
      if (da > 0) g += da;
    }
    s.walkedM = d; s.gainM = g;
    s.nextName = !gHw.gpsFix ? "等待定位" : (gApp.hikeTrackBack ? "停车点" : "轨迹记录");
    s.nextDistM = gApp.hikeTrackBack ? gApp.hikeReturnM : d;
    return s;
  }
  // Smooth scenic demo ridge when indoors without GPS lock
  int seg = constrain((int)floorf(gApp.demoHikeProg), 0, kDemoTrailN - 2);
  float f = gApp.demoHikeProg - seg;
  s.x = kDemoTrail[seg].x + (kDemoTrail[seg + 1].x - kDemoTrail[seg].x) * f;
  s.y = kDemoTrail[seg].y + (kDemoTrail[seg + 1].y - kDemoTrail[seg].y) * f;
  s.alt = kDemoTrail[seg].alt + (kDemoTrail[seg + 1].alt - kDemoTrail[seg].alt) * f;
  float totalW = 0;
  for (int i = 0; i < seg; i++) totalW += hypotf(kDemoTrail[i + 1].x - kDemoTrail[i].x, kDemoTrail[i + 1].y - kDemoTrail[i].y);
  totalW += hypotf(s.x - kDemoTrail[seg].x, s.y - kDemoTrail[seg].y);
  s.walkedM = totalW;
  s.gainM = max(0.0f, s.alt - kDemoTrail[0].alt);
  if (gApp.hikeTrackBack) {
    s.nextName = "停车点"; s.nextDistM = totalW;
  } else {
    s.nextName = "山顶"; s.nextDistM = 0;
    float acc = 0;
    for (int i = 0; i < kDemoTrailN - 1; i++) {
      acc += hypotf(kDemoTrail[i + 1].x - kDemoTrail[i].x, kDemoTrail[i + 1].y - kDemoTrail[i].y);
      if (i + 1 > seg && kDemoTrail[i + 1].name) {
        s.nextName = kDemoTrail[i + 1].name;
        s.nextDistM = max(0.0f, acc - totalW);
        break;
      }
    }
  }
  return s;
}

static void drawMapName(const char *name, int x, int y, uint16_t color, const Theme &t) {
  // Keep the label and its halo on the same side of the round bezel.
  int dy = abs(y-CY) + 18;
  int right = CX + (int)sqrtf(max(0,225*225-dy*dy));
  bool fitsRight = x + 18 + cv.measureText(name,uiFont26()) <= right;
  cv.drawTextOutlined(name,x+(fitsRight ? 18 : -18),y,uiFont26(),color,t.bg,fitsRight ? -1 : 1);
}

static void drawDialHikeNav(const Theme &t, uint32_t now) {
  // Keep the map pose under the confirmation ring until release. Navigation and
  // track recording continue to advance independently of the displayed pose.
  static HikeSample pose;
  static float heading, progress;
  static uint32_t capturedPress;
  static bool captured = false;
  bool holding = gApp.bootDown && !gApp.bootWakeOnly && !swipe.active;
  if (!holding || !captured || capturedPress != gApp.bootDownMs) {
    pose = getHikeSample();
    heading = gApp.hikeHeading;
    progress = gApp.demoHikeProg;
    capturedPress = gApp.bootDownMs;
    captured = holding;
  }
  const HikeSample &s = pose;
  int scaleM = kHikeScales[gApp.hikeScaleIdx % 4];
  float pxPerM = 178.0f / (float)scaleM;
  float cx = CX, cy = 176.0f;
  int foldY = 290;
  float cosH = cosf(heading), sinH = sinf(heading);
  auto toScr = [&](float wx, float wy, float &sx, float &sy) {
    float dx = wx - s.x, dy = wy - s.y;
    sx = cx + (dx * cosH - dy * sinH) * pxPerM;
    sy = cy - (dx * sinH + dy * cosH) * pxPerM;
  };

  cv.setClip(0, 0, 465, foldY);
  // Decorative terrain belongs only to the prototype route, never to real GNSS geography.
  if (hikeDemo()) {
    static float contours[14][29][2];
    static bool ready = false;
    if (!ready) {
      const float hills[][9] = {
        {250,1625,420,310,0.4f,0.35f,0.65f,1.0f,1.38f},
        {-160,740,340,250,-0.5f,0.42f,0.78f,1.18f,0},
        {460,680,300,230,0.25f,0.45f,0.85f,1.25f,0},
        {-60,120,280,210,0.6f,0.48f,0.92f,0,0},
        {380,1240,270,200,-0.3f,0.45f,0.88f,0,0}
      };
      int ring = 0;
      for (auto &h : hills) for (int k=5;k<9;++k) {
        if (!h[k]) continue;
        for (int i=0;i<=28;++i) {
          float a = i * 6.2831853f / 28;
          float wobble = 1 + 0.09f*sinf(3*a+h[4]) + 0.05f*cosf(2*a-h[4]);
          float lx = cosf(a)*h[2]*h[k]*wobble, ly = sinf(a)*h[3]*h[k]*wobble;
          contours[ring][i][0] = h[0]+lx*cosf(h[4])-ly*sinf(h[4]);
          contours[ring][i][1] = h[1]+lx*sinf(h[4])+ly*cosf(h[4]);
        }
        ++ring;
      }
      ready = true;
    }
    for (int ring=0;ring<14;++ring) for (int i=1;i<=28;++i) {
      float x0,y0,x1,y1;
      toScr(contours[ring][i-1][0], contours[ring][i-1][1], x0,y0);
      toScr(contours[ring][i][0], contours[ring][i][1], x1,y1);
      if (max(x0,x1)<0 || min(x0,x1)>465 || max(y0,y1)<0 || min(y0,y1)>foldY) continue;
      cv.drawThickLine(x0,y0,x1,y1,1.2f,t.contour,true);
    }
  }

  // Draw bold 10px footpath with warm paper halo
  int curSeg = constrain((int)floorf(progress), 0, kDemoTrailN - 2);
  float curSx, curSy; toScr(s.x, s.y, curSx, curSy);
  uint16_t trailAheadCol = t.isLight ? rgb(66,57,48) : rgb(222,213,198);
  uint16_t trailHaloCol  = t.surface;

  for (int i = 0; hikeDemo() && i < kDemoTrailN - 1; i++) {
    float x0, y0, x1, y1;
    toScr(kDemoTrail[i].x, kDemoTrail[i].y, x0, y0);
    toScr(kDemoTrail[i + 1].x, kDemoTrail[i + 1].y, x1, y1);
    bool isPast = (i < curSeg);
    if (gApp.hikeTrackBack) {
      if (isPast || i == curSeg) {
        cv.drawThickLine(x0, y0, (i == curSeg ? curSx : x1), (i == curSeg ? curSy : y1), 16.0f, trailHaloCol, true);
        cv.drawThickLine(x0, y0, (i == curSeg ? curSx : x1), (i == curSeg ? curSy : y1), 10.0f, t.signal, true);
      } else {
        cv.drawThickLine(x0, y0, x1, y1, 4.0f, t.tickDim, true);
      }
    } else {
      if (isPast) {
        cv.drawThickLine(x0, y0, x1, y1, 6.0f, t.go, true);
      } else if (i == curSeg) {
        cv.drawThickLine(x0, y0, curSx, curSy, 6.0f, t.go, true);
        cv.drawThickLine(curSx, curSy, x1, y1, 16.0f, trailHaloCol, true);
        cv.drawThickLine(curSx, curSy, x1, y1, 10.0f, trailAheadCol, true);
      } else {
        cv.drawThickLine(x0, y0, x1, y1, 16.0f, trailHaloCol, true);
        cv.drawThickLine(x0, y0, x1, y1, 10.0f, trailAheadCol, true);
      }
    }
  }

  // Named landmarks & user waypoints (haloed 26px bold)
  for (int i = 0; hikeDemo() && i < kDemoTrailN; i++) {
    if (!kDemoTrail[i].name) continue;
    float px, py; toScr(kDemoTrail[i].x, kDemoTrail[i].y, px, py);
    if (hypotf(px - CX, py - CY) > 184 || py > foldY - 24 || py < 86) continue;
    cv.fillCircle(px, py, 10.0f, t.surface);
    cv.drawCircle(px, py, 10.0f, 2.2f, t.go);
    cv.fillCircle(px, py, 4.5f, t.go);
    drawMapName(kDemoTrail[i].name,(int)px,(int)py,t.bone,t);
  }
  if (!hikeDemo()) {
    for (int i = 1; i < gCrumbCount; ++i) {
      float x0, y0, x1, y1;
      toScr(gCrumbs[i - 1].x, gCrumbs[i - 1].y, x0, y0);
      toScr(gCrumbs[i].x, gCrumbs[i].y, x1, y1);
      if (max(x0, x1) < 0 || min(x0, x1) > 465 ||
          max(y0, y1) < 0 || min(y0, y1) > foldY) continue;
      cv.drawThickLine(x0, y0, x1, y1, 10.0f, gApp.hikeTrackBack ? t.signal : t.go, true);
    }
  }
  for (int i = 0; i < gCrumbCount; i++) {
    if (!gCrumbs[i].mark) continue;
    float px, py; toScr(gCrumbs[i].x, gCrumbs[i].y, px, py);
    if (hypotf(px - CX, py - CY) > 184 || py > foldY - 24 || py < 86) continue;
    cv.fillCircle(px, py, 10.0f, t.signal);
    cv.fillCircle(px, py, 4.0f, t.surface);
    drawMapName(gCrumbs[i].tag,(int)px,(int)py,t.signal,t);
  }

  // Enlarged tactile traveler pin
  cv.fillTriangle(cx, cy - 22, cx - 13, cy + 4, cx + 13, cy + 4, t.signal);
  cv.fillCircle(cx, cy + 4, 13.0f, t.signal);
  cv.drawCircle(cx, cy + 4, 13.0f, 2.6f, t.surface);
  cv.fillCircle(cx, cy + 4, 5.0f, t.surface);

  // Bold Ø50 rotating North badge
  float nAng = -heading - 1.5707963f;
  bool showCountdown = holding && now - gApp.bootDownMs > 300;
  float northY = sinf(nAng);
  float radius = northY < 0 ? min(194.0f,(CY-(showCountdown ? 121 : 104))/-northY) : 194.0f;
  float nx = CX + cosf(nAng) * radius, ny = CY + northY * radius;
  if (ny < foldY - 30) {
    cv.fillCircle(nx, ny, 25.0f, t.surface);
    cv.drawCircle(nx, ny, 25.0f, 2.4f, t.signal);
    cv.drawText("北", (int)nx, (int)ny, uiFont26(), t.signal, 0);
  }

  // Top bold scale pill
  if (!showCountdown) {
    char scStr[16]; snprintf(scStr, sizeof(scStr), "%d m", scaleM);
    cv.fillRoundRect(CX - 62, 26, 124, 44, 22, t.surface);
    cv.drawRoundRect(CX - 62, 26, 124, 44, 22, 1.5f, t.hairline);
    cv.drawText(scStr, CX, 48, uiFont26(), t.bone, 0);
  }
  cv.resetClip();

  // Bottom folded-paper 2-line hero guidance (Next landmark 26px + Giant distance 52px!)
  cv.fillRect(0, foldY, 466, 466 - foldY, t.surface);
  cv.drawThickLine(0, foldY, 466, foldY, 1.4f, t.hairline, false);

  if (now < gApp.hikeToastUntil && gApp.hikeToast[0]) {
    cv.drawText(gApp.hikeToast, CX, 344, uiFont26(), gApp.hikeToastCol, 0);
    char ab[24]; snprintf(ab, sizeof(ab), "当前海拔 %d 米", (int)roundf(s.alt));
    cv.drawText(ab, CX, 394, uiFont26(), t.muted, 0);
  } else {
    char lead[32];
    if (!hikeDemo() && !gHw.gpsFix) strcpy(lead, gHw.gpsOk ? "GPS · 等待定位" : "GPS · 等待数据");
    else if (gApp.hikeTrackBack && gApp.hikeOffM > 30) strcpy(lead, "偏航 · 回主路");
    else if (hikeDemo()) snprintf(lead, sizeof(lead), "演示 · %s", s.nextName);
    else if (gApp.hikeTrackBack) strcpy(lead, "原路返航 · 停车点");
    else snprintf(lead, sizeof(lead), "下一站 · %s", s.nextName);
    cv.drawText(lead, CX, 326, uiFont26(), gApp.hikeTrackBack ? t.signal : t.bone, 0);

    char dVal[16];
    if (!hikeDemo() && !gHw.gpsFix) strcpy(dVal, "-- m");
    else if (gApp.hikeTrackBack && gApp.hikeOffM > 30) snprintf(dVal, sizeof(dVal), "%d m", (int)gApp.hikeOffM);
    else if (s.nextDistM >= 1000.0f) snprintf(dVal, sizeof(dVal), "%.2f km", s.nextDistM / 1000.0f);
    else snprintf(dVal, sizeof(dVal), "%d m", (int)roundf(s.nextDistM));
    cv.drawText(dVal, CX, 386, font_num_52, gApp.hikeTrackBack ? t.signal : t.bone, 0);
  }
}

// ============================================================================
// 08B. HIKE — SUN PATH SKY × LAYERED PAPER-CUT MOUNTAINS (Simplified 1.75")
// ============================================================================
static void drawDialHikeAlt(const Theme &t) {
  HikeSample s = getHikeSample();
  int yr, mon, day, wday, hr, mn, sec;
  hwGetLocalTime(yr, mon, day, wday, hr, mn, sec);
  int nowMin = hr * 60 + mn;
  int riseMin, setMin;
  bool sunKnown = getSunMinutes(yr, mon, day, riseMin, setMin);
  float dayFrac = sunKnown && setMin > riseMin ? constrain((nowMin - riseMin) / (float)(setMin - riseMin), 0.0f, 1.0f) : 0;
  int remMin = sunKnown ? setMin - nowMin : 1000;
  bool urgent = (remMin <= 45);

  float arcStart = -142.0f, arcEnd = -38.0f;
  float sunDeg = arcStart + (arcEnd - arcStart) * dayFrac;
  cv.drawThickArc(CX, CY, 206, arcStart, arcEnd, 2.4f, t.hairline, false);
  if (dayFrac > 0.01f) cv.drawThickArc(CX, CY, 206, arcStart, sunDeg, 3.4f, t.amber, true, 24);
  float sx, sy; polarPt(CX, CY, 206, sunDeg, sx, sy);
  if (sunKnown) drawTinySun(sx, sy, 6.5f, urgent ? t.danger : t.amber);

  char sunset[24];
  if (!sunKnown) strcpy(sunset, "日落 --:--");
  else if (remMin <= 0) strcpy(sunset, "天色已暗");
  else snprintf(sunset, sizeof(sunset), "日落 %02d:%02d", setMin/60, setMin%60);
  cv.drawText(sunset, CX, 78, uiFont26(), urgent ? t.danger : t.go, 0);

  // Giant current elevation (ASL)
  char altStr[12]; snprintf(altStr, sizeof(altStr), "%d", (int)roundf(s.alt));
  if (!hikeDemo() && !gHw.gpsFix) strcpy(altStr, "--");
  int aw = cv.measureText(altStr, font_rubik_104);
  cv.drawText(altStr, CX - 14, 160, font_rubik_104, t.bone, 0);
  cv.drawText("米", CX - 14 + aw / 2 + 8, 184, uiFont26(), t.muted, -1);

  // 3-layer Japanese paper-cut mountains
  int baseY = 312;
  static float mFar[466], mMid[466], mRidge[466];
  static bool mReady = false;
  static int cachedPoints = -1;
  static bool cachedDemo = false;
  bool demo = hikeDemo();
  if (!mReady || cachedPoints != gCrumbCount || cachedDemo != demo) {
    float minA = kDemoTrail[0].alt, maxA = kDemoTrail[kDemoTrailN - 1].alt;
    if (!demo) {
      minA = maxA = gCrumbCount ? gCrumbs[0].alt : 0;
      for (int i=1;i<gCrumbCount;++i) {
        minA = min(minA, gCrumbs[i].alt);
        maxA = max(maxA, gCrumbs[i].alt);
      }
    }
    for (int x = 0; x < 466; x++) {
      float u = x / 465.0f;
      mFar[x] = 248.0f - 26.0f * sinf(u * 5.2f) - 10.0f * cosf(u * 9.0f);
      mMid[x] = 266.0f - 18.0f * sinf(u * 4.5f + 1.0f);
      float tf = constrain((x - 36.0f) / 394.0f, 0.0f, 1.0f) * (kDemoTrailN - 1);
      int idx = constrain((int)floorf(tf), 0, kDemoTrailN - 2);
      float a = kDemoTrail[idx].alt + (kDemoTrail[idx + 1].alt - kDemoTrail[idx].alt) * (tf - idx);
      if (!demo) {
        float p = constrain((x-36.0f)/394.0f, 0.0f, 1.0f) * max(0, gCrumbCount-1);
        int i = min((int)p, max(0, gCrumbCount-2));
        a = gCrumbCount > 1 ? gCrumbs[i].alt + (gCrumbs[i+1].alt-gCrumbs[i].alt)*(p-i) : minA;
      }
      mRidge[x] = (baseY - 14.0f) - ((a - minA) / max(1.0f, maxA - minA)) * 66.0f;
    }
    mReady = true;
    cachedPoints = gCrumbCount;
    cachedDemo = demo;
  }

  float frac = demo ? constrain(gApp.demoHikeProg / (float)(kDemoTrailN - 1), 0.0f, 1.0f) : (gCrumbCount ? 1.0f : 0.0f);
  int curX = (int)(36 + frac * 394);
  cv.fillBelowCurve(mFar, 0, 465, baseY, t.hillFar);
  cv.fillBelowCurve(mMid, 0, 465, baseY, t.hillMid);
  cv.fillBelowCurve(mRidge, 0, 465, 465, t.earthBand);
  cv.fillBelowCurve(mRidge, 0, curX, baseY, t.go, 9);

  // Ridge contour line (green climbed, muted ahead)
  for (int x = 2; x < 464; x += 4) {
    cv.drawThickLine(x - 2, mRidge[x - 2], x + 2, mRidge[x + 2], (x <= curX) ? 3.8f : 2.2f,
                     (x <= curX) ? t.go : t.tickMid, true);
  }
  drawTinyPine(64, mRidge[64] - 2, t.go);
  cv.drawThickLine(414, mRidge[414], 414, mRidge[414] - 15, 2.0f, t.signal, true);
  cv.fillTriangle(414, mRidge[414] - 15, 425, mRidge[414] - 10, 414, mRidge[414] - 6, t.signal);
  cv.fillCircle(curX, mRidge[curX], 9.0f, t.surface);
  cv.fillCircle(curX, mRidge[curX], 5.5f, t.signal);

  // Spacious 2-column warm earth footer
  cv.fillRect(0, baseY, 466, 466 - baseY, t.earthBand);
  cv.drawThickLine(68, baseY, 398, baseY, 1.4f, t.hairline, true);
  cv.drawThickLine(CX, baseY + 18, CX, 412, 1.4f, t.hairline, true);

  char gBuf[16], dBuf[16];
  snprintf(gBuf, sizeof(gBuf), "+%dm", (int)roundf(s.gainM));
  snprintf(dBuf, sizeof(dBuf), "%.1fkm", s.walkedM / 1000.0f);
  cv.drawText(gBuf, 158, 354, uiFont34(), t.go, 0);
  cv.drawText("爬升", 158, 398, uiFont26(), t.muted, 0);
  cv.drawText(dBuf, 308, 354, uiFont34(), t.bone, 0);
  cv.drawText("里程", 308, 398, uiFont26(), t.muted, 0);
}

// ============================================================================
// 08C. HIKE — EMERGENCY SOS CARD (Giant Ø146 Thumb Button + Live Morse)
// ============================================================================
static void drawDialHikeSos(const Theme &t) {
  double lat = gHw.lat;
  double lon = gHw.lon;
  char latStr[20], lonStr[20];
  snprintf(latStr, sizeof(latStr), "%.4f° %c", fabs(lat), lat < 0 ? 'S' : 'N');
  snprintf(lonStr, sizeof(lonStr), "%.4f° %c", fabs(lon), lon < 0 ? 'W' : 'E');
  if (!gHw.gpsFix) {
    strcpy(latStr, "--.----°");
    strcpy(lonStr, "等待定位");
  }

  if (gApp.sosActive) {
    const uint16_t paper = rgb(246,249,250), night = rgb(13,18,23);
    bool lit = !(gApp.sosStepIdx & 1);
    cv.clear(night);
    cv.drawText("正在应急呼救", CX, 58, uiFont26(), paper, 0);
    cv.fillRoundRect(62, 92, 342, 72, 24, lit ? paper : rgb(39,55,65));
    static const int kW[9] = {16,16,16,38,38,38,16,16,16};
    static const int kGap[9] = {0,8,8,16,8,8,16,8,8};
    int mx = CX - 146;
    for (int i=0;i<9;++i) {
      mx += kGap[i];
      uint8_t alpha = lit && i == gApp.sosStepIdx/2 ? 32 : 13;
      cv.fillRoundRect(mx,120,kW[i],16,8,lit ? night : paper,alpha);
      mx += kW[i];
    }
    cv.drawText(latStr,CX,199,uiFont34(),paper,0);
    cv.drawText(lonStr,CX,242,uiFont34(),paper,0);
    cv.fillCircle(CX,336,66,t.danger);
    cv.drawText("停止呼救",CX,336,uiFont26(),paper,0);
    cv.drawText("长按 BOOT 停止",CX,422,uiFont20(),paper,0);
    return;
  }

  char gHdr[32];
  if (gHw.gpsOk) snprintf(gHdr, sizeof(gHdr), "GPS · %d星", gHw.gpsSats);
  else strcpy(gHdr, "GPS · 等待数据");
  cv.fillCircle(CX + 12 - cv.measureText(gHdr,uiFont26())/2 - 14, 58, 5.5f, gHw.gpsFix ? t.go : t.amber);
  cv.drawText(gHdr, CX + 12, 59, uiFont26(), t.subText, 0);
  cv.drawText(latStr, CX, 124, uiFont34(), t.bone, 0);
  cv.drawText(lonStr, CX, 176, uiFont34(), t.bone, 0);

  // Giant Ø146 terracotta SOS button
  cv.fillCircle(CX, 322, 73.0f, t.signal);
  cv.drawCircle(CX, 322, 82.0f, 2.0f, t.signal, 10);
  cv.drawText("SOS", CX, 304, font_num_52, t.btnText, 0);
  cv.drawText("紧急呼救", CX, 352, uiFont26(), t.btnText, 0);
}

// ============================================================================
// 09. SETUP + BLE PAIR SUB-SCREEN + 8-CHIP HARDWARE SELF-TEST SUB-SCREEN
// ============================================================================
static void drawDialBlePair(const Theme &t, uint32_t now) {
  cv.drawText("‹  蓝牙 OBD", CX - 4, 46, uiFont26(), t.bone, 0);
  uint16_t stCol = gObd.connected ? t.go : (gObd.scanning || gObd.connecting ? t.amber : t.muted);
  drawLimitedText(cv,gObd.statusText[0] ? gObd.statusText : "点选设备免密配对",CX,82,310,uiFont20(),stCol,0);
  cv.drawThickLine(92, 106, 374, 106, 1.2f, t.hairline, false);

  if (gBleCount == 0) {
    cv.drawText(gObd.scanning ? "正在搜索附近 OBD..." : "未发现设备 · 点下方重扫", CX, 216, uiFont26(), t.muted, 0);
  } else {
    int showN = min(3, gBleCount);
    for (int i = 0; i < showN; i++) {
      int y = 108 + i * 74;
      int midY = y + 37;
      float dist = fabsf((float)midY - CY);
      int halfW = min(168, (int)sqrtf(max(4000.0f, 202.0f * 202.0f - dist * dist)));
      int xL = CX - halfW + 6, xR = CX + halfW - 10;
      bool isConn = gObd.connected && (strcmp(gObd.activeName, gBleList[i].name) == 0);
      cv.fillCircle(xL + 7, midY, 5.5f, isConn ? t.go : (gBleList[i].likelyObd ? t.amber : t.tickDim));
      drawLimitedText(cv,gBleList[i].name,xL+24,midY-12,xR-xL-24,uiFont26(),isConn ? t.go : t.bone,-1);
      char sub[32]; snprintf(sub, sizeof(sub), "%s  %ddBm", gBleList[i].likelyObd ? "OBD" : "BLE", gBleList[i].rssi);
      cv.drawText(sub, xL + 24, midY + 16, uiFont20(), t.muted, -1);
      if (i < showN - 1) cv.drawThickLine(xL, y + 74, xR, y + 74, 1.2f, t.rim, false);
    }
  }

  cv.drawThickLine(108, 332, 358, 332, 1.2f, t.hairline, false);
  if (gObd.connected) {
    cv.fillRoundRect(90, 344, 134, 56, 28, t.surface);
    cv.drawRoundRect(90, 344, 134, 56, 28, 1.5f, t.hairline);
    cv.drawText("重扫", 157, 372, uiFont26(), t.bone, 0);
    cv.fillRoundRect(242, 344, 134, 56, 28, t.surface);
    cv.drawRoundRect(242, 344, 134, 56, 28, 1.5f, t.danger);
    cv.drawText("断开", 309, 372, uiFont26(), t.danger, 0);
  } else {
    cv.fillRoundRect(CX - 98, 344, 196, 56, 28, t.surface);
    cv.drawRoundRect(CX - 98, 344, 196, 56, 28, 1.5f, gObd.scanning ? t.signal : t.hairline);
    cv.drawText(gObd.scanning ? "扫描中..." : "重新扫描", CX, 372, uiFont26(), gObd.scanning ? t.signal : t.bone, 0);
  }
}

static constexpr int HW_ITEM_COUNT = 8;

static int setupHalfWidth(int midY) {
  int dist = midY - CY;
  return min(176, (int)sqrtf(max(4000, 40000 - dist * dist)));
}

static void drawDialHwCheck(const Theme &t) {
  float maxScroll = max(0.0f, (float)(HW_ITEM_COUNT * SETUP_ROW_H - SETUP_VIEW_H));
  cv.drawText("‹  硬件自检", CX - 4, 56, uiFont26(), t.bone, 0);
  cv.drawThickLine(78, 96, 388, 96, 1.4f, t.hairline, false);

  struct HwRow { const char *name; char val[20]; bool ok; };
  HwRow rows[8];
  rows[0].name = "电源充电";
  if (gHw.charging) snprintf(rows[0].val, 20, "充%.2fV", gHw.batMv / 1000.0f);
  else if (gHw.batPresent) snprintf(rows[0].val, 20, "%.2fV", gHw.batMv / 1000.0f);
  else strcpy(rows[0].val, gHw.usbPresent ? "USB" : "异常");
  rows[0].ok = gHw.pmuOk;

  rows[1].name = "电容触控"; strcpy(rows[1].val, gHw.touchOk ? "正常" : "异常"); rows[1].ok = gHw.touchOk;
  rows[2].name = "时钟芯片"; strcpy(rows[2].val, gHw.rtcOk ? "正常" : "异常");   rows[2].ok = gHw.rtcOk;
  rows[3].name = "六轴IMU";  strcpy(rows[3].val, gHw.imuOk ? "正常" : "异常");   rows[3].ok = gHw.imuOk;
  rows[4].name = "存储卡";
  if (gHw.sdOk) snprintf(rows[4].val, 20, "%luGB", (unsigned long)((gHw.sdTotalMB + 512) / 1024));
  else strcpy(rows[4].val, "未插卡");
  rows[4].ok = gHw.sdOk;
  rows[5].name = "音频功放"; strcpy(rows[5].val, gHw.audioOk ? "正常" : "异常"); rows[5].ok = gHw.audioOk;
  rows[6].name = "卫星定位";
  if (gHw.gpsOk) snprintf(rows[6].val, 20, "%d星", gHw.gpsSats);
  else strcpy(rows[6].val, "等待数据");
  rows[6].ok = gHw.gpsOk;
  rows[7].name = "IO 扩展";  strcpy(rows[7].val, gHw.tcaOk ? "正常" : "异常");   rows[7].ok = gHw.tcaOk;

  cv.setClip(CX - 178, SETUP_LIST_TOP, CX + 178, LIST_BOT - 1);
  for (int i = 0; i < HW_ITEM_COUNT; i++) {
    int y = SETUP_LIST_TOP + i * SETUP_ROW_H - (int)lroundf(gApp.hwScroll);
    if (y + SETUP_ROW_H < SETUP_LIST_TOP - 8 || y > LIST_BOT + 8) continue;
    int midY = y + SETUP_ROW_H / 2;
    int halfW = setupHalfWidth(midY);
    int xL = CX - halfW, xR = CX + halfW;
    cv.fillCircle(xL + 7, midY, 5.5f, rows[i].ok ? t.go : t.danger);
    cv.drawText(rows[i].name, xL + 22, (int)midY, uiFont34(), t.bone, -1);
    int nw = cv.measureText(rows[i].name, uiFont34());
    drawAutoFitRight(cv,rows[i].val, xR, (int)midY, max(70, xR - (xL + 22 + nw + 14)), rows[i].ok ? t.go : t.danger);
    if (i < HW_ITEM_COUNT - 1) cv.drawThickLine(xL, y + SETUP_ROW_H, xR, y + SETUP_ROW_H, 1.2f, t.rim, false);
  }
  cv.drawScrollFade(SETUP_LIST_TOP, LIST_BOT, t.bg);
  cv.resetClip();
  drawArcScrollbar(t, gApp.hwScroll, maxScroll);
}

static int getActiveSetupList(SetItemId *out) {
  int n = 0;
  out[n++] = SET_MODE;
  if (gCfg.appMode == 0) {
    out[n++] = SET_BLE;
    out[n++] = SET_RECONNECT;
    out[n++] = SET_SKIN;
    out[n++] = SET_RPM;
    out[n++] = SET_REDLINE;
    out[n++] = SET_DRIVE;
    out[n++] = SET_DEMO;
  } else {
    out[n++] = SET_HIKE_THEME;
    out[n++] = SET_GPX;
    out[n++] = SET_OFFALERT;
    out[n++] = SET_DEMO;
  }
  out[n++] = SET_BRIGHT;
  if (gCfg.appMode == 0) {
    out[n++] = SET_TEMPWARN;
    out[n++] = SET_SPEEDWARN;
    out[n++] = SET_HUD;
  }
  out[n++] = SET_SLEEP;
  out[n++] = SET_ROT;
  out[n++] = SET_SOUND;
  out[n++] = SET_HWCHECK;
  out[n++] = SET_POWER_INFO;
  out[n++] = SET_GPS_INFO;
  out[n++] = SET_DATA_INFO;
  out[n++] = SET_TIME_PLUS;
  out[n++] = SET_REBOOT;
  out[n++] = SET_POWEROFF;
  out[n++] = SET_ABOUT;
  return n;
}

static void getSetupRowText(SetItemId id, const Theme &t, const char *&name, char (&val)[40], uint16_t &valCol, bool &hasDot, uint16_t &dotCol) {
  hasDot = false; dotCol = t.signal; valCol = t.bone;
  static const char *kSkinN[3]   = {"徕卡红","博朗橙","极简白"};
  static const char *kRpmN[3]    = {"8000","7000","6000"};
  static const char *kDriveN[3]  = {"自动","手动","混动"};
  static const char *kBrightN[4] = {"100%","75%","45%","20%"};
  static const char *kRotN[4]    = {"0°","90°","180°","270°"};
  static const char *kVolN[4]    = {"静音","低","中","高"};
  switch (id) {
    case SET_POWER_INFO:
      name = "电源状态"; valCol = t.subText;
      if (gHw.charging) snprintf(val, 24, "充电 %d%%", gHw.batPct);
      else if (gHw.batPresent) snprintf(val, 24, "电池 %d%%", gHw.batPct);
      else strcpy(val, "USB 供电");
      break;
    case SET_GPS_INFO:
      name = "卫星定位"; valCol = gHw.gpsFix ? t.go : t.muted;
      if (gHw.gpsOk) snprintf(val, 24, gHw.gpsFix ? "%d星 · 已定位" : "%d星 · 未定位", gHw.gpsSats);
      else strcpy(val, "等待数据");
      break;
    case SET_DATA_INFO:
      name = gCfg.appMode == 1 ? "轨迹状态" : "OBD 状态";
      if (gCfg.appMode == 1) strcpy(val, !gHw.sdOk ? "未插卡" : !gCfg.hikeGpxLog ? "未开启" : gHw.gpsFix ? "记录中" : "等待定位");
      else strcpy(val, obdLive() ? "数据正常" : gObd.connected ? "等待数据" : "未连接");
      valCol = t.subText;
      break;
    case SET_RECONNECT: name = "自动重连"; strcpy(val, gCfg.autoReconnect ? "开启" : "关闭"); break;
    case SET_GPX: name = "GPX 记录"; strcpy(val, gCfg.hikeGpxLog ? (gHw.sdOk ? "记录中" : "未插卡") : "关闭"); break;
    case SET_OFFALERT: name = "偏航报警"; strcpy(val, gCfg.hikeOffAlert ? "开启" : "关闭"); break;
    case SET_REDLINE: name = "红线预警"; snprintf(val, 24, "%d", getRedlineRpm()); valCol = t.amber; break;
    case SET_TEMPWARN: {
      name = "水温预警"; const int values[] = {105, 100, 110, 0};
      if (values[gCfg.tempWarnIdx % 4]) snprintf(val, 24, "%d °C", values[gCfg.tempWarnIdx % 4]);
      else strcpy(val, "关闭");
      break;
    }
    case SET_SPEEDWARN: {
      name = "超速提醒"; const int values[] = {120, 100, 140, 0};
      if (values[gCfg.speedWarnIdx % 4]) snprintf(val, 24, "%d km/h", values[gCfg.speedWarnIdx % 4]);
      else strcpy(val, "关闭");
      break;
    }
    case SET_HUD: name = "前挡镜像"; strcpy(val, gCfg.hudMirror ? "开启" : "关闭"); break;
    case SET_SLEEP: {
      name = "省电息屏"; const char *values[] = {"常亮", "30秒", "2分钟", "5分钟"};
      strcpy(val, values[gCfg.sleepTimeout % 4]); break;
    }
    case SET_ABOUT: name = "固件版本"; strcpy(val, FW_VERSION); break;
    case SET_MODE:
      name = "使用场景"; hasDot = true; dotCol = t.signal; valCol = t.signal;
      strcpy(val, gCfg.appMode == 1 ? "户外徒步" : "车载 OBD"); break;
    case SET_BLE:
      name = "蓝牙"; hasDot = true; dotCol = gObd.connected ? t.go : t.danger; valCol = dotCol;
      if (gObd.connected) snprintf(val, sizeof(val), "%s ›", gObd.activeName);
      else strcpy(val, "未连接 ›");
      break;
    case SET_HIKE_THEME:
      name = "徒步画面"; hasDot = true; dotCol = t.signal; valCol = t.signal;
      strcpy(val, gCfg.hikeTheme == 0 ? "日光纸感" : "夜间柔炭"); break;
    case SET_SKIN:
      name = "仪表配色"; valCol = t.signal; strcpy(val, kSkinN[gCfg.carSkin % 3]); break;
    case SET_RPM:
      name = "转速量程"; strcpy(val, kRpmN[gCfg.rpmScaleIdx % 3]); break;
    case SET_DRIVE:
      name = "动力类型"; strcpy(val, kDriveN[gCfg.driveMode % 3]); break;
    case SET_DEMO:
      name = "模拟试驾"; valCol = gCfg.demoMode ? t.amber : t.muted;
      strcpy(val, gCfg.demoMode ? "运行中" : "已关闭"); break;
    case SET_BRIGHT:
      name = "屏幕亮度"; strcpy(val, kBrightN[gCfg.brightIdx % 4]); break;
    case SET_ROT:
      name = "屏幕旋转"; strcpy(val, kRotN[gCfg.rotation & 3]); break;
    case SET_SOUND:
      name = "提示音效"; valCol = gCfg.volume > 0 ? t.bone : t.muted;
      strcpy(val, kVolN[gCfg.volume % 4]); break;
    case SET_HWCHECK:
      name = "硬件自检"; valCol = t.go; strcpy(val, "8项 ›"); break;
    case SET_TIME_PLUS:
      name = "校时 +5分"; valCol = t.subText; strcpy(val, "点此 ›"); break;
    case SET_REBOOT:
      name = "重启设备"; valCol = t.amber; strcpy(val, "›"); break;
    case SET_POWEROFF:
      name = "安全关机"; valCol = t.danger; strcpy(val, "›"); break;
  }
}

static bool setupReadOnly(SetItemId id) {
  return id == SET_POWER_INFO || id == SET_GPS_INFO || id == SET_DATA_INFO || id == SET_ABOUT;
}

static void triggerSetupAction(SetItemId id) {
  switch (id) {
    case SET_RECONNECT: gCfg.autoReconnect = !gCfg.autoReconnect; break;
    case SET_GPX: gCfg.hikeGpxLog = !gCfg.hikeGpxLog; break;
    case SET_OFFALERT: gCfg.hikeOffAlert = !gCfg.hikeOffAlert; break;
    case SET_REDLINE: gCfg.shiftWarnIdx = (gCfg.shiftWarnIdx + 1) % 5; break;
    case SET_TEMPWARN: gCfg.tempWarnIdx = (gCfg.tempWarnIdx + 1) % 4; break;
    case SET_SPEEDWARN: gCfg.speedWarnIdx = (gCfg.speedWarnIdx + 1) % 4; break;
    case SET_HUD: gCfg.hudMirror = !gCfg.hudMirror; break;
    case SET_SLEEP: gCfg.sleepTimeout = (gCfg.sleepTimeout + 1) % 4; break;
    case SET_POWER_INFO:
    case SET_GPS_INFO:
    case SET_DATA_INFO:
    case SET_ABOUT: return;
    case SET_MODE: setAppMode(gCfg.appMode == 1 ? 0 : 1); return;
    case SET_BLE:  gApp.setupSub = SUB_BLE; bleObdStartScan(); audioPlay(SFX_TAP); return;
    case SET_HIKE_THEME: gCfg.hikeTheme = (gCfg.hikeTheme + 1) % 2; cfgSave(); audioPlay(SFX_TAP); return;
    case SET_SKIN:   gCfg.carSkin = (gCfg.carSkin + 1) % 3; cfgSave(); audioPlay(SFX_TAP); return;
    case SET_RPM:    gCfg.rpmScaleIdx = (gCfg.rpmScaleIdx + 1) % 3; cfgSave(); audioPlay(SFX_TAP); return;
    case SET_DRIVE:  gCfg.driveMode = (gCfg.driveMode + 1) % 3; cfgSave(); audioPlay(SFX_TAP); return;
    case SET_DEMO:   gCfg.demoMode = !gCfg.demoMode; cfgSave(); audioPlay(SFX_TAP); return;
    case SET_BRIGHT: gCfg.brightIdx = (gCfg.brightIdx + 1) % 4; cfgSave(); sPanel->setBrightness(hwBrightnessValue()); audioPlay(SFX_TAP); return;
    case SET_ROT:    gCfg.rotation = (gCfg.rotation + 1) % 4; cfgSave(); applyHardwareRotation(); audioPlay(SFX_TAP); return;
    case SET_SOUND:
      gCfg.volume = (gCfg.volume + 1) % 4; cfgSave(); audioApplyVolume();
      if (gCfg.volume > 0) audioPlay(SFX_SHIFT_UP);
      return;
    case SET_HWCHECK: gApp.setupSub = SUB_HWCHECK; gApp.hwScroll = 0; audioPlay(SFX_TAP); return;
    case SET_TIME_PLUS: hwAdjustClockMinutes(5); audioPlay(SFX_OK); return;
    case SET_REBOOT: audioPlay(SFX_BACK); delay(120); hwRestart(); return;
    case SET_POWEROFF: audioPlay(SFX_BACK); delay(150); hwPowerOff(); return;
  }
  cfgSave();
  audioPlay(SFX_TAP);
}

static constexpr int SETUP_LEFT = CX - 169, SETUP_RIGHT = CX + 169;
static constexpr int SETUP_WIDTH = SETUP_RIGHT - SETUP_LEFT + 1;

struct SetupRow {
  const char *name = "";
  char value[40] = {};
  uint16_t valueColor = 0, dotColor = 0;
  bool dot = false, readOnly = false;

  static SetupRow read(SetItemId id, const Theme &t) {
    SetupRow row;
    getSetupRowText(id, t, row.name, row.value, row.valueColor, row.dot, row.dotColor);
    row.readOnly = setupReadOnly(id);
    return row;
  }

  void paint(AaCanvas &canvas, const Theme &t, int y, bool divider) const {
    int mid = y + SETUP_ROW_H / 2;
    int nameX = SETUP_LEFT + (dot ? 22 : 0);
    if (dot) canvas.fillCircle(SETUP_LEFT + 7, mid, 5.5f, dotColor);
    canvas.drawText(name, nameX, mid, uiFont34(), readOnly ? t.muted : (dot ? t.bone : t.subText), -1);
    int available = SETUP_RIGHT - nameX - canvas.measureText(name, uiFont34()) - 16;
    drawAutoFitRight(canvas, value, SETUP_RIGHT, mid, max(70, available), valueColor);
    if (divider) canvas.fillRect(SETUP_LEFT, y + SETUP_ROW_H - 1, SETUP_WIDTH, 1, t.rim);
  }
};

static void drawDialSetup(const Theme &t, uint32_t now) {
  if (gApp.setupSub == SUB_BLE)     { drawDialBlePair(t, now); return; }
  if (gApp.setupSub == SUB_HWCHECK) { drawDialHwCheck(t); return; }

  SetItemId items[32];
  int count = getActiveSetupList(items);
  int scroll = (int)lroundf(gApp.setupScroll);
  cv.drawText("‹  设置", CX, 58, uiFont26(), t.muted);
  cv.drawThickLine(78, 96, 388, 96, 1.4f, t.hairline, false);
  cv.setClip(SETUP_LEFT, SETUP_LIST_TOP, SETUP_RIGHT, LIST_BOT - 1);
  for (int i = scroll / SETUP_ROW_H; i < count; ++i) {
    int y = SETUP_LIST_TOP + i * SETUP_ROW_H - scroll;
    if (y >= LIST_BOT) break;
    SetupRow::read(items[i],t).paint(cv,t,y,i < count-1);
  }
  cv.drawScrollFade(SETUP_LIST_TOP, LIST_BOT, t.bg);
  cv.resetClip();
  drawArcScrollbar(t, scroll, count * SETUP_ROW_H - SETUP_VIEW_H);
}

struct SetupRowCache {
  static constexpr int slots = 6;
  uint16_t *pixels = nullptr;
  const Theme *theme = nullptr;
  SetupRow rows[slots];
  int indices[slots] = {};
  bool dividers[slots] = {};
  uint32_t revision = 0;
  AaCanvas canvas;

  bool begin(const Theme &t) {
    if (!pixels) pixels = (uint16_t *)heap_caps_malloc(
      slots * SETUP_ROW_H * AaCanvas::W * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (theme != &t) {
      for (int &i : indices) i = -1;
      theme = &t;
    }
    return pixels != nullptr;
  }

  const uint16_t *texture(const Theme &t, const SetupRow &row, int index, bool divider) {
    int slot = index % slots;
    uint16_t *texture = pixels + slot * SETUP_ROW_H * AaCanvas::W;
    const SetupRow &last = rows[slot];
    if (indices[slot] != index || dividers[slot] != divider || last.name != row.name ||
        last.dot != row.dot || last.dotColor != row.dotColor || last.readOnly != row.readOnly ||
        last.valueColor != row.valueColor || strcmp(last.value,row.value)) {
      canvas.fb = texture;
      canvas.setClip(SETUP_LEFT,0,SETUP_RIGHT,SETUP_ROW_H-1);
      canvas.fillRect(SETUP_LEFT,0,SETUP_WIDTH,SETUP_ROW_H,t.bg);
      row.paint(canvas,t,0,divider);
      indices[slot] = index;
      dividers[slot] = divider;
      rows[slot] = row;
      ++revision;
    }
    return texture;
  }
};

static SetupRowCache setupRowCache;

static bool streamSetupList(const Theme &t, bool force) {
  if (!setupRowCache.begin(t)) return false;
  SetItemId items[32];
  int count = getActiveSetupList(items);
  int maxScroll = count*SETUP_ROW_H-SETUP_VIEW_H;
  int scroll = constrain((int)lroundf(gApp.setupScroll),0,maxScroll);
  int first = scroll / SETUP_ROW_H;
  int last = (scroll + SETUP_VIEW_H - 1) / SETUP_ROW_H;
  const uint16_t *visible[5];
  for (int i = first; i <= last; ++i)
    visible[i-first] = setupRowCache.texture(t,SetupRow::read(items[i],t),i,i < count-1);
  static int sentScroll = -1;
  static uint32_t sentRevision = 0;
  if (!force && sentScroll == scroll && sentRevision == setupRowCache.revision) return true;

  constexpr int railX=417,railY=124,railWidth=44,railHeight=218;
  constexpr int viewWidth=railX+railWidth-SETUP_LEFT;
  cv.setClip(railX,railY,railX+railWidth-1,railY+railHeight-1);
  cv.fillRect(railX,railY,railWidth,railHeight,t.bg);
  drawArcScrollbar(t,scroll,maxScroll);
  cv.resetClip();

  uint16_t bg = AaCanvas::bswap(t.bg);
  uint32_t errors = sPanel->transportErrors();
  waitDisplayRefresh();
  // The labels and their position indicator share one panel RAM write.
  sPanel->drawGeneratedRegion(SETUP_LEFT,SETUP_LIST_TOP,viewWidth,SETUP_VIEW_H,
    [&](uint16_t *out,size_t at,size_t n) {
      while (n) {
        int y = at / viewWidth, x = at % viewWidth;
        int pos = y + scroll;
        size_t width = min(n, (size_t)(viewWidth-x));
        if (x < SETUP_WIDTH) {
          width = min(width, (size_t)(SETUP_WIDTH-x));
          const uint16_t *row = visible[pos / SETUP_ROW_H-first] +
                                (pos % SETUP_ROW_H)*AaCanvas::W + SETUP_LEFT + x;
          memcpy(out,row,width*2);
          int fade = min(y,SETUP_VIEW_H-1-y);
          if (fade < 22) {
            uint8_t alpha = 32*(22-fade)/22;
            for (size_t i=0;i<width;++i)
              if (out[i] != bg) out[i] = AaCanvas::bswap(AaCanvas::blend565(AaCanvas::bswap(out[i]),t.bg,alpha));
          }
        } else {
          int px = SETUP_LEFT + x, py = SETUP_LIST_TOP + y;
          if (px >= railX && py >= railY && py < railY+railHeight)
            memcpy(out,cv.fb+py*AaCanvas::W+px,width*2);
          else {
            if (px < railX) width = min(width, (size_t)(railX-px));
            for (size_t i=0;i<width;++i) out[i] = bg;
          }
        }
        at += width; n -= width; out += width;
      }
    });
  if (errors == sPanel->transportErrors()) {
    sentScroll = scroll;
    sentRevision = setupRowCache.revision;
  } else {
    sentScroll = -1;
  }
  cv.transferredPixels = viewWidth*SETUP_VIEW_H;
  // The streamed viewport bypasses both the canvas pixels and its retained damage history.
  cv.invalidateScene();
  return true;
}

// ============================================================================
// TOUCH GESTURE ENGINE (Smooth Horizontal Swipe + Inertial Vertical Scroll)
// ============================================================================
static float clampF(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static void drawCurrentScreen(const Theme &t, uint32_t now);

static void handleTap(int x, int y, uint32_t now) {
  if (gApp.screen == SCR_CLOCK) {
    if (gCfg.appMode == 1) gCfg.hikeClockFace = (gCfg.hikeClockFace + 1) % 3;
    else gCfg.carClockFace = (gCfg.carClockFace + 1) % 3;
    cfgSave(); audioPlay(SFX_TAP);
  } else if (gApp.screen == SCR_DRAG) {
    if (gApp.dragPhase == DRAG_WARN) {
      if (x >= CX - 118 && x <= CX + 118 && y >= 300 && y <= 394) {
        gApp.dragPhase = DRAG_SELECT; audioPlay(SFX_OK);
      }
    } else if (gApp.dragPhase == DRAG_SELECT) {
      if (y >= 114 && y <= 230) { gApp.dragTreeMode = true; beginSelectedDragMode(); }
      else if (y >= 244 && y <= 362) { gApp.dragTreeMode = false; beginSelectedDragMode(); }
    } else if (gApp.dragPhase == DRAG_DONE) {
      gApp.dragPhase = DRAG_SELECT; audioPlay(SFX_TAP);
    } else if (gApp.dragPhase == DRAG_RUN && gApp.gear < 6 && !gObd.connected) {
      // Manual upshift tap in Drag mode with NFS9 audio + shift callout
      gApp.totalShifts++;
      if (gApp.displayRpm >= getShiftLow() && gApp.displayRpm <= getShiftHigh()) {
        gApp.perfectShifts++;
        strcpy(gApp.calloutText, "完美换挡"); gApp.calloutCol = activeTheme().go;
        audioPlay(SFX_SHIFT_PERFECT);
      } else if (gApp.displayRpm < getShiftLow()) {
        strcpy(gApp.calloutText, "换挡过早"); gApp.calloutCol = activeTheme().amber;
        audioPlay(SFX_SHIFT_EARLY);
      } else {
        strcpy(gApp.calloutText, "换挡过慢"); gApp.calloutCol = activeTheme().danger;
        audioPlay(SFX_SHIFT_LATE);
      }
      gApp.calloutUntil = now + 950;
      gApp.gear++; gApp.prevGear = gApp.gear;
      gApp.rpm *= 0.68f;
    }
  } else if (gApp.screen == SCR_CHRONO) {
    if (gApp.swRunning) { gApp.swAccumMs += (now - gApp.swStartMs); gApp.swRunning = false; }
    else { gApp.swStartMs = now; gApp.swRunning = true; }
    audioPlay(SFX_TAP);
  } else if (gApp.screen == SCR_GMETER) {
    hwResetPeakG(); audioPlay(SFX_OK);
  } else if (gApp.screen == SCR_HIKE_NAV) {
    gApp.hikeScaleIdx = (gApp.hikeScaleIdx + 1) % 4; audioPlay(SFX_TAP);
  } else if (gApp.screen == SCR_HIKE_SOS) {
    int btnCy = gApp.sosActive ? 336 : 322;
    if (hypotf(x - CX, y - btnCy) <= 82.0f) {
      setSos(!gApp.sosActive,now);
    }
  } else if (gApp.screen == SCR_OBD) {
    if (y >= LIST_TOP && y <= LIST_BOT) {
      int idx = (int)((y - LIST_TOP + gApp.obdScroll) / OBD_ROW_H);
      if (idx == 0 && obdDtcLive() && gObd.dtcCount > 0) { bleObdRequestClearDtc(); }
    }
  } else if (gApp.screen == SCR_SETUP) {
    bool header = y <= 94 && abs(x - CX) <= 100;
    if (header) {
      if (gApp.setupSub != SUB_NONE) gApp.setupSub = SUB_NONE;
      else goToScreen(gApp.setupReturn);
      audioPlay(SFX_BACK);
      return;
    }
    if (gApp.setupSub == SUB_BLE) {
      if (y >= 108 && y <= 330 && abs(x - CX) <= 158) {
        int idx = (y - 108) / 74;
        if (idx >= 0 && idx < min(3, gBleCount)) { bleObdConnectIndex(idx); audioPlay(SFX_OK); }
      } else if (y >= 336 && y <= 408 && abs(x - CX) <= 137) {
        if (gObd.connected && x >= CX) { bleObdDisconnect(); audioPlay(SFX_BACK); }
        else { bleObdStartScan(); audioPlay(SFX_TAP); }
      }
    } else if (gApp.setupSub == SUB_NONE && y >= SETUP_LIST_TOP && y < LIST_BOT) {
      SetItemId items[32]; int cnt = getActiveSetupList(items);
      int position = y - SETUP_LIST_TOP + (int)lroundf(gApp.setupScroll);
      int idx = position / SETUP_ROW_H;
      if (idx < cnt && x >= SETUP_LEFT && x <= SETUP_RIGHT) triggerSetupAction(items[idx]);
    }
  }
}

static TouchReport readCstReport() {
#ifdef ARDUINO
  memset(sTouchRaw,0,sizeof(sTouchRaw));
  Wire.beginTransmission(I2C_ADDR_CST9217);Wire.write(0xd0);Wire.write(0x00);
  if(Wire.endTransmission()!=0) return {};
  // CST9217 needs time to latch the report address before the separate read.
  delayMicroseconds(2000);
  size_t got=Wire.requestFrom((uint8_t)I2C_ADDR_CST9217,(size_t)sizeof(sTouchRaw));
  if(got!=sizeof(sTouchRaw)) {while(Wire.available()) Wire.read();return {};}
  for(size_t i=0;i<sizeof(sTouchRaw);++i) sTouchRaw[i]=Wire.read();
  Wire.beginTransmission(I2C_ADDR_CST9217);
  const uint8_t ack[]={0xd0,0x00,0xab};Wire.write(ack,sizeof(ack));
  if(Wire.endTransmission()!=0) return {};
  return decodeCstReport(sTouchRaw,sizeof(sTouchRaw),gCfg.rotation);
#else
  int16_t x[2]={},y[2]={};int count=sTouch.getPoint(x,y,1);
  if(!sTouch.readValid) return {};
  return {count?TouchKind::Pressed:TouchKind::Released,x[0],y[0]};
#endif
}

static ScreenId swipeTarget(int direction, bool vertical) {
  if (vertical) return gApp.screen == SCR_SETUP ? gApp.setupReturn : SCR_SETUP;
  return adjacentScreen(-direction);
}

static void commitSwipe(int direction, bool vertical) {
  ScreenId target = swipeTarget(direction, vertical);
  if (target == SCR_SETUP) {
    gApp.setupReturn = gApp.screen;
    gApp.setupSub = SUB_NONE;
  }
  goToScreen(target);
  audioPlay(vertical && target != SCR_SETUP ? SFX_BACK : SFX_TAP);
}

static void advanceSwipe(uint32_t now) {
  swipe.advance(now);
  if (!swipe.active && swipe.endOffset != 0) commitSwipe(swipe.endOffset < 0 ? -1 : 1, swipe.vertical);
}

static void clearTouch() {
  gApp.touchDown = false;
  gApp.gesture = TouchGesture::Pending;
  gApp.swHoldActive = gApp.swHoldLocked = false;
  gApp.swDidLongReset = false;
}

static void cancelTouchGesture() {
  bool repaint = swipe.active || gApp.swHoldActive;
  clearTouch();
  gApp.ignoreTouch = gApp.wakeTouch = false;
  gApp.obdVel = gApp.setupVel = gApp.hwVel = 0;
  swipe.active = swipe.settling = false;
  if (repaint) cv.invalidatePanel();
}

static void finishTouch(uint32_t now, bool released) {
  stepChronoHold(now);
  TouchGesture gesture = gApp.gesture;
  bool tap = released && !gApp.swHoldLocked && !gApp.swDidLongReset && !gApp.moved && !gApp.tapBlocked;
  int dx = gApp.tLastX - gApp.tStartX, dy = gApp.tLastY - gApp.tStartY;
  if (!released || now - gApp.tLastMoveMs > 100)
    gApp.obdVel = gApp.setupVel = gApp.hwVel = 0;
  clearTouch();

  bool vertical = gesture == TouchGesture::OpenSetup || gesture == TouchGesture::CloseSetup;
  if (gesture == TouchGesture::Page || vertical) {
    int progress = vertical ? dy : dx;
    bool commit = released && (gesture == TouchGesture::OpenSetup ? dy <= -52 :
                  gesture == TouchGesture::CloseSetup ? dy >= 52 : abs(dx) >= 48);
    if (swipe.active) swipe.release(commit, now);
    else if (commit) commitSwipe(progress < 0 ? -1 : 1, vertical);
  } else if (released && gesture == TouchGesture::Back && dy >= 52) {
    gApp.setupSub = SUB_NONE;
    audioPlay(SFX_BACK);
  } else if (tap) {
    uint32_t duration = now - gApp.touchStartedMs;
    if (gApp.screen != SCR_SETUP || (duration >= 42 && duration <= 450))
      handleTap(gApp.tStartX, gApp.tStartY, now);
  }
}

static void pollTouch(uint32_t now) {
  if (!gHw.touchOk) return;
  // A missed or unusable release report must not leave the display between pages.
  uint32_t quiet = now - gApp.tLastMoveMs;
  if (gApp.touchDown && quiet >= (gApp.swHoldActive ? 1600u : gApp.moved ? 300u : 700u))
    finishTouch(now, false);
  if (quiet >= 300) gApp.ignoreTouch = gApp.wakeTouch = false;
  bool pinActive = (digitalRead(TP_INT) == LOW);
  // Read only a controller-ready report; polling an acknowledged report can read stale register data.
  if (!sTouchIrq && !pinActive) return;
#ifdef ARDUINO
  static uint32_t lastRead=0;
  if(now-lastRead<5) return;
  lastRead=now;
#endif
  if (!i2cLock(0)) return;
#ifdef ARDUINO
  noInterrupts();
#endif
  bool hadIrq=sTouchIrq;
  sTouchIrq = false;
#ifdef ARDUINO
  interrupts();
#endif
  TouchReport report=readCstReport();
  i2cUnlock();
  if(report.kind==TouchKind::Invalid) ++sTouchInvalid;
  else if(report.kind==TouchKind::Idle) ++sTouchIdle;
  else if(report.kind==TouchKind::Pressed) ++sTouchPressed;
  else if(report.kind==TouchKind::Released) ++sTouchReleased;
#ifdef ARDUINO
  static TouchKind lastKind=TouchKind::Idle;
  static uint32_t lastTrace=0;
  if(sTouchTrace && ((report.kind!=lastKind && now-lastTrace>=20) || now-lastTrace>=1000)) {
    Serial.printf("[TOUCH] ms=%lu kind=%u irq=%d edge=%d x=%d y=%d raw=",(unsigned long)now,
                  (unsigned)report.kind,pinActive,hadIrq,report.x,report.y);
    for(auto value:sTouchRaw) Serial.printf("%02x",value);
    Serial.println();lastTrace=now;lastKind=report.kind;
  }
#endif
  if(report.kind==TouchKind::Invalid || report.kind==TouchKind::Idle) return;
  if (!sTouchEnabled) { cancelTouchGesture(); return; }
  if (report.kind == TouchKind::Cancel) {
    if (gApp.touchDown) finishTouch(now, false);
    gApp.ignoreTouch = true;
    gApp.tLastMoveMs = now;
    return;
  }
  bool pressed = report.kind == TouchKind::Pressed;
  if (swipe.settling || gApp.ignoreTouch || gApp.wakeTouch) {
    if (swipe.settling) gApp.ignoreTouch = pressed;
    else if (!pressed) gApp.ignoreTouch = gApp.wakeTouch = false;
    gApp.tLastMoveMs = now;
    return;
  }

  if (!pressed) {
    if (gApp.touchDown) finishTouch(now, true);
    return;
  }

  int x = report.x, y = report.y;
  if (gCfg.hudMirror && gApp.screen != SCR_SETUP) x = 465 - x;
  gApp.lastActivityMs = now;
  if (gApp.screenOff) {
    wakeScreen();
    gApp.wakeTouch = true;
    gApp.tLastMoveMs = now;
    return;
  }

  if (!gApp.touchDown) {
    gApp.touchDown = true;
    gApp.tStartX = gApp.tLastX = x;
    gApp.tStartY = gApp.tLastY = y;
    gApp.touchStartedMs = gApp.tLastMoveMs = now;
    gApp.gesture = TouchGesture::Pending;
    gApp.moved = false;
    gApp.tapBlocked = gApp.screen == SCR_SETUP && (fabsf(gApp.setupVel) > 30 || fabsf(gApp.hwVel) > 30);
    gApp.obdVel = gApp.setupVel = gApp.hwVel = 0;
    if (gApp.screen == SCR_CHRONO) {
      gApp.swHoldActive = true;
      gApp.swHoldStart = now;
    }
    return;
  }

  uint32_t elapsed = now - gApp.tLastMoveMs;
  stepChronoHold(now);
  gApp.tLastMoveMs = now;
  if (gApp.swHoldLocked) return;
  int dx = x - gApp.tStartX, dy = y - gApp.tStartY;
  int ax = abs(dx), ay = abs(dy), movement = max(ax, ay);
  if (movement > 9) gApp.moved = true;
  bool newScroll = false;

  if (gApp.gesture == TouchGesture::Pending && movement >= 14 &&
      (abs(ax - ay) >= 6 || movement >= 30)) {
    gApp.swHoldActive = false;
    bool setup = gApp.screen == SCR_SETUP;
    bool scrollable = setup ? gApp.setupSub != SUB_BLE : gApp.screen == SCR_OBD;
    if (gApp.sosActive)
      gApp.gesture = TouchGesture::Ignore;
    else if (!setup && ay > ax && dy < 0 && gApp.tStartY >= 390 && abs(gApp.tStartX - CX) <= 122)
      gApp.gesture = TouchGesture::OpenSetup;
    else if (setup && ay > ax && dy > 0 && gApp.tStartY <= 94 && abs(gApp.tStartX - CX) <= 100)
      gApp.gesture = gApp.setupSub == SUB_NONE ? TouchGesture::CloseSetup : TouchGesture::Back;
    else if (ay > ax && scrollable && gApp.tStartY >= (setup ? SETUP_LIST_TOP : LIST_TOP)
             && gApp.tStartY < LIST_BOT) {
      gApp.gesture = TouchGesture::Scroll;
      newScroll = true;
    } else if (!setup && ax > ay)
      gApp.gesture = TouchGesture::Page;
    else
      gApp.gesture = TouchGesture::Ignore;

    if (gApp.gesture == TouchGesture::Page || gApp.gesture == TouchGesture::OpenSetup ||
        gApp.gesture == TouchGesture::CloseSetup) {
      // The list can bypass the framebuffer during scrolling; capture its current view on exit.
      if (gApp.gesture == TouchGesture::CloseSetup) drawCurrentScreen(activeTheme(),now);
      swipe.begin(cv.fb, gApp.gesture != TouchGesture::Page);
    }
  }

  if (swipe.active) {
    int offset = gApp.gesture == TouchGesture::OpenSetup ? min(0, dy) :
                 gApp.gesture == TouchGesture::CloseSetup ? max(0, dy) : dx;
    swipe.offset = constrain(offset, -465, 465);
  } else if (gApp.gesture == TouchGesture::Scroll) {
    float delta = (float)((newScroll ? gApp.tStartY : gApp.tLastY) - y);
    float seconds = max(0.01f, (newScroll ? now - gApp.touchStartedMs : elapsed) / 1000.0f);
    float *position, *velocity;
    int limit;
    if (gApp.screen == SCR_OBD) {
      position = &gApp.obdScroll; velocity = &gApp.obdVel;
      limit = max(0, OBD_ITEM_COUNT * OBD_ROW_H - LIST_VIEW_H);
    } else if (gApp.setupSub == SUB_HWCHECK) {
      position = &gApp.hwScroll; velocity = &gApp.hwVel;
      limit = HW_ITEM_COUNT * SETUP_ROW_H - SETUP_VIEW_H;
    } else {
      position = &gApp.setupScroll; velocity = &gApp.setupVel;
      SetItemId items[32];
      limit = getActiveSetupList(items) * SETUP_ROW_H - SETUP_VIEW_H;
    }
    *position = clampF(*position + delta, 0, limit);
    float estimate = clampF(delta / seconds, -1050, 1050);
    *velocity = 0.6f * *velocity + 0.4f * estimate;
  }
  gApp.tLastX = x;
  gApp.tLastY = y;
}

// ============================================================================
// PHYSICAL BUTTONS & RUNTIME STEPPING
// ============================================================================
static void pollButtons(uint32_t now, bool uiBusy) {
  if (hwPwrShortPressed(uiBusy)) {
    if (gApp.sosActive) return;
    if (gApp.screenOff) { wakeScreen(); return; }
    if (gApp.screen == SCR_CHRONO) {
      if (gApp.swRunning) { gApp.swAccumMs += (now - gApp.swStartMs); gApp.swRunning = false; }
      else { gApp.swStartMs = now; gApp.swRunning = true; }
      audioPlay(SFX_TAP);
    } else {
      sleepScreen();
    }
    return;
  }

  bool down = (digitalRead(BOOT_BTN_PIN) == LOW);
  if (gApp.sosActive) {
    if (down && !gApp.bootDown) {
      gApp.bootDown = true;
      gApp.bootDownMs = now;
      gApp.bootFired10s = false;
    } else if (down && !gApp.bootFired10s && now - gApp.bootDownMs >= 2000) {
      gApp.bootFired5s = gApp.bootFired10s = true;
      setSos(false,now);
    } else if (!down) {
      gApp.bootDown = false;
    }
    return;
  }
  if (down && !gApp.bootDown) {
    gApp.bootWakeOnly = gApp.screenOff;
    if (gApp.screenOff) wakeScreen();
    gApp.bootDown = true; gApp.bootDownMs = now;
    gApp.bootFired5s = false; gApp.bootFired10s = false;
  } else if (down && gApp.bootDown && !gApp.bootWakeOnly && gCfg.appMode == 1) {
    float sec = (now - gApp.bootDownMs) / 1000.0f;
    if (sec >= 5.0f && !gApp.bootFired5s) {
      gApp.bootFired5s = true;
      audioPlay(SFX_TAP);
    }
    if (sec >= 10.0f && !gApp.bootFired10s) {
      gApp.bootFired10s = true;
      setSos(true,now);
    }
  } else if (!down && gApp.bootDown) {
    uint32_t held = now - gApp.bootDownMs;
    diagnosticLog("BUTTON", "boot_release_ms=%lu page=%u mode=%u wake=%d sos=%d", (unsigned long)held,gApp.screen,gCfg.appMode,gApp.bootWakeOnly,gApp.sosActive);
    gApp.bootDown = false;
    if (gApp.bootWakeOnly) return;
    if (gCfg.appMode == 1 && held >= 10000 && !gApp.bootFired10s) {
      setSos(true,now);
      return;
    }
    if (gCfg.appMode == 1 && held >= 5000 && held < 10000) {
      gApp.hikeTrackBack = !gApp.hikeTrackBack;
      if (!hikeDemo() && gCrumbCount < 2) gApp.hikeTrackBack = false;
      gApp.hikeReturnCount = gCrumbCount;
      goToScreen(SCR_HIKE_NAV);
      strcpy(gApp.hikeToast, !hikeDemo() && gCrumbCount < 2 ? "等待轨迹记录" :
                             (gApp.hikeTrackBack ? "已开启原路返航" : "恢复向前导航"));
      gApp.hikeToastCol = activeTheme().signal;
      gApp.hikeToastUntil = now + 1800;
      audioPlay(SFX_OK);
      return;
    }
    if (held > 30 && held < 1200) {
      if (gApp.screenOff) { wakeScreen(); return; }
      if (gApp.screen == SCR_SETUP) {
        if (gApp.setupSub != SUB_NONE) gApp.setupSub = SUB_NONE;
        else goToScreen(gApp.setupReturn);
        audioPlay(SFX_BACK);
      } else if (gCfg.appMode == 0) {
        goToScreen(adjacentScreen(1)); audioPlay(SFX_TAP);
      } else {
        if (!gHw.gpsFix) {
          strcpy(gApp.hikeToast, "等待定位后打点");
          gApp.hikeToastCol = activeTheme().amber;
          gApp.hikeToastUntil = now + 1600;
          goToScreen(SCR_HIKE_NAV);
          return;
        }
        hwDropWaypoint();
        goToScreen(SCR_HIKE_NAV);
        strcpy(gApp.hikeToast, "已记下当前路点");
        gApp.hikeToastCol = activeTheme().go;
        gApp.hikeToastUntil = now + 1600;
        audioPlay(SFX_OK);
      }
    }
  }
}

static void stepLiveDrag(float dt, uint32_t now) {
  if (gApp.dragPhase != DRAG_STAGING && gApp.dragPhase != DRAG_ARMED &&
      gApp.dragPhase != DRAG_RUN) return;
  if (!obdLive()) {
    gApp.dragPhase = DRAG_SELECT;
    return;
  }
  if (gApp.dragPhase == DRAG_STAGING) {
    if (gObd.speedKmh >= 2) {
      gApp.dragPhase = DRAG_SELECT;
      audioPlay(SFX_WARN);
      return;
    }
    gApp.stageTimer += dt;
    int lights = constrain((int)((gApp.stageTimer - 0.5f) / 0.9f) + 1, 0, 5);
    if (lights > gApp.stageStep) { gApp.stageStep = lights; audioPlay(SFX_F1_LIGHT); }
    if (gApp.stageTimer >= 4.1f + gApp.stageHoldDur) {
      gApp.stageStep = 6;
      gApp.dragPhase = DRAG_RUN;
      gApp.dragStartMs = now;
      audioPlay(SFX_F1_GO);
    }
  } else if (gApp.dragPhase == DRAG_ARMED && gObd.speedKmh >= 2) {
    gApp.dragPhase = DRAG_RUN;
    gApp.dragStartMs = gObd.speedMs;
    audioPlay(SFX_F1_GO);
  }
  if (gApp.dragPhase == DRAG_RUN) {
    gApp.dragTime = (now - gApp.dragStartMs) / 1000.0f;
    gApp.dragPeakG = max(gApp.dragPeakG, hypotf(gHw.latG, gHw.longG));
    if (gApp.lastSpeedMs != gObd.speedMs) {
      float *splits[] = {&gApp.split60, &gApp.split100, &gApp.split120};
      const float thresholds[] = {60, 100, 120};
      for (int i = 0; i < 3; ++i) {
        if (*splits[i] != 0 || gObd.speedKmh < thresholds[i]) continue;
        float elapsed = (int32_t)(gObd.speedMs - gApp.dragStartMs) / 1000.0f;
        if (gApp.lastSpeedMs && gObd.speedKmh > gApp.lastSpeed) {
          float fraction = (gObd.speedKmh - thresholds[i]) / (gObd.speedKmh - gApp.lastSpeed);
          elapsed -= fraction * (gObd.speedMs - gApp.lastSpeedMs) / 1000.0f;
        }
        *splits[i] = max(0.001f, elapsed);
      }
      if (gApp.split120 > 0) {
        gApp.dragPhase = DRAG_DONE;
        if (gCfg.pb100 <= 0 || gApp.split100 < gCfg.pb100) {
          gCfg.pb100 = gApp.split100;
          cfgSave();
        }
        audioPlay(SFX_FINISH);
      }
    }
  }
  gApp.lastSpeedMs = gObd.speedMs;
  gApp.lastSpeed = gObd.speedKmh;
}

static void stepRuntime(float dt, uint32_t now) {
  stepChronoHold(now);
  // Stop at a list edge so it cannot keep consuming frames after the fling lands.
  if (gApp.gesture != TouchGesture::Scroll) {
    auto coast = [dt](float &position, float &velocity, float limit) {
      if (fabsf(velocity) <= 6.0f) { velocity = 0; return; }
      position = clampF(position + velocity * dt, 0, limit);
      if (position == 0 || position == limit) velocity = 0;
      else velocity *= powf(0.035f, dt);
    };
    coast(gApp.obdScroll, gApp.obdVel, max(0, OBD_ITEM_COUNT * OBD_ROW_H - LIST_VIEW_H));
    if (gApp.setupVel != 0) {
      SetItemId items[32];
      coast(gApp.setupScroll, gApp.setupVel, getActiveSetupList(items) * SETUP_ROW_H - SETUP_VIEW_H);
    }
    coast(gApp.hwScroll, gApp.hwVel, HW_ITEM_COUNT * SETUP_ROW_H - SETUP_VIEW_H);
  }

  // Telemetry: real BLE OBD-II OR Desk Demo simulator
  if (obdLive()) {
    gApp.speedKmh += (gObd.speedKmh - gApp.speedKmh) * min(1.0f, dt * 10.0f);
    gApp.rpm = gObd.rpm;
    gApp.coolantC = (float)gObd.coolantC;
    gApp.gear = gObd.gear;
  } else if (gCfg.demoMode && !gObd.connected) {
    if (gApp.screen == SCR_DRAG && gApp.dragPhase == DRAG_STAGING) {
      gApp.stageTimer += dt;
      if (gApp.stageTimer >= 0.5f) {
        int tgt = min(5, (int)((gApp.stageTimer - 0.5f) / 0.9f) + 1);
        if (tgt > gApp.stageStep) { gApp.stageStep = tgt; audioPlay(SFX_F1_LIGHT); }
      }
      gApp.rpm += (3400.0f - gApp.rpm) * min(1.0f, dt * 4.0f);
      gApp.speedKmh = 0;
      if (gApp.stageTimer >= 4.1f + gApp.stageHoldDur) {
        gApp.stageStep = 6; gApp.dragPhase = DRAG_RUN; gApp.lightsOutAt = now;
        gApp.gear = 1; gApp.prevGear = 1;
        audioPlay(SFX_F1_GO);
      }
    } else if (gApp.screen == SCR_DRAG && gApp.dragPhase == DRAG_ARMED) {
      gApp.speedKmh = 0; gApp.rpm = 850.0f;
      gApp.stageTimer += dt;
      if (gApp.stageTimer > 1.2f) { // Auto-start demo launch after 1.2s armed
        gApp.dragPhase = DRAG_RUN; gApp.gear = 1; gApp.prevGear = 1;
        audioPlay(SFX_F1_GO);
      }
    } else if (gApp.screen == SCR_DRAG && gApp.dragPhase == DRAG_RUN) {
      gApp.dragTime += dt;
      gApp.speedKmh += dt * (22.0f - gApp.speedKmh * 0.06f);
      float gr[7] = {0, 155, 96, 68, 52, 40, 32};
      gApp.rpm = constrain(1200.0f + gApp.speedKmh * gr[constrain(gApp.gear, 1, 6)], 900.0f, (float)getMaxRpm());
      if (gApp.rpm > getShiftHigh() && gApp.gear < 5) {
        gApp.gear++; gApp.prevGear = gApp.gear; gApp.totalShifts++; gApp.perfectShifts++;
        strcpy(gApp.calloutText, "完美换挡"); gApp.calloutCol = activeTheme().go;
        gApp.calloutUntil = now + 850;
        audioPlay(SFX_SHIFT_PERFECT);
      }
      if (gApp.split60 == 0 && gApp.speedKmh >= 60.0f) gApp.split60 = gApp.dragTime;
      if (gApp.split100 == 0 && gApp.speedKmh >= 100.0f) {
        gApp.split100 = gApp.dragTime;
      }
      float curG = hypotf(gHw.latG, gHw.longG);
      if (curG > gApp.dragPeakG) gApp.dragPeakG = max(curG, 0.62f);
      if (gApp.speedKmh >= 120.0f) {
        gApp.split120 = gApp.dragTime; gApp.dragPhase = DRAG_DONE;
        audioPlay(SFX_FINISH);
      }
    } else {
      // Lively Desk Demo cruising/acceleration cycle with real NFS9 upshift/downshift audio
      gApp.demoPhase += dt;
      if (gApp.demoPhase > 15.0f) gApp.demoPhase -= 15.0f;
      float targetSpd = (gApp.demoPhase < 9.8f) ? (gApp.demoPhase / 9.8f) * 145.0f
                      : (gApp.demoPhase < 13.5f ? 145.0f * (1.0f - (gApp.demoPhase - 9.8f) / 3.7f) : 0.0f);
      gApp.speedKmh += (targetSpd - gApp.speedKmh) * min(1.0f, dt * 6.0f);
      int ng = (gApp.speedKmh > 116) ? 5 : (gApp.speedKmh > 84) ? 4 : (gApp.speedKmh > 54) ? 3 : (gApp.speedKmh > 26) ? 2 : 1;
      if (ng != gApp.prevGear && gCfg.appMode == 0) {
        audioPlay(ng > gApp.prevGear ? SFX_SHIFT_UP : SFX_SHIFT_DOWN);
        gApp.prevGear = ng;
      }
      gApp.gear = ng;
      static const float kGr[6] = {0, 155, 96, 68, 52, 40};
      gApp.rpm = constrain(800.0f + gApp.speedKmh * kGr[ng], 780.0f, (float)getMaxRpm() * 0.96f);
    }
  } else {
    gApp.speedKmh = 0; gApp.rpm = 0; gApp.gear = 0;
  }
  if (gObd.connected || !gCfg.demoMode) stepLiveDrag(dt, now);
  if (gCfg.appMode == 1 && gHw.gpsFix && gApp.hikeTrackBack && now - gApp.lastNavCheck >= 1000) {
    gApp.lastNavCheck = now;
    HikeSample s = getHikeSample();
    float nearest = 1e20f, walked = 0;
    int count = min(gCrumbCount, gApp.hikeReturnCount);
    for (int i = 1; i < count; ++i) {
      const BreadcrumbPt &a = gCrumbs[i-1], &b = gCrumbs[i];
      float dx = b.x - a.x, dy = b.y - a.y;
      float len2 = dx*dx + dy*dy;
      float u = len2 > 0 ? constrain(((s.x-a.x)*dx+(s.y-a.y)*dy)/len2, 0.0f, 1.0f) : 0;
      float off = hypotf(s.x-a.x-u*dx, s.y-a.y-u*dy);
      float len = sqrtf(len2);
      if (off < nearest) { nearest = off; gApp.hikeReturnM = walked + u*len; }
      walked += len;
    }
    gApp.hikeOffM = count >= 2 ? nearest : 0;
    static uint32_t lastWarning = 0;
    if (gCfg.hikeOffAlert && gApp.hikeOffM > 30 && gApp.screen == SCR_HIKE_NAV && now - lastWarning >= 3000) {
      lastWarning = now;
      audioPlay(SFX_WARN);
    }
  }
  if (gHw.gpsFix && gHw.gpsSpeedKmh > 3)
    gApp.hikeHeading = gHw.gpsCourseDeg * DEG2RAD;

  const uint32_t sleepMs[] = {0, 30000, 120000, 300000};
  if (!gApp.sosActive && sleepMs[gCfg.sleepTimeout % 4] &&
      now - gApp.lastActivityMs > sleepMs[gCfg.sleepTimeout % 4]) sleepScreen();

  // Smooth exponential RPM display damping (eliminates abrupt shift jumps)
  gApp.displayRpm += (gApp.rpm - gApp.displayRpm) * min(1.0f, dt * 11.0f);

  // Record G-meter trail
  if (now - gApp.gTrailLastMs >= 60) {
    gApp.gTrailLastMs = now;
    if (gApp.gTrailCount < 12) {
      gApp.gTrailX[gApp.gTrailCount] = gHw.latG;
      gApp.gTrailY[gApp.gTrailCount] = gHw.longG;
      gApp.gTrailCount++;
    } else {
      memmove(gApp.gTrailX, gApp.gTrailX + 1, 11 * sizeof(float));
      memmove(gApp.gTrailY, gApp.gTrailY + 1, 11 * sizeof(float));
      gApp.gTrailX[11] = gHw.latG; gApp.gTrailY[11] = gHw.longG;
    }
  }

  // Outdoor demo walk + Live SOS Morse audio sync
  if (gCfg.appMode == 1 && hikeDemo()) {
    float dir = gApp.hikeTrackBack ? -1.0f : 1.0f;
    int seg = constrain((int)gApp.demoHikeProg, 0, kDemoTrailN - 2);
    float target = atan2f((kDemoTrail[seg+1].x-kDemoTrail[seg].x)*dir,
                         (kDemoTrail[seg+1].y-kDemoTrail[seg].y)*dir);
    float dh = remainderf(target - gApp.hikeHeading, 6.2831853f);
    gApp.hikeHeading += dh * min(1.0f, dt * 4.5f);
    gApp.demoHikeProg += dir * dt * 0.24f;
    if (gApp.demoHikeProg >= kDemoTrailN - 1.01f) { gApp.demoHikeProg = kDemoTrailN - 1.01f; gApp.hikeTrackBack = true; }
    else if (gApp.demoHikeProg <= 0.01f) { gApp.demoHikeProg = 0.01f; gApp.hikeTrackBack = false; }
  }
  if (gApp.sosActive) updateSos(now);
}

// ============================================================================
// ARDUINO SETUP & MAIN LOOP
// ============================================================================
static void drawCurrentScreen(const Theme &t, uint32_t now) {
  cv.beginFrame((unsigned)gApp.screen | (unsigned)gCfg.appMode << 8);
  cv.resetClip();
  cv.clear(t.bg);
    switch (gApp.screen) {
      case SCR_CLOCK:
        if (gCfg.appMode == 1) drawDialHikeClock(t);
        else drawDialCarClock(t);
        break;
      case SCR_DIGITAL:  drawDialDigital(t);     break;
      case SCR_ANALOG:   drawDialAnalog(t);      break;
      case SCR_RPM:      drawDialRpm(t, now);    break;
      case SCR_DRAG:     drawDialDrag(t, now);   break;
      case SCR_CHRONO:   drawDialChrono(t, now); break;
      case SCR_GMETER:   drawDialGForce(t);      break;
      case SCR_OBD:      drawDialOBD(t);         break;
      case SCR_HIKE_NAV: drawDialHikeNav(t, now); break;
      case SCR_HIKE_ALT: drawDialHikeAlt(t);     break;
      case SCR_HIKE_SOS: drawDialHikeSos(t); break;
      case SCR_SETUP:    drawDialSetup(t, now);  break;
    }

    if (gCfg.appMode == 0 && gApp.screen != SCR_SETUP && gApp.screen != SCR_OBD && obdLive()) {
      const int tempLimits[] = {105, 100, 110, 0};
      int limit = tempLimits[gCfg.tempWarnIdx % 4];
      bool hot = limit && gObd.rowUpdatedMs[1] && gApp.coolantC >= limit;
      if (hot || (obdDtcLive() && gObd.dtcCount > 0)) {
        char message[32];
        if (hot) snprintf(message, sizeof(message), "高温 %d°C", (int)gApp.coolantC);
        else snprintf(message, sizeof(message), "故障 %s", gObd.dtcCode);
        cv.fillRoundRect(CX - 90, 26, 180, 36, 18, t.surface);
        cv.drawRoundRect(CX - 90, 26, 180, 36, 18, 1.5f, t.danger);
        cv.fillCircle(CX - 68, 44, 4, t.danger, (uint8_t)(18+14*sinf(now*0.012f)));
        cv.drawText(message, CX+10, 44, uiFont20(), t.danger);
      }
    }
    drawPageDots(t);
    // Physical BOOT hold ring in Hike mode (5s TrackBack / 10s SOS)
    if (!swipe.active && !gApp.sosActive && gCfg.appMode == 1 && gApp.bootDown && !gApp.bootWakeOnly && (now - gApp.bootDownMs) > 300) {
      float sec = (now - gApp.bootDownMs) / 1000.0f;
      bool st2 = (sec >= 5.0f);
      float frac = st2 ? constrain((sec - 5.0f) / 5.0f, 0.0f, 1.0f) : constrain(sec / 5.0f, 0.0f, 1.0f);
      uint16_t rc = st2 ? t.danger : t.amber;
      cv.drawThickArc(CX, CY, 224, -90.0f, -90.0f + frac * 360.0f, 6.0f, rc, true);
      cv.fillRoundRect(CX - 133, 45, 266, 48, 24, t.surface);
      cv.drawRoundRect(CX - 133, 45, 266, 48, 24, 1.6f, rc);
      cv.drawText(st2 ? "放开返航" : "原路回家",CX-111,69,uiFont26(),t.bone,-1);
      char seconds[20];
      snprintf(seconds,sizeof(seconds),st2 ? "SOS %.1f" : "%.1fs",
               max(0.0f,(st2 ? 10.0f : 5.0f)-sec));
      cv.drawText(seconds,CX+111,69,uiFont26(),t.bone,1);
    }

    if (!cv.endFrame()) {
      bool enabled = cv.retainedEnabled;
      cv.retainedEnabled = false;
      drawCurrentScreen(t, now);
      cv.retainedEnabled = enabled;
    }
}

static void drawSwipeTarget(ScreenId target, const Theme &t, uint32_t now) {
  ScreenId source = gApp.screen;
  SetupSub sub = gApp.setupSub;
  DragPhase phase = gApp.dragPhase;
  bool bootDown = gApp.bootDown;
  gApp.screen = target;
  gApp.setupSub = SUB_NONE;
  gApp.bootDown = false;
  if (target == SCR_DRAG && phase != DRAG_RUN && phase != DRAG_STAGING)
    gApp.dragPhase = DRAG_WARN;
  drawCurrentScreen(t,now);
  gApp.screen = source;
  gApp.setupSub = sub;
  gApp.bootDown = bootDown;
  gApp.dragPhase = phase;
}

class SwipePreviews {
  struct Page {
    uint16_t *pixels = nullptr;
    ScreenId source = SCR_SETUP, target = SCR_SETUP;
    const Theme *theme = nullptr;
    uint32_t capturedMs = 0;

    bool matches(ScreenId next, const Theme &t) const {
      return theme == &t && source == gApp.screen && target == next;
    }
  } pages[2], pending;
  AaCanvas canvas;
  int building = 0;

  static int index(int direction) { return direction > 0 ? 0 : 1; }

public:
  bool unavailable = false;
  uint32_t hits = 0, waits = 0;

  const uint16_t *ready(int direction, ScreenId target, const Theme &t, uint32_t now) const {
    const Page &page = pages[index(direction)];
    return page.matches(target,t) && now - page.capturedMs < 4000 ? page.pixels : nullptr;
  }

  void warm(const Theme &t, uint32_t now, int requestedDirection = 0) {
    if (unavailable) return;
    int direction = requestedDirection;
    if (!direction) {
      if (building && pending.matches(swipeTarget(building,false),t)) {
        direction = building;
      } else {
        for (int side : {-1,1}) {
          const Page &page = pages[index(side)];
          if (!page.matches(swipeTarget(side,false),t) || now - page.capturedMs >= 2000) {
            direction = side;
            break;
          }
        }
      }
    }
    if (!direction) return;
    ScreenId target = swipeTarget(direction,false);
    if (direction != building || !pending.matches(target,t)) {
      if (!pending.pixels)
        pending.pixels = (uint16_t *)heap_caps_malloc(AaCanvas::W * AaCanvas::H * 2,
                                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!canvas.beginPreview(pending.pixels)) { unavailable = true; return; }
      pending.source = gApp.screen;
      pending.target = target;
      pending.theme = &t;
      pending.capturedMs = now;
      // Record offscreen so the current page stays usable until the gesture commits.
      std::swap(cv,canvas);
      drawSwipeTarget(target,t,now);
      std::swap(cv,canvas);
      if (!canvas.previewRecorded()) { unavailable = true; return; }
      building = direction;
      return;
    }
    if (canvas.paintPreviewBand()) {
      // Keep the preceding complete snapshot available while refreshing it.
      std::swap(pages[index(direction)],pending);
      building = 0;
    }
  }
};

static SwipePreviews swipePreviews;

#ifdef ARDUINO
static void recordDiagnostics(uint32_t now) {
  if (!diagnosticEnabled()) return;
  static uint32_t lastSample=0,lastUi=0,lastContext=UINT32_MAX;
  uint32_t context=gApp.screen|(gCfg.appMode<<4)|(gApp.setupSub<<5)|(gCfg.rotation<<8)|
                   (gCfg.hudMirror?1UL<<10:0)|(gApp.screenOff?1UL<<11:0)|
                   (swipe.active?1UL<<12:0)|(gApp.touchDown?1UL<<13:0)|
                   (uint32_t(gApp.gesture)<<14)|(gCfg.demoMode?1UL<<18:0);
  bool moving=swipe.active || gApp.touchDown || gApp.setupVel || gApp.obdVel || gApp.hwVel;
  if (context!=lastContext || now-lastUi>=(moving?100U:1000U)) {
    lastContext=context;lastUi=now;
    diagnosticLog("UI", "page=%u mode=%u sub=%u car_skin=%u hike_theme=%u clock_face=%u rotation=%u mirror=%d off=%d demo=%d swipe=%d target=%u vertical=%d offset=%d presented=%d settling=%d touch=%d x=%d y=%d gesture=%u setup_y=%.1f obd_y=%.1f hw_y=%.1f ui_speed=%.1f ui_rpm=%.1f sos=%d",
      gApp.screen,gCfg.appMode,gApp.setupSub,gCfg.carSkin,gCfg.hikeTheme,
      gCfg.appMode?gCfg.hikeClockFace:gCfg.carClockFace,gCfg.rotation,gCfg.hudMirror,gApp.screenOff,gCfg.demoMode,
      swipe.active,swipe.active?swipeTarget(swipe.direction,swipe.vertical):gApp.screen,swipe.vertical,
      swipe.offset,swipe.presentedOffset,swipe.settling,gApp.touchDown,gApp.tLastX,gApp.tLastY,unsigned(gApp.gesture),
      gApp.setupScroll,gApp.obdScroll,gApp.hwScroll,gApp.speedKmh,gApp.rpm,gApp.sosActive);
  }
  if (now-lastSample<1000) return;
  lastSample=now;
  gpsRecordStatus();
  int y,m,d,wd,h,n,s;hwGetLocalTime(y,m,d,wd,h,n,s);
  diagnosticLog("SYSTEM", "local=%04d-%02d-%02dT%02d:%02d:%02d tz=%d gps_clock=%d rtc=%d pmu=%d battery_present=%d battery_mv=%d battery_pct=%d charging=%d usb=%d pmu_c=%.1f sd=%d heap=%u psram=%u audio=%d volume=%u lat_g=%.3f long_g=%.3f",
    y,m,d,h,n,s,gCfg.tzOffset,gHw.rtcSyncedFromGps,gHw.rtcOk,gHw.pmuOk,gHw.batPresent,gHw.batMv,gHw.batPct,
    gHw.charging,gHw.usbPresent,gHw.pmuTempC,gHw.sdOk,ESP.getFreeHeap(),ESP.getFreePsram(),gHw.audioOk,gCfg.volume,gHw.latG,gHw.longG);
  diagnosticLog("DISPLAY", "te_edges=%lu period_us=%lu aligned=%lu fallback=%lu max_phase_us=%lu lcd_errors=%lu cache_hits=%lu cache_waits=%lu touch_pressed=%lu touch_released=%lu touch_invalid=%lu",
    (unsigned long)sTeEdges,(unsigned long)sTePeriodUs,(unsigned long)sTeSyncCount,(unsigned long)sTeMisses,
    (unsigned long)sTeMaxLeadUs,(unsigned long)sPanel->transportErrors(),(unsigned long)swipePreviews.hits,
    (unsigned long)swipePreviews.waits,(unsigned long)sTouchPressed,(unsigned long)sTouchReleased,(unsigned long)sTouchInvalid);
}

static void pollUsbDiagnostics() {
  static char line[80];
  static uint8_t used=0;
  static bool overflow=false;
  for(int budget=0;budget<80 && Serial.available();++budget) {
    char c=Serial.read();
    if(c=='\r') continue;
    if(c!='\n') {
      if(used<sizeof(line)-1) line[used++]=c;
      else overflow=true;
      continue;
    }
    line[used]='\0';
    if(!overflow) {
      if(!strncmp(line,"log export ",11)) {
        exportLogs(line+11);
      } else if(!strcmp(line,"log status")) {
        diagnosticStatus();
      } else if(!strcmp(line,"log tail")) {
        diagnosticTail();
      } else if(!strcmp(line,"obd scan")) {
        bleObdStartScan();Serial.println("[DIAG] scan queued");
      } else if(!strncmp(line,"obd connect ",12)) {
        Serial.printf("[DIAG] connect queued=%d name=%s\n",bleObdConnectName(line+12),line+12);
      } else if(!strcmp(line,"obd status")) {
        Serial.printf("[DIAG] fw=%s mode=%u skin=%u hike_theme=%u page=%u rot=%u mirror=%d connected=%d connecting=%d scanning=%d listed=%d rpm=%.0f rpm_age=%ld speed=%.0f speed_age=%ld voltage=%.1f voltage_age=%ld status=%s\n",
                      FW_VERSION,gCfg.appMode,gCfg.carSkin,gCfg.hikeTheme,gApp.screen,gCfg.rotation,gCfg.hudMirror,
                      gObd.connected,gObd.connecting,gObd.scanning,gBleCount,gObd.rpm,
                      gObd.rpmMs?(long)(millis()-gObd.rpmMs):-1L,gObd.speedKmh,
                      gObd.speedMs?(long)(millis()-gObd.speedMs):-1L,gObd.voltageV,
                      gObd.rowUpdatedMs[3]?(long)(millis()-gObd.rowUpdatedMs[3]):-1L,gObd.statusText);
      } else if(!strcmp(line,"gps status")) {
        gpsPrintStatus();
      } else if(!strcmp(line,"gps reset")) {
        gpsRequestReset();Serial.println("[DIAG] GPS reset queued");
      } else if(!strcmp(line,"gps trace on") || !strcmp(line,"gps trace off")) {
        gpsSetTrace(!strcmp(line,"gps trace on"));Serial.println("[DIAG] GPS trace updated");
      } else if(!strcmp(line,"ui leica")) {
        gCfg.carSkin=0;cfgSave();cv.invalidatePanel();
        Serial.println("[DIAG] car theme=LEICA saved");
      } else if(!strcmp(line,"audio status")) {
        audioPrintStatus();
      } else if(!strcmp(line,"audio test")) {
        audioPlay(SFX_SHIFT_UP);
      } else if(!strcmp(line,"display status")) {
        Serial.printf("[LCD] te_edges=%lu period_us=%lu aligned=%lu fallback=%lu max_phase_us=%lu errors=%lu swipe_hits=%lu swipe_waits=%lu\n",
                      (unsigned long)sTeEdges,(unsigned long)sTePeriodUs,(unsigned long)sTeSyncCount,
                      (unsigned long)sTeMisses,(unsigned long)sTeMaxLeadUs,(unsigned long)sPanel->transportErrors(),
                      (unsigned long)swipePreviews.hits,(unsigned long)swipePreviews.waits);
      } else if(!strcmp(line,"touch trace on")) {
        sTouchTrace=true;Serial.println("[DIAG] touch trace=1");
      } else if(!strcmp(line,"touch trace off")) {
        sTouchTrace=false;Serial.println("[DIAG] touch trace=0");
      } else if(!strcmp(line,"touch off") || !strcmp(line,"touch on")) {
        sTouchEnabled=!strcmp(line,"touch on");cancelTouchGesture();
        Serial.printf("[DIAG] touch enabled=%d\n",sTouchEnabled);
      } else if(!strcmp(line,"touch status")) {
        Serial.printf("[DIAG] touch enabled=%d pressed=%lu released=%lu invalid=%lu idle=%lu\n",
                      sTouchEnabled,(unsigned long)sTouchPressed,(unsigned long)sTouchReleased,
                      (unsigned long)sTouchInvalid,(unsigned long)sTouchIdle);
      }
    }
    used=0;overflow=false;return;
  }
}
#endif

void setup() {
  Serial.setTxBufferSize(8192);
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  diagnosticInit();
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  cfgLoad();

  // 1. Power up AXP2101 BLDO1 (3.3V AMOLED rail) + explicit LiPo USB charging + TCA9554 GPS_RST
  hwEarlyPowerInit();

  // 2. Initialize 466x466 CO5300 AMOLED at 80MHz QSPI & Big-Endian PSRAM AA Canvas
  if (!sPanel->begin(LCD_QSPI_HZ) || !cv.begin()) {
    Serial.println("[SYS] Display/PSRAM initialization failed; check board target and power.");
    for (;;) delay(1000);
  }
  pinMode(LCD_TE,INPUT);
  attachInterrupt(digitalPinToInterrupt(LCD_TE),onDisplayTear,RISING);
  sBus->writeC8D8(CO5300_WC_TEARON,0x00);
  sPanel->setBrightness(hwBrightnessValue());
  const Theme &bt = activeTheme();
  cv.clear(bt.bg);
  cv.fillCircle(CX, CY - 34, 8.0f, bt.signal);
  cv.drawText("ROUNDOBD", CX, CY + 10, uiFont34(), bt.bone, 0, 2);
  cv.flush(sPanel, gCfg.rotation, gCfg.hudMirror && gApp.screen != SCR_SETUP);

  // 3. Initialize CST9217 touch (reset() required after begin() to exit command mode)
  sTouch.setPins(TP_RESET, TP_INT);
  for (int i = 0; i < 3 && !gHw.touchOk; i++) {
    gHw.touchOk = sTouch.begin(Wire, I2C_ADDR_CST9217, IIC_SDA, IIC_SCL);
    if (!gHw.touchOk) delay(120);
  }
  if (gHw.touchOk) {
    sTouch.reset();
    delay(50);
    sTouch.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
    applyHardwareRotation();
    pinMode(TP_INT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TP_INT), onTouchIsr, FALLING);
  }

  // 4. Initialize RTC, IMU, SD, ES8311 Audio, LC76G GNSS, and BLE OBD-II client
  hwInitPeripherals();
  bleObdBegin();
  hwPoll(0.02f); // Populate immediate battery/USB/charging telemetry on boot

  gApp.screen = (gCfg.appMode == 1) ? SCR_HIKE_NAV : SCR_CLOCK;
  gApp.lastActivityMs = millis();
  audioPlay(SFX_OK);
  diagnosticPrintf("[SYS] RoundOBD AA ready | PMU=%d bat=%dmV(%d%%) chg=%d usb=%d | TP=%d RTC=%d IMU=%d SD=%d(%luMB) AUD=%d\n",
                gHw.pmuOk, gHw.batMv, gHw.batPct, gHw.charging, gHw.usbPresent,
                gHw.touchOk, gHw.rtcOk, gHw.imuOk, gHw.sdOk, (unsigned long)gHw.sdTotalMB, gHw.audioOk);
}

void loop() {
  static uint32_t lastMs = millis();
  static uint32_t nextFrameUs = micros(), lastFrameSlot = 0;
  static const uint16_t *swipeTargetPixels = nullptr;
  static int waitingDirection = 0;
  uint32_t now = millis();
  float dt = constrain((now - lastMs) / 1000.0f, 0.001f, 0.05f);
  lastMs = now;
  pollUsbDiagnostics();

  pollTouch(now);
  bool listMotion = gApp.gesture == TouchGesture::Scroll || gApp.setupVel != 0 ||
                    gApp.hwVel != 0 || gApp.obdVel != 0;
  bool directMotion = gApp.touchDown || swipe.active;
  hwPoll(dt, directMotion || listMotion || gApp.bootDown);
  pollButtons(now, directMotion || listMotion || gApp.bootDown);
  stepRuntime(dt, now);
  recordDiagnostics(now);

  uint32_t frameNowUs = micros();
  if (gApp.screenOff) nextFrameUs = frameNowUs;
  uint32_t refresh = displayRefreshStamp(frameNowUs);
  uint32_t slot = sTeEdges;
  bool motion = swipe.active || (gApp.screen == SCR_SETUP && gApp.setupSub == SUB_NONE && listMotion);
  // Prepare motion before the approaching edge. The DMA submission still waits for that edge.
  if (refresh && motion && (int32_t)(frameNowUs-refresh) >= (int32_t)sTePeriodUs-6000)
    ++slot;
  bool frameDue = refresh ? (int32_t)(slot-lastFrameSlot) > 0 : (int32_t)(frameNowUs-nextFrameUs) >= 0;
  if (!gApp.screenOff && frameDue) {
    if (refresh) {
      lastFrameSlot = slot;
      nextFrameUs = frameNowUs + 16667;
    } else {
      nextFrameUs += 16667;
      if ((int32_t)(frameNowUs-nextFrameUs) >= 0) nextFrameUs = frameNowUs + 16667;
    }
    uint32_t renderStartedUs = micros();
    cv.rasterUs = cv.storeUs = cv.repaintPixels = cv.transferredPixels = 0;
    const Theme &t = activeTheme();
    bool swiping = swipe.active;
    static const Theme *setupTheme = nullptr;
    static uint8_t setupRotation = 0;
    static bool setupWasStreamed = false;
    bool setupVisible = gApp.screen == SCR_SETUP && gApp.setupSub == SUB_NONE;
    bool holdOnSetup = gCfg.appMode == 1 && gApp.bootDown && !gApp.bootWakeOnly;
    bool fastSetup = !swiping && !holdOnSetup && setupVisible && setupTheme == &t &&
                     setupRotation == gCfg.rotation && !(gCfg.rotation & 1);
    ScreenId source = gApp.screen, target = source;
    if (swiping) {
      int offset = swipe.offset;
      int direction = offset > 0 ? 1 : offset < 0 ? -1 : swipe.direction;
      if (direction != 0) target = swipeTarget(direction, swipe.vertical);
      if (direction != swipe.direction) {
        const uint16_t *pixels = nullptr;
        if (swipe.vertical || swipePreviews.unavailable) {
          drawSwipeTarget(target,t,now);
          memcpy(swipe.to, cv.fb, AaCanvas::W * AaCanvas::H * 2);
          pixels = swipe.to;
        } else {
          pixels = swipePreviews.ready(direction,target,t,now);
          if (pixels && !waitingDirection) ++swipePreviews.hits;
          if (!pixels && waitingDirection != direction) ++swipePreviews.waits;
        }
        if (pixels) {
          swipeTargetPixels = pixels;
          swipe.direction = direction;
        }
      }
      waitingDirection = direction != swipe.direction ? direction : 0;
      if (!waitingDirection) advanceSwipe(now);
      else if (swipe.settling) swipe.startedMs = now;
    } else if (!fastSetup) {
      drawCurrentScreen(t, now);
    }

    uint32_t drawUs = micros() - renderStartedUs;
    uint32_t flushStartedUs = micros();
    if (swiping) {
      if (!waitingDirection && (swipe.presentedOffset != swipe.offset || !swipe.active)) {
        waitDisplayRefresh();
        sPanel->drawSwipe(swipe.from, swipe.direction ? swipeTargetPixels : swipe.from, swipe.offset, gCfg.rotation,
                         gCfg.hudMirror && source != SCR_SETUP, swipe.vertical,
                         gCfg.hudMirror && target != SCR_SETUP);
        swipe.presentedOffset = swipe.offset;
        cv.transferredPixels = AaCanvas::W * AaCanvas::H;
        cv.invalidatePanel();
      }
      setupWasStreamed = false;
    } else {
      setupWasStreamed = fastSetup && streamSetupList(t,!setupWasStreamed);
      if (!setupWasStreamed) {
        if (fastSetup) drawCurrentScreen(t, now);
        cv.flush(sPanel, gCfg.rotation, gCfg.hudMirror && gApp.screen != SCR_SETUP);
      }
    }
    setupTheme = !holdOnSetup && ((!swiping && setupVisible) || (swiping && !swipe.active && gApp.screen == SCR_SETUP))
                 ? &t : nullptr;
    setupRotation = gCfg.rotation;
    if (cv.transferredPixels && (int32_t)(sTeEdges-lastFrameSlot) > 0)
      lastFrameSlot = sTeEdges;
    static FrameMetrics metrics;
    uint32_t endedUs = micros();
    int face = gApp.screen == SCR_CLOCK ? (gCfg.appMode ? gCfg.hikeClockFace : gCfg.carClockFace) : -1;
    metrics.sample(renderStartedUs, endedUs, gApp.screen, gCfg.appMode, face, gApp.setupSub,
                   gCfg.rotation, swiping, listMotion, gCfg.appMode==1 && gApp.bootDown && !gApp.sosActive && !gApp.bootWakeOnly, drawUs, cv.rasterUs, cv.storeUs, endedUs-flushStartedUs,
                   cv.transferredPixels, cv.repaintPixels, cv.commandCount,
                   sPanel->transportErrors(), cv.internalRaster);
  }
  if (!gApp.screenOff && !gApp.sosActive && (!gApp.bootDown || swipe.active) && gApp.screen != SCR_SETUP &&
      (!swipe.active || (!swipe.vertical && waitingDirection))) {
    uint32_t stamp = micros();
    uint32_t edge = displayRefreshStamp(stamp);
    // A cold target needs 59 bands. Use spare time before the next panel edge
    // instead of spending a whole scheduler tick between every pair of bands.
    for (int band=0; band<4; ++band) {
      uint32_t current=micros();
      if (current-stamp>=2200 || (edge && (int32_t)(current-edge)>=(int32_t)sTePeriodUs-4800)) break;
      swipePreviews.warm(activeTheme(),now,swipe.active ? waitingDirection : 0);
      if (!swipe.active || swipePreviews.ready(waitingDirection,swipeTarget(waitingDirection,false),activeTheme(),now)) break;
    }
  }
  if (!swipe.active) waitingDirection = 0;
  delay(1);
}
