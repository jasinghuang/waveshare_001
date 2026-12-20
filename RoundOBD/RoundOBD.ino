// RoundOBD — 1:1 Anti-Aliased Dual-Mode Firmware (Car BLE OBD-II × MUJI Outdoor Hike)
// Target: Waveshare ESP32-S3-Touch-AMOLED-1.75-G (SKU 31264, 466x466 CO5300, 376 PPI)
// Flash:  ./RoundOBD/flash.sh

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <Arduino_GFX_Library.h>
#include <TouchDrvCSTXXX.hpp>

#include "pin_config.h"
#include "hw_sys.h"
#include "ble_obd.h"
#include "aa_fonts.h"
#include "aa_gfx.h"

// ============================================================================
// DISPLAY (CO5300 466x466 QSPI) & TOUCH (CST9217)
// ============================================================================
static Arduino_DataBus *sBus = new Arduino_ESP32QSPI(
  LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
static Arduino_CO5300 *sPanel = new Arduino_CO5300(
  sBus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);

static AaCanvas cv;
static TouchDrvCST92xx sTouch;
static volatile bool sTouchIrq = false;
static void IRAM_ATTR onTouchIsr() { sTouchIrq = true; }

static constexpr int CX = 233;
static constexpr int CY = 233;
static constexpr float DEG2RAD = 0.0174532925f;

static inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return AaCanvas::rgb(r, g, b); }

// ============================================================================
// UNIFIED COLOR THEMES (Car: Dieter Rams x Leica | Hike: MUJI x NITORI x IKEA)
// ============================================================================
static const Theme kCarSkins[3] = {
  // 0: LEICA
  { false, rgb(0,0,0), rgb(18,18,18), rgb(30,30,30), rgb(34,34,34), rgb(46,46,46),
    rgb(66,66,66), rgb(126,122,116), rgb(245,243,238),
    rgb(144,140,132), rgb(216,212,204), rgb(245,243,238),
    rgb(255,36,36), rgb(76,14,14), rgb(255,36,36), rgb(76,14,14),
    rgb(255,184,0), rgb(22,232,103),
    rgb(30,30,30), rgb(20,20,20), rgb(28,28,28), rgb(18,18,18), rgb(255,255,255) },
  // 1: BRAUN
  { false, rgb(0,0,0), rgb(18,18,16), rgb(30,29,26), rgb(34,33,30), rgb(46,44,40),
    rgb(66,64,58), rgb(126,122,114), rgb(245,242,235),
    rgb(146,141,132), rgb(214,209,200), rgb(245,242,235),
    rgb(255,122,0), rgb(78,36,0), rgb(255,40,32), rgb(78,16,12),
    rgb(255,122,0), rgb(22,235,106),
    rgb(30,30,28), rgb(20,20,18), rgb(28,28,26), rgb(18,18,16), rgb(255,255,255) },
  // 2: MONO
  { false, rgb(0,0,0), rgb(16,16,16), rgb(28,28,28), rgb(34,34,34), rgb(44,44,44),
    rgb(66,66,66), rgb(126,126,126), rgb(255,255,255),
    rgb(144,144,144), rgb(212,212,212), rgb(255,255,255),
    rgb(255,255,255), rgb(52,52,52), rgb(255,36,36), rgb(76,14,14),
    rgb(224,224,224), rgb(22,235,106),
    rgb(28,28,28), rgb(20,20,20), rgb(28,28,28), rgb(18,18,18), rgb(255,255,255) },
};

static const Theme kHikeThemes[2] = {
  // 0: MUJI DAYLIGHT COTTON PAPER
  { true, rgb(244,239,230), rgb(251,248,242), rgb(234,225,210), rgb(223,214,199), rgb(210,198,180),
    rgb(194,182,163), rgb(138,126,110), rgb(43,37,31),
    rgb(122,111,97), rgb(76,67,57), rgb(43,37,31),
    rgb(200,91,50), rgb(242,222,213), rgb(198,61,48), rgb(245,220,216),
    rgb(212,141,31), rgb(70,115,78),
    rgb(227,217,199), rgb(216,225,213), rgb(230,220,203), rgb(234,225,210), rgb(251,248,242) },
  // 1: WARM NIGHT CAMP
  { false, rgb(22,19,16), rgb(34,29,24), rgb(47,40,33), rgb(48,41,34), rgb(65,56,46),
    rgb(82,71,59), rgb(150,137,120), rgb(243,236,224),
    rgb(166,154,136), rgb(223,214,198), rgb(243,236,224),
    rgb(224,109,59), rgb(74,35,18), rgb(223,85,73), rgb(76,26,21),
    rgb(232,180,76), rgb(120,184,114),
    rgb(38,32,26), rgb(33,39,32), rgb(41,35,29), rgb(33,28,23), rgb(251,248,242) },
};

static const Theme &activeTheme() {
  return (gCfg.appMode == 1) ? kHikeThemes[gCfg.hikeTheme % 2] : kCarSkins[gCfg.carSkin % 3];
}

// ============================================================================
// SCREEN IDS, LIST CONSTANTS & DEMO TRAIL
// ============================================================================
static const ScreenId kCarScreens[]  = { SCR_CLOCK, SCR_DIGITAL, SCR_ANALOG, SCR_RPM, SCR_DRAG, SCR_CHRONO, SCR_GMETER, SCR_OBD, SCR_SETUP };
static const int kCarScreenCount     = sizeof(kCarScreens) / sizeof(kCarScreens[0]);
static const ScreenId kHikeScreens[] = { SCR_CLOCK, SCR_HIKE_NAV, SCR_HIKE_ALT, SCR_CHRONO, SCR_HIKE_SOS, SCR_SETUP };
static const int kHikeScreenCount    = sizeof(kHikeScreens) / sizeof(kHikeScreens[0]);

enum SetupSub : uint8_t { SUB_NONE = 0, SUB_BLE = 1, SUB_HWCHECK = 2 };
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
  {   0,    0, 1840, "停车点" },
  {  45,  180, 1910, nullptr },
  { 110,  360, 2005, nullptr },
  { 140,  520, 2090, "水源" },
  { 195,  760, 2210, nullptr },
  { 245, 1005, 2345, "垭口" },
  { 220, 1320, 2520, nullptr },
  { 250, 1625, 2680, "山顶" },
};
static constexpr int kDemoTrailN = sizeof(kDemoTrail) / sizeof(kDemoTrail[0]);
static const int kHikeScales[4] = { 150, 300, 600, 1200 };

// International Morse SOS timing table (seconds)
struct SosStep { bool on; float dur; };
static const SosStep kSosPattern[] = {
  {true,0.14f},{false,0.12f},{true,0.14f},{false,0.12f},{true,0.14f},{false,0.34f},
  {true,0.40f},{false,0.12f},{true,0.40f},{false,0.12f},{true,0.40f},{false,0.34f},
  {true,0.14f},{false,0.12f},{true,0.14f},{false,0.12f},{true,0.14f},{false,0.90f},
};
static constexpr int kSosSteps = sizeof(kSosPattern) / sizeof(kSosPattern[0]);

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
  float demoHikeProg = 2.6f; // near 水源 -> 垭口
  float hikeHeading = 0.25f;
  bool sosActive = false;
  int sosStepIdx = 0;
  float sosTimer = 0.0f;
  char hikeToast[28] = "";
  uint16_t hikeToastCol = 0;
  uint32_t hikeToastUntil = 0;

  // Touch gesture state
  bool touchDown = false;
  int tStartX = 0, tStartY = 0, tLastX = 0, tLastY = 0;
  uint32_t tLastMoveMs = 0;
  int8_t gestureAxis = 0; // 0=none, 1=horiz, 2=vert
  bool moved = false;

  // Physical BOOT button state
  bool bootDown = false;
  uint32_t bootDownMs = 0;
  bool bootFired5s = false;
  bool bootFired10s = false;
} gApp;

// ============================================================================
// TELEMETRY & CONFIG HELPERS
// ============================================================================
static int getMaxRpm() {
  static const int kScales[3] = { 8000, 7000, 6000 };
  return kScales[gCfg.rpmScaleIdx % 3];
}
static int getRedlineRpm() { return (int)(getMaxRpm() * 0.85f); }
static int getShiftLow()   { return (int)(getMaxRpm() * 0.72f); }
static int getShiftHigh()  { return (int)(getMaxRpm() * 0.84f); }

static void getDriveBadge(const Theme &t, char *outMain, const char *&outSub, uint16_t &outCol) {
  bool avail = gObd.connected || gCfg.demoMode;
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
  gApp.screen = target;
  if (target != SCR_SETUP) gApp.setupSub = SUB_NONE;
  if (target == SCR_DRAG && prev != SCR_DRAG && gApp.dragPhase != DRAG_RUN && gApp.dragPhase != DRAG_STAGING) {
    gApp.dragPhase = DRAG_WARN;
  }
}

static void switchScreen(int delta) {
  const ScreenId *list = (gCfg.appMode == 1) ? kHikeScreens : kCarScreens;
  int count = (gCfg.appMode == 1) ? kHikeScreenCount : kCarScreenCount;
  int idx = 0;
  for (int i = 0; i < count; i++) if (list[i] == gApp.screen) { idx = i; break; }
  goToScreen(list[(idx + delta + count) % count]);
  audioPlay(SFX_TAP);
}

static void setAppMode(uint8_t mode) {
  gCfg.appMode = mode ? 1 : 0;
  cfgSave();
  gApp.setupScroll = 0;
  gApp.setupSub = SUB_NONE;
  gApp.sosActive = false;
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
  const ScreenId *list = (gCfg.appMode == 1) ? kHikeScreens : kCarScreens;
  int count = (gCfg.appMode == 1) ? kHikeScreenCount : kCarScreenCount;
  int cur = 0;
  for (int i = 0; i < count; i++) if (list[i] == gApp.screen) { cur = i; break; }
  float gap = (count > 7) ? 13.0f : 16.0f;
  float sx = CX - ((count - 1) * gap) * 0.5f;
  for (int i = 0; i < count; i++) {
    bool act = (i == cur);
    cv.fillCircle(sx + i * gap, 446.0f, act ? 4.2f : 2.2f, act ? t.signal : t.tickDim);
  }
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

// Smart font picker for unboxed 3-row list right values (guarantees ZERO collision!)
static void drawAutoFitRight(const char *str, int xR, int cy, int maxW, uint16_t col) {
  if (cv.measureText(str, font_zh_34) <= maxW) {
    cv.drawText(str, xR, cy, font_zh_34, col, 1);
  } else if (cv.measureText(str, font_zh_26) <= maxW) {
    cv.drawText(str, xR, cy, font_zh_26, col, 1);
  } else {
    cv.drawText(str, xR, cy, font_zh_20, col, 1);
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
    // BOLD: Stacked 144px DIN Bold + Leica red dot & rule
    cv.fillCircle(CX, 40, 6.0f, t.signal);
    cv.drawText(hh, CX, 146, font_num_144, t.bone, 0);
    cv.drawThickLine(CX - 24, 232, CX + 24, 232, 5.0f, t.signal, true);
    cv.drawText(mm, CX, 316, font_num_144, t.bone, 0);
    cv.drawText(dateStr, CX, 404, font_zh_26, t.muted, 0, 2);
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
      cv.drawText(hb, (int)px, (int)py, font_zh_26, t.bone, 0);
    }
    cv.drawText("ROUNDOBD", CX, 134, font_zh_20, t.tickMid, 0, 2);
    cv.fillRoundRect(352, CY - 21, 52, 42, 6, t.surface);
    cv.drawRoundRect(352, CY - 21, 52, 42, 6, 1.5f, t.tickDim);
    char dom[4]; snprintf(dom, sizeof(dom), "%02d", day);
    cv.drawText(dom, 378, CY, font_zh_26, t.bone, 0);

    cv.drawTaperedHand(CX, CY, ((hr % 12) + mn / 60.0f) * 30.0f - 90.0f, 18, 114, 9.0f, 6.8f, t.bone);
    cv.drawTaperedHand(CX, CY, (mn + sec / 60.0f) * 6.0f - 90.0f, 22, 164, 5.8f, 4.8f, t.bone);
    cv.drawTaperedHand(CX, CY, sec * 6.0f - 90.0f, 34, 182, 2.6f, 2.0f, t.signal);
    cv.fillCircle(CX, CY, 9.0f, t.signal);
    cv.fillCircle(CX, CY, 3.5f, t.surface);
  } else {
    // VIGNELLI: Optically centered Swiss horizontal bold + Leica square + muted stone minutes
    int wH = cv.measureText(hh, font_num_144);
    int wM = cv.measureText(mm, font_num_144);
    int sq = 12, gap = 16;
    int sx = CX - (wH + gap + sq + gap + wM) / 2;
    cv.drawText(hh, sx, 214, font_num_144, t.bone, -1);
    cv.fillRect(sx + wH + gap, 214 - sq / 2, sq, sq, t.signal);
    cv.drawText(mm, sx + wH + gap + sq + gap, 214, font_num_144, t.muted, -1);
    snprintf(dateStr, sizeof(dateStr), "%s · %02d %s", kDays[wday % 7], day, kMons[(mon - 1) % 12]);
    cv.drawText(dateStr, CX, 330, font_zh_26, t.muted, 0, 2);
  }
}

// ============================================================================
// 00B. HIKE CLOCK (3 Bespoke Everyday Timepieces: MUJI / NITORI / IKEA)
// ============================================================================
static void drawDialHikeClock(const Theme &t) {
  int yr, mon, day, wday, hr, mn, sec;
  hwGetLocalTime(yr, mon, day, wday, hr, mn, sec);
  uint32_t msNow = millis();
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
      cv.drawText(hb, (int)px, (int)py, font_zh_34, t.bone, 0);
    }
    cv.drawText(dateStr, CX, 312, font_zh_26, t.subText, 0);

    float smoothSec = sec + (msNow % 1000) / 1000.0f;
    float hrDeg  = ((hr % 12) + mn / 60.0f) * 30.0f - 90.0f;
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

    cv.drawText(dateStr, CX, 94, font_zh_34, t.go, 0);

    int wH = cv.measureText(hh, font_num_116);
    int wM = cv.measureText(mm, font_num_116);
    int gap = 28;
    int sx = CX - (wH + gap + wM) / 2;
    uint8_t colA = (uint8_t)(18 + 14 * (0.5f + 0.5f * sinf(msNow * 0.003f)));
    cv.drawText(hh, sx, 206, font_num_116, t.bone, -1);
    cv.fillCircle(sx + wH + gap * 0.5f, 188, 6.5f, t.signal, colA);
    cv.fillCircle(sx + wH + gap * 0.5f, 224, 6.5f, t.signal, colA);
    cv.drawText(mm, sx + wH + gap, 206, font_num_116, t.bone, -1);

    const char *sunTag = "日出 06:10 · 日落 18:20";
    int tw = cv.measureText(sunTag, font_zh_26);
    cv.fillRoundRect(CX - tw / 2 - 22, 318, tw + 44, 56, 28, t.surface);
    cv.drawRoundRect(CX - tw / 2 - 22, 318, tw + 44, 56, 28, 1.5f, t.hairline);
    cv.drawText(sunTag, CX, 346, font_zh_26, t.bone, 0);

  } else {
    // 3. IKEA NORDIC 24-HOUR DAYLIGHT SUNDIAL
    float ringR = 212.0f;
    auto h2d = [](float h) { return (h - 12.0f) * 15.0f - 90.0f; };
    float riseH = 6.167f, setH = 18.333f;
    float curH = hr + mn / 60.0f + sec / 3600.0f;
    float riseDeg = h2d(riseH), setDeg = h2d(setH), curDeg = h2d(curH);

    cv.drawCircle(CX, CY, ringR, 18.0f, t.isLight ? rgb(223,215,200) : rgb(38,33,28));
    cv.drawThickArc(CX, CY, ringR, riseDeg, setDeg, 18.0f, t.amber, false, 11);
    if (curH > riseH && curH <= setH) {
      cv.drawThickArc(CX, CY, ringR, riseDeg, curDeg, 18.0f, t.amber, false, 26);
    } else if (curH > setH) {
      cv.drawThickArc(CX, CY, ringR, riseDeg, setDeg, 18.0f, t.amber, false, 18);
    }

    float px, py;
    polarPt(CX, CY, ringR, curDeg, px, py);
    bool isDay = (curH >= riseH && curH <= setH);
    cv.fillCircle(px, py, 16.0f, t.surface);
    cv.drawCircle(px, py, 16.0f, 2.0f, isDay ? t.signal : t.tickMid);
    if (isDay) drawTinySun(px, py, 5.2f, t.signal);
    else drawTinyMoon(px, py, 6.0f, t.tickMid, t.surface);

    cv.drawText("正午", CX, 62, font_zh_26, t.muted, 0);
    cv.drawText(dateStr, CX, 126, font_zh_26, t.subText, 0);
    char hm[8]; snprintf(hm, sizeof(hm), "%02d:%02d", hr, mn);
    cv.drawText(hm, CX, 224, font_num_116, t.bone, 0);

    int remMin = (18 * 60 + 20) - (hr * 60 + mn);
    uint16_t sCol = (remMin > 0 && remMin <= 45) ? t.danger : (remMin > 0 ? t.go : t.muted);
    cv.drawText("日落 18:20", CX, 326, font_zh_26, sCol, 0);
    cv.drawText("子夜", CX, 396, font_zh_26, t.muted, 0);
  }
}

// ============================================================================
// 01. DIGITAL INSTRUMENT (Coolant Removed, Big 34px Ticks, Centered Gear)
// ============================================================================
static void drawDialDigital(const Theme &t) {
  bool avail = gObd.connected || gCfg.demoMode;
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm(), maxK = maxRpm / 1000;
  float start = 142.0f, span = 256.0f;
  float ratio = avail ? constrain(gApp.displayRpm / (float)maxRpm, 0.0f, 1.0f) : 0.0f;
  float redStart = (float)redRpm / (float)maxRpm;
  float curEnd = start + span * ratio;

  cv.drawThickArc(CX, CY, 216, start, start + span * redStart, 12.0f, t.rim, false);
  cv.drawThickArc(CX, CY, 216, start + span * redStart, start + span, 12.0f, t.dangerDim, false);

  if (avail && ratio > 0.005f) {
    float safeEnd = min(curEnd, start + span * redStart);
    bool inHigh = (gApp.displayRpm >= getShiftLow());
    uint16_t barCol = inHigh ? t.amber : t.bone;
    cv.drawThickArc(CX, CY, 216, start, safeEnd, 12.0f, barCol, false);
    if (curEnd > start + span * redStart) {
      cv.drawThickArc(CX, CY, 216, start + span * redStart, curEnd, 12.5f, t.danger, false);
    }
    drawMark(CY, curEnd, 210, 222, 2.4f, t.bone);
  }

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
      cv.drawText(nb, (int)px, (int)py, font_zh_34, isRed ? t.danger : t.bone, 0);
    }
  }

  cv.drawText("×1000", CX, 102, font_zh_20, t.muted, 0);

  if (avail) {
    char sb[8]; snprintf(sb, sizeof(sb), "%d", (int)roundf(gApp.speedKmh));
    cv.drawText(sb, CX, 198, font_num_144, t.bone, 0);
  } else {
    cv.drawThickLine(184, 202, 222, 202, 8, t.tickDim, false);
    cv.drawThickLine(244, 202, 282, 202, 8, t.tickDim, false);
  }
  cv.drawText("km/h", CX, 274, font_zh_26, t.muted, 0);
  cv.drawThickLine(126, 304, 340, 304, 1.4f, t.hairline, false);

  char bMain[8]; const char *bSub = ""; uint16_t bCol = t.bone;
  getDriveBadge(t, bMain, bSub, bCol);
  cv.drawText(bMain, CX, 348, font_num_52, bCol, 0);
  cv.drawText(bSub, CX, 394, font_zh_26, t.muted, 0);
}

// ============================================================================
// 02. ANALOG TACHOMETER (4:1 AA Spear Needle, Big 34px Ticks, No Coolant)
// ============================================================================
static void drawDialAnalog(const Theme &t) {
  bool avail = gObd.connected || gCfg.demoMode;
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm(), maxK = maxRpm / 1000;
  float cy = 224.0f, start = 148.0f, span = 244.0f;
  float ratio = avail ? constrain(gApp.displayRpm / (float)maxRpm, 0.0f, 1.0f) : 0.0f;
  float redStart = (float)redRpm / (float)maxRpm;
  float angle = start + span * ratio;

  cv.drawThickArc(CX, cy, 210, start, start + span, 1.5f, t.hairline, false);
  cv.drawThickArc(CX, cy, 210, start + span * redStart, start + span, 6.5f, t.danger, false);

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
      cv.drawText(nb, (int)px, (int)py, font_zh_34, isRed ? t.danger : t.bone, 0);
    }
  }

  cv.drawText("×1000", CX, 130, font_zh_20, t.muted, 0);

  if (avail) {
    char sb[8]; snprintf(sb, sizeof(sb), "%d", (int)roundf(gApp.speedKmh));
    cv.drawText(sb, CX, 312, font_num_84, t.bone, 0);
  } else {
    cv.drawText("--", CX, 312, font_num_84, t.muted, 0);
  }

  char bMain[8]; const char *bSub = ""; uint16_t bCol = t.bone;
  getDriveBadge(t, bMain, bSub, bCol);
  cv.drawThickLine(136, 362, 330, 362, 1.4f, t.hairline, false);
  cv.drawText(bMain, 186, 392, font_zh_34, bCol, 0);
  cv.fillCircle(232, 392, 3.0f, t.tickDim);
  cv.drawText("KM/H", 286, 392, font_zh_26, t.muted, 0);

  if (avail) {
    cv.drawTaperedHand(CX, cy, angle, 30, 186, 9.5f, 2.4f, t.signal);
  }
  cv.fillCircle(CX, cy, 15.0f, t.surfaceHi);
  cv.drawCircle(CX, cy, 15.0f, 1.6f, t.tickDim);
  cv.fillCircle(CX, cy, 5.0f, t.bone);
}

// ============================================================================
// 03. PURE RPM GAUGE (Dual-Ring + Uppercase 34px RPM)
// ============================================================================
static void drawDialRpm(const Theme &t, uint32_t now) {
  bool avail = gObd.connected || gCfg.demoMode;
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm();
  float ratio = avail ? constrain(gApp.displayRpm / (float)maxRpm, 0.0f, 1.0f) : 0.0f;
  float redStart = (float)redRpm / (float)maxRpm;
  bool isHigh = avail && gApp.displayRpm >= getShiftLow();
  bool isRed  = avail && gApp.displayRpm >= redRpm;
  bool isMid  = avail && gApp.displayRpm >= 2200.0f && !isHigh;

  uint16_t ringCol = !avail ? t.tickDim : (isHigh ? t.danger : (isMid ? t.go : t.bone));
  cv.drawCircle(CX, CY, 224, 6.5f, ringCol);

  float start = 135.0f, span = 270.0f;
  cv.drawThickArc(CX, CY, 203, start, start + span, 14.0f, t.rim, false);
  drawMark(CY, start + span * redStart, 196, 210, 3.0f, t.danger);
  if (avail && ratio > 0.005f) {
    cv.drawThickArc(CX, CY, 203, start, start + span * ratio, 14.0f, isRed ? t.danger : t.signal, false);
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
  cv.drawText("RPM", CX, 308, font_zh_34, t.muted, 0, 4);

  if (isRed) {
    uint8_t a = (uint8_t)(20 + 12 * (0.5f + 0.5f * sinf(now * 0.02f)));
    cv.drawText("高转速", CX, 374, font_zh_26, t.danger, 0, 0, a);
  }
}

// ============================================================================
// 04. DRAG MODE (Pill OK -> Direct 2-Pill Launch -> F1 Run -> Result)
// ============================================================================
static void beginSelectedDragMode() {
  gApp.dragTime = 0; gApp.split60 = 0; gApp.split100 = 0; gApp.split120 = 0;
  gApp.dragPeakG = 0; gApp.perfectShifts = 0; gApp.totalShifts = 0;
  gApp.stageTimer = 0; gApp.stageStep = 0; gApp.calloutUntil = 0;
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

    cv.drawText("安全提示", CX, 108, font_zh_26, t.danger, 0);
    cv.drawThickLine(106, 134, 360, 134, 1.4f, t.hairline, false);
    cv.drawText("请在封闭路段使用", CX, 174, font_zh_34, t.bone, 0);
    cv.drawText("确认路况干燥无行人", CX, 218, font_zh_26, t.subText, 0);
    cv.drawText("严禁公共道路超速", CX, 260, font_zh_26, t.danger, 0);

    cv.fillRoundRect(CX - 110, 308, 220, 76, 38, t.surfaceHi);
    cv.drawRoundRect(CX - 110, 308, 220, 76, 38, 2.4f, t.bone);
    cv.drawText("OK", CX, 346, font_zh_34, t.bone, 0);
    return;
  }

  if (gApp.dragPhase == DRAG_SELECT) {
    cv.fillCircle(CX, 40, 5.0f, t.signal);
    cv.drawText("直线加速 · 选发车方式", CX, 76, font_zh_26, t.muted, 0);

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
      cv.drawText(opts[i].title, 112, opts[i].y + 38, font_zh_26, t.bone, -1);
      cv.drawText(opts[i].sub,   112, opts[i].y + 74, font_zh_20, t.muted, -1);
    }
    return;
  }

  if (gApp.dragPhase == DRAG_DONE) {
    cv.drawText("加速成绩", CX, 62, font_zh_26, t.go, 0);
    char mainBuf[12];
    if (gApp.split100 > 0.01f) snprintf(mainBuf, sizeof(mainBuf), "%.2fs", gApp.split100);
    else strcpy(mainBuf, "--");
    cv.drawText(mainBuf, CX, 134, font_num_84, t.bone, 0);
    char pbBuf[28];
    snprintf(pbBuf, sizeof(pbBuf), "0-100 · 最佳 %.2fs", gCfg.pb100 > 0.1f ? gCfg.pb100 : gApp.split100);
    cv.drawText(pbBuf, CX, 192, font_zh_20, t.muted, 0);

    cv.drawThickLine(92, 216, 374, 216, 1.2f, t.hairline, false);
    cv.drawThickLine(92, 288, 374, 288, 1.2f, t.hairline, false);
    cv.drawThickLine(92, 360, 374, 360, 1.2f, t.hairline, false);
    cv.drawThickLine(CX, 216, CX, 360, 1.2f, t.hairline, false);

    char c1[12], c2[12], c3[12], c4[12];
    if (gApp.split60 > 0) snprintf(c1, sizeof(c1), "%.2fs", gApp.split60); else strcpy(c1, "--");
    if (gApp.split120 > 0) snprintf(c2, sizeof(c2), "%.2fs", gApp.split120); else strcpy(c2, "--");
    snprintf(c3, sizeof(c3), "%.2f G", gApp.dragPeakG);
    snprintf(c4, sizeof(c4), "%d/%d", gApp.perfectShifts, max(1, gApp.totalShifts));

    cv.drawText(c1, 162, 241, font_zh_26, t.bone, 0); cv.drawText("0-60", 162, 271, font_zh_20, t.muted, 0);
    cv.drawText(c2, 304, 241, font_zh_26, t.bone, 0); cv.drawText("0-120", 304, 271, font_zh_20, t.muted, 0);
    cv.drawText(c3, 162, 313, font_zh_26, t.bone, 0); cv.drawText("峰值 G", 162, 343, font_zh_20, t.muted, 0);
    cv.drawText(c4, 304, 313, font_zh_26, t.bone, 0); cv.drawText("完美换挡", 304, 343, font_zh_20, t.muted, 0);
    cv.drawText("轻点屏幕重新测试", CX, 396, font_zh_20, t.muted, 0);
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
    cv.drawText("自动待命", CX + 10, 80, font_zh_26, t.muted, 0);
  }

  if (gApp.dragPhase == DRAG_STAGING) {
    cv.drawText(gApp.stageStep < 5 ? "等待五灯熄灭" : "准备弹射!", CX, 126, font_zh_26, gApp.stageStep < 5 ? t.bone : t.danger, 0);
    char rb[8]; snprintf(rb, sizeof(rb), "%d", (int)roundf(gApp.displayRpm));
    cv.drawText(rb, CX, 198, font_num_84, t.bone, 0);
    cv.drawText("起步转速", CX, 260, font_zh_20, t.muted, 0);
  } else {
    if (now < gApp.calloutUntil && gApp.calloutText[0]) {
      cv.drawText(gApp.calloutText, CX, 118, font_zh_26, gApp.calloutCol, 0);
    } else if (inShift) {
      cv.drawText("立即换挡", CX, 118, font_zh_26, t.go, 0);
    } else if (inOver) {
      cv.drawText("红线超转", CX, 118, font_zh_26, t.danger, 0);
    } else if (gApp.dragPhase == DRAG_ARMED) {
      cv.drawText("踩油门起表", CX, 124, font_zh_26, t.amber, 0);
    }
    char tb[12]; snprintf(tb, sizeof(tb), "%.2fs", gApp.dragTime);
    cv.drawText(tb, CX, 196, font_num_84, gApp.dragPhase == DRAG_RUN ? t.bone : t.muted, 0);
    char sub[28];
    if (gApp.split60 > 0) snprintf(sub, sizeof(sub), "0-60 %.2fs", gApp.split60);
    else snprintf(sub, sizeof(sub), "最佳 %.2fs", gCfg.pb100 > 0.1f ? gCfg.pb100 : 7.80f);
    cv.drawText(sub, CX, 260, font_zh_20, t.muted, 0);
  }

  // Spacious 2-column bottom telemetry (Distance removed!)
  cv.drawThickLine(106, 288, 360, 288, 1.4f, t.hairline, false);
  cv.drawThickLine(CX, 302, CX, 382, 1.4f, t.hairline, false);
  char bMain[8]; const char *bSub = ""; uint16_t bCol = t.bone;
  getDriveBadge(t, bMain, bSub, bCol);
  cv.drawText(bMain, 166, 330, font_num_52, inShift ? t.go : (inOver ? t.danger : bCol), 0);
  cv.drawText(bSub,  166, 372, font_zh_20, t.muted, 0);
  char sb[8]; snprintf(sb, sizeof(sb), "%d", (int)roundf(gApp.speedKmh));
  cv.drawText(sb,    300, 330, font_num_52, t.bone, 0);
  cv.drawText("km/h", 300, 372, font_zh_20, t.muted, 0);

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
    if (held > 180) {
      holdFrac = constrain((held - 180) / 560.0f, 0.0f, 1.0f);
      if (holdFrac >= 1.0f) {
        gApp.swRunning = false; gApp.swAccumMs = 0;
        gApp.swDidLongReset = true; gApp.swHoldActive = false;
        gApp.swResetNoticeUntil = now + 900;
        holdFrac = 0.0f;
        audioPlay(SFX_BACK);
      }
    }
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
    cv.drawThickArc(CX, CY, 217, -90.0f, sweepDeg, 7.0f, gApp.swRunning ? t.signal : t.muted, true);
    float tx, ty;
    polarPt(CX, CY, 217, sweepDeg, tx, ty);
    cv.fillCircle(tx, ty, 6.0f, gApp.swRunning ? t.signal : t.bone);
  }
  // Exact same r=217, width=7px track for long-press reset (zero separate thin line!)
  if (holdFrac > 0.01f) {
    cv.drawThickArc(CX, CY, 217, -90.0f, -90.0f + holdFrac * 360.0f, 7.0f, t.signal, true);
  }

  if (holdFrac > 0.01f) cv.drawText("RESET", CX, 114, font_zh_20, t.signal, 0, 3);
  else if (now < gApp.swResetNoticeUntil) cv.drawText("ZEROED", CX, 114, font_zh_20, t.go, 0, 3);
  else {
    cv.fillCircle(CX, 88, 4.5f, gApp.swRunning ? t.signal : (ms > 0 ? t.amber : t.tickDim));
    cv.drawText("CHRONO", CX, 116, font_zh_20, t.tickMid, 0, 3);
  }

  char mmss[8], csStr[6];
  snprintf(mmss, sizeof(mmss), "%02d:%02d", mm, ss);
  snprintf(csStr, sizeof(csStr), ".%02d", cs);
  cv.drawText(mmss, CX, 202, font_num_116, t.bone, 0);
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
  cv.drawText("G 值", CX, 38, font_zh_26, t.muted, 0);

  cv.drawCircle(CX, gy, maxR, 4.0f, t.tickMid);
  cv.drawCircle(CX, gy, maxR * 0.66f, 2.2f, t.tickDim);
  cv.drawCircle(CX, gy, maxR * 0.33f, 1.8f, t.rim);
  cv.drawThickLine(CX - maxR, gy, CX + maxR, gy, 1.8f, t.hairline, false);
  cv.drawThickLine(CX, gy - maxR, CX, gy + maxR, 1.8f, t.hairline, false);

  cv.drawText("1.0", (int)(CX + maxR * 0.66f - 4), (int)(gy - 16), font_zh_20, t.muted, 1);
  cv.drawText("1.5G", (int)(CX + maxR - 8), (int)(gy + 20), font_zh_20, t.subText, 1);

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
  cv.drawText(liveG, 158, 356, font_zh_34, t.bone, 0);
  cv.drawText("实时 G 值", 158, 396, font_zh_20, t.muted, 0);
  cv.drawText(peakG, 308, 356, font_zh_34, t.signal, 0);
  cv.drawText("峰值 G 值", 308, 396, font_zh_20, t.muted, 0);
}

// ============================================================================
// 07. OBD DIAGNOSTICS (Unboxed 3-Row Hairline List, 34px Bold)
// ============================================================================
static constexpr int OBD_ITEM_COUNT = 12;

static void getObdRowInfo(int i, const Theme &t, char *lbl, char *val, uint16_t &valCol, bool &hasDot, uint16_t &dotCol) {
  bool av = gObd.connected || gCfg.demoMode;
  hasDot = false; dotCol = t.go; valCol = t.bone;
  auto dash = [&]() { strcpy(val, "--"); valCol = t.muted; };
  switch (i) {
    case 0:
      hasDot = true;
      if (gObd.dtcCount > 0) {
        snprintf(lbl, 24, "故障 %s", gObd.dtcCode); strcpy(val, "清除");
        dotCol = t.danger; valCol = t.danger;
      } else {
        strcpy(lbl, "故障码"); strcpy(val, av ? "无故障" : "--");
        dotCol = av ? t.go : t.muted; valCol = av ? t.go : t.muted;
      }
      break;
    case 1: strcpy(lbl, "冷却液温度"); if (av) snprintf(val, 20, "%d °C", (int)roundf(gApp.coolantC)); else dash(); break;
    case 2: strcpy(lbl, "机油温度");   if (av) snprintf(val, 20, "%d °C", gObd.connected ? gObd.oilTempC : 94); else dash(); break;
    case 3: strcpy(lbl, "电瓶电压");   if (av) snprintf(val, 20, "%.1f V", gObd.connected ? gObd.voltageV : 14.1f); else dash(); break;
    case 4: strcpy(lbl, "发动机转速"); if (av) snprintf(val, 20, "%d", (int)roundf(gApp.displayRpm)); else dash(); break;
    case 5: strcpy(lbl, "实时车速");   if (av) snprintf(val, 20, "%d km/h", (int)roundf(gApp.speedKmh)); else dash(); break;
    case 6: strcpy(lbl, "进气压力");   if (av) snprintf(val, 20, "%d kPa", gObd.connected ? gObd.mapKpa : 46); else dash(); break;
    case 7: strcpy(lbl, "发动机负荷"); if (av) snprintf(val, 20, "%d %%", gObd.connected ? gObd.loadPct : 28); else dash(); break;
    case 8: strcpy(lbl, "节气门开度"); if (av) snprintf(val, 20, "%d %%", gObd.connected ? gObd.throttlePct : 18); else dash(); break;
    case 9: strcpy(lbl, "进气温度");   if (av) snprintf(val, 20, "%d °C", gObd.connected ? gObd.intakeTempC : 32); else dash(); break;
    case 10: strcpy(lbl, "蓝牙延迟");  if (gObd.connected) snprintf(val, 20, "%d ms", gObd.latencyMs); else dash(); break;
    default: strcpy(lbl, "演示模式");  strcpy(val, gCfg.demoMode ? "运行中" : "已关闭"); valCol = gCfg.demoMode ? t.amber : t.muted; break;
  }
}

static void drawDialOBD(const Theme &t) {
  float maxScroll = max(0.0f, (float)(OBD_ITEM_COUNT * OBD_ROW_H - LIST_VIEW_H));
  cv.fillCircle(CX - 76, 56, 5.5f, gObd.connected ? t.go : (gCfg.demoMode ? t.amber : t.danger));
  cv.drawText("OBD 诊断", CX + 12, 56, font_zh_26, t.bone, 0);
  cv.drawThickLine(78, 92, 388, 92, 1.4f, t.hairline, false);

  cv.setClip(0, LIST_TOP, 465, LIST_BOT - 1);
  for (int i = 0; i < OBD_ITEM_COUNT; i++) {
    float y = LIST_TOP + i * OBD_ROW_H - gApp.obdScroll;
    if (y + OBD_ROW_H < LIST_TOP - 8 || y > LIST_BOT + 8) continue;
    float midY = y + OBD_ROW_H * 0.5f;
    float dist = fabsf(midY - CY);
    int halfW = min(176, (int)sqrtf(max(4000.0f, 200.0f * 200.0f - dist * dist)));
    int xL = CX - halfW, xR = CX + halfW;

    char lbl[24], val[20]; uint16_t valCol, dotCol; bool hasDot;
    getObdRowInfo(i, t, lbl, val, valCol, hasDot, dotCol);

    int lblX = hasDot ? (xL + 22) : xL;
    if (hasDot) cv.fillCircle(xL + 7, midY, 5.5f, dotCol);
    cv.drawText(lbl, lblX, (int)midY, font_zh_34, hasDot ? t.bone : t.subText, -1);
    int lw = cv.measureText(lbl, font_zh_34);
    drawAutoFitRight(val, xR, (int)midY, max(70, xR - (lblX + lw + 14)), valCol);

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
  if (gHw.gpsFix && gCrumbCount > 1) {
    s.x = gCrumbs[gCrumbCount - 1].x;
    s.y = gCrumbs[gCrumbCount - 1].y;
    s.alt = gHw.altM;
    float d = 0, g = 0;
    for (int i = 1; i < gCrumbCount; i++) {
      d += hypotf(gCrumbs[i].x - gCrumbs[i - 1].x, gCrumbs[i].y - gCrumbs[i - 1].y);
      float da = gCrumbs[i].alt - gCrumbs[i - 1].alt;
      if (da > 0) g += da;
    }
    s.walkedM = d; s.gainM = g;
    s.nextName = gApp.hikeTrackBack ? "停车点" : "轨迹记录";
    s.nextDistM = gApp.hikeTrackBack ? hypotf(s.x, s.y) : d;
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

static void drawDialHikeNav(const Theme &t, uint32_t now) {
  HikeSample s = getHikeSample();
  int scaleM = kHikeScales[gApp.hikeScaleIdx % 4];
  float pxPerM = 178.0f / (float)scaleM;
  float cx = CX, cy = 176.0f;
  int foldY = 290;
  float cosH = cosf(gApp.hikeHeading), sinH = sinf(gApp.hikeHeading);
  auto toScr = [&](float wx, float wy, float &sx, float &sy) {
    float dx = wx - s.x, dy = wy - s.y;
    sx = cx + (dx * cosH - dy * sinH) * pxPerM;
    sy = cy - (dx * sinH + dy * cosH) * pxPerM;
  };

  cv.setClip(0, 0, 465, foldY);
  // Subtle organic paper contour ellipses
  for (int r = 1; r <= 3; r++) {
    cv.drawCircle(cx + 42, cy - 30, r * 58.0f, 1.2f, t.contour);
    cv.drawCircle(cx - 88, cy + 48, r * 52.0f, 1.2f, t.contour);
  }

  // Draw bold 10px footpath with warm paper halo
  int curSeg = constrain((int)floorf(gApp.demoHikeProg), 0, kDemoTrailN - 2);
  float curSx, curSy; toScr(s.x, s.y, curSx, curSy);
  uint16_t trailAheadCol = t.isLight ? rgb(66,57,48) : rgb(222,213,198);
  uint16_t trailHaloCol  = t.surface;

  for (int i = 0; i < kDemoTrailN - 1; i++) {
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
  for (int i = 0; i < kDemoTrailN; i++) {
    if (!kDemoTrail[i].name) continue;
    float px, py; toScr(kDemoTrail[i].x, kDemoTrail[i].y, px, py);
    if (hypotf(px - CX, py - CY) > 184 || py > foldY - 24 || py < 86) continue;
    cv.fillCircle(px, py, 10.0f, t.surface);
    cv.drawCircle(px, py, 10.0f, 2.2f, t.go);
    cv.fillCircle(px, py, 4.5f, t.go);
    cv.drawTextOutlined(kDemoTrail[i].name, (int)px + 18, (int)py, font_zh_26, t.bone, t.bg, -1);
  }
  for (int i = 0; i < gCrumbCount; i++) {
    if (!gCrumbs[i].mark) continue;
    float px, py; toScr(gCrumbs[i].x, gCrumbs[i].y, px, py);
    if (hypotf(px - CX, py - CY) > 184 || py > foldY - 24 || py < 86) continue;
    cv.fillCircle(px, py, 10.0f, t.signal);
    cv.fillCircle(px, py, 4.0f, t.surface);
    cv.drawTextOutlined(gCrumbs[i].tag, (int)px + 16, (int)py, font_zh_26, t.signal, t.bg, -1);
  }

  // Enlarged tactile traveler pin
  cv.fillTriangle(cx, cy - 22, cx - 13, cy + 4, cx + 13, cy + 4, t.signal);
  cv.fillCircle(cx, cy + 4, 13.0f, t.signal);
  cv.drawCircle(cx, cy + 4, 13.0f, 2.6f, t.surface);
  cv.fillCircle(cx, cy + 4, 5.0f, t.surface);

  // Bold Ø50 rotating North badge
  float nAng = -gApp.hikeHeading - 1.5707963f;
  float nx = CX + cosf(nAng) * 194.0f, ny = CY + sinf(nAng) * 194.0f;
  if (ny < foldY - 30) {
    cv.fillCircle(nx, ny, 25.0f, t.surface);
    cv.drawCircle(nx, ny, 25.0f, 2.4f, t.signal);
    cv.drawText("北", (int)nx, (int)ny, font_zh_26, t.signal, 0);
  }

  // Top bold scale pill
  char scStr[16]; snprintf(scStr, sizeof(scStr), "%d m", scaleM);
  cv.fillRoundRect(CX - 62, 26, 124, 44, 22, t.surface);
  cv.drawRoundRect(CX - 62, 26, 124, 44, 22, 1.5f, t.hairline);
  cv.drawText(scStr, CX, 48, font_zh_26, t.bone, 0);
  cv.resetClip();

  // Bottom folded-paper 2-line hero guidance (Next landmark 26px + Giant distance 52px!)
  cv.fillRect(0, foldY, 466, 466 - foldY, t.surface);
  cv.drawThickLine(0, foldY, 466, foldY, 1.4f, t.hairline, false);

  if (now < gApp.hikeToastUntil && gApp.hikeToast[0]) {
    cv.drawText(gApp.hikeToast, CX, 344, font_zh_26, gApp.hikeToastCol, 0);
    char ab[24]; snprintf(ab, sizeof(ab), "当前海拔 %d 米", (int)roundf(s.alt));
    cv.drawText(ab, CX, 394, font_zh_26, t.muted, 0);
  } else {
    char lead[32];
    if (gApp.hikeTrackBack) strcpy(lead, "原路返航 · 停车点");
    else snprintf(lead, sizeof(lead), "下一站 · %s", s.nextName);
    cv.drawText(lead, CX, 326, font_zh_26, gApp.hikeTrackBack ? t.signal : t.bone, 0);

    char dVal[16];
    if (s.nextDistM >= 1000.0f) snprintf(dVal, sizeof(dVal), "%.2f km", s.nextDistM / 1000.0f);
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
  float dayFrac = constrain((nowMin - 370) / 730.0f, 0.0f, 1.0f);
  int remMin = (18 * 60 + 20) - nowMin;
  bool urgent = (remMin <= 45);

  float arcStart = -142.0f, arcEnd = -38.0f;
  float sunDeg = arcStart + (arcEnd - arcStart) * dayFrac;
  cv.drawThickArc(CX, CY, 206, arcStart, arcEnd, 2.4f, t.hairline, false);
  if (dayFrac > 0.01f) cv.drawThickArc(CX, CY, 206, arcStart, sunDeg, 3.4f, t.amber, true, 24);
  float sx, sy; polarPt(CX, CY, 206, sunDeg, sx, sy);
  drawTinySun(sx, sy, 6.5f, urgent ? t.danger : t.amber);

  cv.drawText(remMin > 0 ? "日落 18:20" : "天色已暗", CX, 78, font_zh_26, urgent ? t.danger : t.go, 0);

  // Giant current elevation (ASL)
  char altStr[12]; snprintf(altStr, sizeof(altStr), "%d", (int)roundf(s.alt));
  int aw = cv.measureText(altStr, font_num_116);
  cv.drawText(altStr, CX - 14, 160, font_num_116, t.bone, 0);
  cv.drawText("米", CX - 14 + aw / 2 + 8, 184, font_zh_26, t.muted, -1);

  // 3-layer Japanese paper-cut mountains
  int baseY = 312;
  static float mFar[466], mMid[466], mRidge[466];
  static bool mReady = false;
  if (!mReady) {
    float minA = kDemoTrail[0].alt, maxA = kDemoTrail[kDemoTrailN - 1].alt;
    for (int x = 0; x < 466; x++) {
      float u = x / 465.0f;
      mFar[x] = 248.0f - 26.0f * sinf(u * 5.2f) - 10.0f * cosf(u * 9.0f);
      mMid[x] = 266.0f - 18.0f * sinf(u * 4.5f + 1.0f);
      float tf = constrain((x - 36.0f) / 394.0f, 0.0f, 1.0f) * (kDemoTrailN - 1);
      int idx = constrain((int)floorf(tf), 0, kDemoTrailN - 2);
      float a = kDemoTrail[idx].alt + (kDemoTrail[idx + 1].alt - kDemoTrail[idx].alt) * (tf - idx);
      mRidge[x] = (baseY - 14.0f) - ((a - minA) / max(1.0f, maxA - minA)) * 66.0f;
    }
    mReady = true;
  }

  float frac = constrain(gApp.demoHikeProg / (float)(kDemoTrailN - 1), 0.0f, 1.0f);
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
  cv.drawText(gBuf, 158, 354, font_zh_34, t.go, 0);
  cv.drawText("爬升", 158, 398, font_zh_26, t.muted, 0);
  cv.drawText(dBuf, 308, 354, font_zh_34, t.bone, 0);
  cv.drawText("里程", 308, 398, font_zh_26, t.muted, 0);
}

// ============================================================================
// 08C. HIKE — EMERGENCY SOS CARD (Giant Ø146 Thumb Button + Live Morse)
// ============================================================================
static void drawDialHikeSos(const Theme &t, uint32_t now) {
  HikeSample s = getHikeSample();
  double lat = gHw.gpsFix ? gHw.lat : (30.9812 + s.y / 111111.0);
  double lon = gHw.gpsFix ? gHw.lon : (102.9005 + s.x / (111111.0 * 0.857));
  char latStr[20], lonStr[20];
  snprintf(latStr, sizeof(latStr), "%.4f° N", lat);
  snprintf(lonStr, sizeof(lonStr), "%.4f° E", lon);

  if (gApp.sosActive) {
    cv.clear(t.danger);
    uint8_t pa = (uint8_t)(18 + 14 * (0.5f + 0.5f * sinf(now * 0.01f)));
    cv.fillCircle(CX - 94, 58, 6.0f, t.btnText, pa);
    cv.drawText("正在应急呼救", CX + 12, 59, font_zh_26, t.btnText, 0);

    // Live synchronized International Morse light bar
    static const int kW[9] = {16,16,16, 38,38,38, 16,16,16};
    static const int kGap[9] = {0,8,8, 16,8,8, 16,8,8};
    int totalW = 0; for (int i = 0; i < 9; i++) totalW += kW[i] + kGap[i];
    int activeGlyph = kSosPattern[gApp.sosStepIdx].on ? (gApp.sosStepIdx / 2) : -1;
    int mx = CX - totalW / 2;
    for (int i = 0; i < 9; i++) {
      mx += kGap[i];
      cv.fillRoundRect(mx, 102, kW[i], 18, 9, t.btnText, (i == activeGlyph) ? 32 : 8);
      mx += kW[i];
    }

    cv.drawText(latStr, CX, 168, font_zh_34, t.btnText, 0);
    cv.drawText(lonStr, CX, 214, font_zh_34, t.btnText, 0);

    // Giant Ø146 cream STOP button
    cv.fillCircle(CX, 336, 73.0f, t.btnText);
    cv.drawText("停止呼救", CX, 336, font_zh_26, t.danger, 0);
    return;
  }

  char gHdr[24]; snprintf(gHdr, sizeof(gHdr), "GPS · %d星", gHw.gpsSats);
  cv.fillCircle(CX - 74, 58, 5.5f, gHw.gpsFix ? t.go : t.amber);
  cv.drawText(gHdr, CX + 12, 59, font_zh_26, t.subText, 0);
  cv.drawText(latStr, CX, 124, font_zh_34, t.bone, 0);
  cv.drawText(lonStr, CX, 176, font_zh_34, t.bone, 0);

  // Giant Ø146 terracotta SOS button
  cv.fillCircle(CX, 322, 73.0f, t.signal);
  cv.drawCircle(CX, 322, 82.0f, 2.0f, t.signal, 10);
  cv.drawText("SOS", CX, 304, font_num_52, t.btnText, 0);
  cv.drawText("紧急呼救", CX, 352, font_zh_26, t.btnText, 0);
}

// ============================================================================
// 09. SETUP + BLE PAIR SUB-SCREEN + 8-CHIP HARDWARE SELF-TEST SUB-SCREEN
// ============================================================================
static void drawDialBlePair(const Theme &t, uint32_t now) {
  cv.drawText("‹  蓝牙 OBD", CX - 4, 46, font_zh_26, t.bone, 0);
  uint16_t stCol = gObd.connected ? t.go : (gObd.scanning || gObd.connecting ? t.amber : t.muted);
  cv.drawText(gObd.statusText[0] ? gObd.statusText : "点选设备免密配对", CX, 82, font_zh_20, stCol, 0);
  cv.drawThickLine(92, 106, 374, 106, 1.2f, t.hairline, false);

  if (gBleCount == 0) {
    cv.drawText(gObd.scanning ? "正在搜索附近 OBD..." : "未发现设备 · 点下方重扫", CX, 216, font_zh_26, t.muted, 0);
  } else {
    int showN = min(3, gBleCount);
    for (int i = 0; i < showN; i++) {
      int y = 108 + i * 74;
      int midY = y + 37;
      float dist = fabsf(midY - CY);
      int halfW = min(168, (int)sqrtf(max(4000.0f, 202.0f * 202.0f - dist * dist)));
      int xL = CX - halfW + 6, xR = CX + halfW - 10;
      bool isConn = gObd.connected && (strcmp(gObd.activeName, gBleList[i].name) == 0);
      cv.fillCircle(xL + 7, midY, 5.5f, isConn ? t.go : (gBleList[i].likelyObd ? t.amber : t.tickDim));
      cv.drawText(gBleList[i].name, xL + 24, midY - 12, font_zh_26, isConn ? t.go : t.bone, -1);
      char sub[32]; snprintf(sub, sizeof(sub), "%s  %ddBm", gBleList[i].likelyObd ? "OBD" : "BLE", gBleList[i].rssi);
      cv.drawText(sub, xL + 24, midY + 16, font_zh_20, t.muted, -1);
      if (i < showN - 1) cv.drawThickLine(xL, y + 74, xR, y + 74, 1.2f, t.rim, false);
    }
  }

  cv.drawThickLine(108, 332, 358, 332, 1.2f, t.hairline, false);
  if (gObd.connected) {
    cv.fillRoundRect(90, 344, 134, 56, 28, t.surface);
    cv.drawRoundRect(90, 344, 134, 56, 28, 1.5f, t.hairline);
    cv.drawText("重扫", 157, 372, font_zh_26, t.bone, 0);
    cv.fillRoundRect(242, 344, 134, 56, 28, t.surface);
    cv.drawRoundRect(242, 344, 134, 56, 28, 1.5f, t.danger);
    cv.drawText("断开", 309, 372, font_zh_26, t.danger, 0);
  } else {
    cv.fillRoundRect(CX - 98, 344, 196, 56, 28, t.surface);
    cv.drawRoundRect(CX - 98, 344, 196, 56, 28, 1.5f, gObd.scanning ? t.signal : t.hairline);
    cv.drawText(gObd.scanning ? "扫描中..." : "重新扫描", CX, 372, font_zh_26, gObd.scanning ? t.signal : t.bone, 0);
  }
}

static constexpr int HW_ITEM_COUNT = 8;

static void drawDialHwCheck(const Theme &t) {
  float maxScroll = max(0.0f, (float)(HW_ITEM_COUNT * SETUP_ROW_H - SETUP_VIEW_H));
  cv.drawText("‹  硬件自检", CX - 4, 56, font_zh_26, t.bone, 0);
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
  rows[6].name = "卫星定位"; snprintf(rows[6].val, 20, gHw.gpsOk ? "%d星" : "异常", gHw.gpsSats); rows[6].ok = gHw.gpsOk;
  rows[7].name = "IO 扩展";  strcpy(rows[7].val, gHw.tcaOk ? "正常" : "异常");   rows[7].ok = gHw.tcaOk;

  cv.setClip(0, SETUP_LIST_TOP, 465, LIST_BOT - 1);
  for (int i = 0; i < HW_ITEM_COUNT; i++) {
    float y = SETUP_LIST_TOP + i * SETUP_ROW_H - gApp.hwScroll;
    if (y + SETUP_ROW_H < SETUP_LIST_TOP - 8 || y > LIST_BOT + 8) continue;
    float midY = y + SETUP_ROW_H * 0.5f;
    float dist = fabsf(midY - CY);
    int halfW = min(176, (int)sqrtf(max(4000.0f, 200.0f * 200.0f - dist * dist)));
    int xL = CX - halfW, xR = CX + halfW;
    cv.fillCircle(xL + 7, midY, 5.5f, rows[i].ok ? t.go : t.danger);
    cv.drawText(rows[i].name, xL + 22, (int)midY, font_zh_34, t.bone, -1);
    int nw = cv.measureText(rows[i].name, font_zh_34);
    drawAutoFitRight(rows[i].val, xR, (int)midY, max(70, xR - (xL + 22 + nw + 14)), rows[i].ok ? t.go : t.danger);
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
    out[n++] = SET_SKIN;
    out[n++] = SET_RPM;
    out[n++] = SET_DRIVE;
    out[n++] = SET_DEMO;
  } else {
    out[n++] = SET_HIKE_THEME;
  }
  out[n++] = SET_BRIGHT;
  out[n++] = SET_ROT;
  out[n++] = SET_SOUND;
  out[n++] = SET_HWCHECK;
  out[n++] = SET_TIME_PLUS;
  out[n++] = SET_REBOOT;
  out[n++] = SET_POWEROFF;
  return n;
}

static void getSetupRowText(SetItemId id, const Theme &t, const char *&name, char *val, uint16_t &valCol, bool &hasDot, uint16_t &dotCol) {
  hasDot = false; dotCol = t.signal; valCol = t.bone;
  static const char *kSkinN[3]   = {"徕卡红","博朗橙","极简白"};
  static const char *kRpmN[3]    = {"8000","7000","6000"};
  static const char *kDriveN[3]  = {"自动","手动","混动"};
  static const char *kBrightN[4] = {"100%","75%","45%","20%"};
  static const char *kRotN[4]    = {"0°","90°","180°","270°"};
  static const char *kVolN[4]    = {"静音","低","中","高"};
  switch (id) {
    case SET_MODE:
      name = "使用场景"; hasDot = true; dotCol = t.signal; valCol = t.signal;
      strcpy(val, gCfg.appMode == 1 ? "户外徒步" : "车载 OBD"); break;
    case SET_BLE:
      name = "蓝牙"; hasDot = true; dotCol = gObd.connected ? t.go : t.danger; valCol = dotCol;
      if (gObd.connected) snprintf(val, 24, "%s ›", gObd.activeName);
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

static void triggerSetupAction(SetItemId id) {
  switch (id) {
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
}

static void drawDialSetup(const Theme &t, uint32_t now) {
  if (gApp.setupSub == SUB_BLE)     { drawDialBlePair(t, now); return; }
  if (gApp.setupSub == SUB_HWCHECK) { drawDialHwCheck(t); return; }

  SetItemId items[16];
  int count = getActiveSetupList(items);
  float maxScroll = max(0.0f, (float)(count * SETUP_ROW_H - SETUP_VIEW_H));

  // Bold unified Top Status Pill (OBD/GPX · GPS · Battery/Charging)
  char pwrStr[12];
  if (gHw.charging) snprintf(pwrStr, sizeof(pwrStr), "充%d%%", gHw.batPct);
  else if (gHw.batPresent) snprintf(pwrStr, sizeof(pwrStr), "%d%%", gHw.batPct);
  else strcpy(pwrStr, "USB");

  char stLine[40];
  const char *leftTxt = (gCfg.appMode == 1) ? (gHw.sdOk ? "GPX" : "无卡") : (gObd.connected ? "OBD" : "OBD断");
  uint16_t leftCol = (gCfg.appMode == 1) ? (gHw.sdOk ? t.go : t.amber) : (gObd.connected ? t.go : t.danger);
  snprintf(stLine, sizeof(stLine), "%s · GPS%d · %s", leftTxt, gHw.gpsSats, pwrStr);

  int stW = cv.measureText(stLine, font_zh_26);
  cv.fillRoundRect(CX - stW / 2 - 28, 35, stW + 52, 46, 23, t.surface);
  cv.drawRoundRect(CX - stW / 2 - 28, 35, stW + 52, 46, 23, 1.5f, t.hairline);
  cv.fillCircle(CX - stW / 2 - 11, 58, 5.5f, leftCol);
  cv.drawText(stLine, CX + 6, 58, font_zh_26, t.bone, 0);
  cv.drawThickLine(78, 96, 388, 96, 1.4f, t.hairline, false);

  // Unboxed 3-row pure hairline list with bold 34px typography pulled inward
  cv.setClip(0, SETUP_LIST_TOP, 465, LIST_BOT - 1);
  for (int i = 0; i < count; i++) {
    float y = SETUP_LIST_TOP + i * SETUP_ROW_H - gApp.setupScroll;
    if (y + SETUP_ROW_H < SETUP_LIST_TOP - 8 || y > LIST_BOT + 8) continue;
    float midY = y + SETUP_ROW_H * 0.5f;
    float dist = fabsf(midY - CY);
    int halfW = min(176, (int)sqrtf(max(4000.0f, 200.0f * 200.0f - dist * dist)));
    int xL = CX - halfW, xR = CX + halfW;

    const char *name = ""; char val[24]; uint16_t valCol, dotCol; bool hasDot;
    getSetupRowText(items[i], t, name, val, valCol, hasDot, dotCol);

    int nameX = hasDot ? (xL + 22) : xL;
    if (hasDot) cv.fillCircle(xL + 7, midY, 5.5f, dotCol);
    cv.drawText(name, nameX, (int)midY, font_zh_34, hasDot ? t.bone : t.subText, -1);
    int nw = cv.measureText(name, font_zh_34);
    drawAutoFitRight(val, xR, (int)midY, max(70, xR - (nameX + nw + 16)), valCol);

    if (i < count - 1) cv.drawThickLine(xL, y + SETUP_ROW_H, xR, y + SETUP_ROW_H, 1.2f, t.rim, false);
  }
  cv.drawScrollFade(SETUP_LIST_TOP, LIST_BOT, t.bg);
  cv.resetClip();
  drawArcScrollbar(t, gApp.setupScroll, maxScroll);
}

// ============================================================================
// TOUCH GESTURE ENGINE (Smooth Horizontal Swipe + Inertial Vertical Scroll)
// ============================================================================
static float clampF(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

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
    } else if (gApp.dragPhase == DRAG_RUN && gApp.gear < 6) {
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
      gApp.sosActive = !gApp.sosActive; gApp.sosStepIdx = 0; gApp.sosTimer = 0;
      audioPlay(gApp.sosActive ? SFX_WARN : SFX_BACK);
    }
  } else if (gApp.screen == SCR_OBD) {
    if (y >= LIST_TOP && y <= LIST_BOT) {
      int idx = (int)((y - LIST_TOP + gApp.obdScroll) / OBD_ROW_H);
      if (idx == 0 && gObd.dtcCount > 0) { bleObdRequestClearDtc(); audioPlay(SFX_OK); }
    }
  } else if (gApp.screen == SCR_SETUP) {
    if (gApp.setupSub == SUB_BLE) {
      if (y <= 104) { gApp.setupSub = SUB_NONE; audioPlay(SFX_BACK); }
      else if (y >= 108 && y <= 330) {
        int idx = (y - 108) / 74;
        if (idx >= 0 && idx < min(3, gBleCount)) { bleObdConnectIndex(idx); audioPlay(SFX_OK); }
      } else if (y >= 336 && y <= 408) {
        if (gObd.connected && x >= CX) { bleObdDisconnect(); audioPlay(SFX_BACK); }
        else { bleObdStartScan(); audioPlay(SFX_TAP); }
      }
    } else if (gApp.setupSub == SUB_HWCHECK) {
      if (y <= 100) { gApp.setupSub = SUB_NONE; audioPlay(SFX_BACK); }
    } else if (y >= SETUP_LIST_TOP && y <= LIST_BOT) {
      SetItemId items[16]; int cnt = getActiveSetupList(items);
      int idx = (int)((y - SETUP_LIST_TOP + gApp.setupScroll) / SETUP_ROW_H);
      if (idx >= 0 && idx < cnt) triggerSetupAction(items[idx]);
    }
  }
}

static void pollTouch(uint32_t now) {
  if (!gHw.touchOk) return;
  bool pinActive = (digitalRead(TP_INT) == LOW);
  if (!sTouchIrq && !pinActive && !gApp.touchDown) return;
  sTouchIrq = false;

  int16_t tx[2], ty[2];
  uint8_t n = 0;
  if (i2cLock(10)) {
    Wire.beginTransmission(I2C_ADDR_CST9217);
    if (Wire.endTransmission() == 0) n = sTouch.getPoint(tx, ty, 1);
    i2cUnlock();
  }

  if (n > 0) {
    int x = constrain(tx[0], 0, 465), y = constrain(ty[0], 0, 465);
    gApp.lastActivityMs = now;
    if (gApp.screenOff) { wakeScreen(); return; }

    if (!gApp.touchDown) {
      gApp.touchDown = true;
      gApp.tStartX = gApp.tLastX = x;
      gApp.tStartY = gApp.tLastY = y;
      gApp.tLastMoveMs = now;
      gApp.gestureAxis = 0;
      gApp.moved = false;
      gApp.obdVel = gApp.setupVel = gApp.hwVel = 0;
      gApp.swDidLongReset = false;
      if (gApp.screen == SCR_CHRONO) { gApp.swHoldActive = true; gApp.swHoldStart = now; }
    } else {
      int dx = x - gApp.tStartX, dy = y - gApp.tStartY;
      if (gApp.gestureAxis == 0 && hypotf(dx, dy) > 12.0f) {
        gApp.moved = true;
        gApp.swHoldActive = false;
        bool isScrollable = (gApp.screen == SCR_OBD) ||
                            (gApp.screen == SCR_SETUP && gApp.setupSub != SUB_BLE);
        gApp.gestureAxis = (isScrollable && abs(dy) > abs(dx)) ? 2 : 1;
      }
      if (gApp.gestureAxis == 2) {
        float dY = -(float)(y - gApp.tLastY);
        float dtMove = max(0.01f, (now - gApp.tLastMoveMs) / 1000.0f);
        if (gApp.screen == SCR_OBD) {
          gApp.obdScroll = clampF(gApp.obdScroll + dY, 0, max(0, OBD_ITEM_COUNT * OBD_ROW_H - LIST_VIEW_H));
          gApp.obdVel = dY / dtMove;
        } else if (gApp.screen == SCR_SETUP && gApp.setupSub == SUB_HWCHECK) {
          gApp.hwScroll = clampF(gApp.hwScroll + dY, 0, max(0, HW_ITEM_COUNT * SETUP_ROW_H - SETUP_VIEW_H));
          gApp.hwVel = dY / dtMove;
        } else if (gApp.screen == SCR_SETUP) {
          SetItemId items[16]; int cnt = getActiveSetupList(items);
          gApp.setupScroll = clampF(gApp.setupScroll + dY, 0, max(0, cnt * SETUP_ROW_H - SETUP_VIEW_H));
          gApp.setupVel = dY / dtMove;
        }
      }
      gApp.tLastX = x; gApp.tLastY = y; gApp.tLastMoveMs = now;
    }
  } else if (gApp.touchDown) {
    int dx = gApp.tLastX - gApp.tStartX;
    int8_t axis = gApp.gestureAxis;
    bool wasMoved = gApp.moved;
    gApp.touchDown = false;
    gApp.gestureAxis = 0;
    gApp.swHoldActive = false;

    if (axis == 1) {
      if (gApp.screen == SCR_SETUP && gApp.setupSub != SUB_NONE && dx > 48) {
        gApp.setupSub = SUB_NONE; audioPlay(SFX_BACK);
      } else if (dx < -48) {
        switchScreen(1);
      } else if (dx > 48) {
        switchScreen(-1);
      }
    } else if (!wasMoved && !gApp.swDidLongReset) {
      handleTap(gApp.tStartX, gApp.tStartY, now);
    }
    gApp.swDidLongReset = false;
  }
}

// ============================================================================
// PHYSICAL BUTTONS & RUNTIME STEPPING
// ============================================================================
static void pollButtons(uint32_t now) {
  if (hwPwrShortPressed()) {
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
  if (down && !gApp.bootDown) {
    gApp.bootDown = true; gApp.bootDownMs = now;
    gApp.bootFired5s = false; gApp.bootFired10s = false;
  } else if (down && gApp.bootDown && gCfg.appMode == 1) {
    float sec = (now - gApp.bootDownMs) / 1000.0f;
    if (sec >= 5.0f && !gApp.bootFired5s) {
      gApp.bootFired5s = true;
      gApp.hikeTrackBack = !gApp.hikeTrackBack;
      goToScreen(SCR_HIKE_NAV);
      strcpy(gApp.hikeToast, gApp.hikeTrackBack ? "已开启原路返航" : "恢复向前导航");
      gApp.hikeToastCol = activeTheme().signal;
      gApp.hikeToastUntil = now + 1800;
      audioPlay(SFX_OK);
    }
    if (sec >= 10.0f && !gApp.bootFired10s) {
      gApp.bootFired10s = true;
      gApp.sosActive = true; gApp.sosStepIdx = 0; gApp.sosTimer = 0;
      goToScreen(SCR_HIKE_SOS);
      audioPlay(SFX_WARN);
    }
  } else if (!down && gApp.bootDown) {
    uint32_t held = now - gApp.bootDownMs;
    gApp.bootDown = false;
    if (held > 30 && held < 1200) {
      if (gApp.screenOff) { wakeScreen(); return; }
      if (gCfg.appMode == 0) {
        gCfg.carSkin = (gCfg.carSkin + 1) % 3; cfgSave(); audioPlay(SFX_TAP);
      } else {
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

static void stepRuntime(float dt, uint32_t now) {
  // Inertial scroll decay
  if (gApp.gestureAxis != 2) {
    if (fabsf(gApp.obdVel) > 6.0f) {
      gApp.obdScroll = clampF(gApp.obdScroll + gApp.obdVel * dt, 0, max(0, OBD_ITEM_COUNT * OBD_ROW_H - LIST_VIEW_H));
      gApp.obdVel *= powf(0.05f, dt);
    } else gApp.obdVel = 0;

    if (fabsf(gApp.setupVel) > 6.0f) {
      SetItemId items[16]; int cnt = getActiveSetupList(items);
      gApp.setupScroll = clampF(gApp.setupScroll + gApp.setupVel * dt, 0, max(0, cnt * SETUP_ROW_H - SETUP_VIEW_H));
      gApp.setupVel *= powf(0.05f, dt);
    } else gApp.setupVel = 0;

    if (fabsf(gApp.hwVel) > 6.0f) {
      gApp.hwScroll = clampF(gApp.hwScroll + gApp.hwVel * dt, 0, max(0, HW_ITEM_COUNT * SETUP_ROW_H - SETUP_VIEW_H));
      gApp.hwVel *= powf(0.05f, dt);
    } else gApp.hwVel = 0;
  }

  // Telemetry: real BLE OBD-II OR Desk Demo simulator
  if (gObd.connected) {
    gApp.speedKmh += (gObd.speedKmh - gApp.speedKmh) * min(1.0f, dt * 10.0f);
    gApp.rpm = gObd.rpm;
    gApp.coolantC = (float)gObd.coolantC;
    gApp.gear = gObd.gear;
  } else if (gCfg.demoMode) {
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
        if (gCfg.pb100 <= 0.1f || gApp.split100 < gCfg.pb100) { gCfg.pb100 = gApp.split100; cfgSave(); }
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
      if (ng != gApp.prevGear) {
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
  if (gCfg.appMode == 1 && !gHw.gpsFix) {
    float dir = gApp.hikeTrackBack ? -1.0f : 1.0f;
    gApp.demoHikeProg += dir * dt * 0.12f;
    if (gApp.demoHikeProg >= kDemoTrailN - 1.01f) { gApp.demoHikeProg = kDemoTrailN - 1.01f; gApp.hikeTrackBack = true; }
    else if (gApp.demoHikeProg <= 0.01f) { gApp.demoHikeProg = 0.01f; gApp.hikeTrackBack = false; }
  }
  if (gApp.sosActive) {
    gApp.sosTimer -= dt;
    if (gApp.sosTimer <= 0.0f) {
      const SosStep &st = kSosPattern[gApp.sosStepIdx];
      if (st.on) audioPlay(st.dur > 0.25f ? SFX_SOS_DASH : SFX_SOS_DOT);
      gApp.sosTimer = st.dur;
      gApp.sosStepIdx = (gApp.sosStepIdx + 1) % kSosSteps;
    }
  }
}

// ============================================================================
// ARDUINO SETUP & ZERO-TEAR MAIN LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  cfgLoad();

  // 1. Power up AXP2101 BLDO1 (3.3V AMOLED rail) + explicit LiPo USB charging + TCA9554 GPS_RST
  hwEarlyPowerInit();

  // 2. Initialize 466x466 CO5300 AMOLED at 80MHz QSPI & Big-Endian PSRAM AA Canvas
  sPanel->begin(LCD_QSPI_HZ);
  sPanel->setBrightness(hwBrightnessValue());
  cv.begin();
  const Theme &bt = activeTheme();
  cv.clear(bt.bg);
  cv.fillCircle(CX, CY - 34, 8.0f, bt.signal);
  cv.drawText("ROUNDOBD", CX, CY + 10, font_zh_34, bt.bone, 0, 2);
  cv.flush(sPanel, gCfg.rotation);

  // 3. Initialize CST9217 touch (reset() required after begin() to exit command mode)
  sTouch.setPins(TP_RESET, TP_INT);
  for (int i = 0; i < 3 && !gHw.touchOk; i++) {
    gHw.touchOk = sTouch.begin(Wire, I2C_ADDR_CST9217, IIC_SDA, IIC_SCL);
    if (!gHw.touchOk) delay(120);
  }
  if (gHw.touchOk) {
    sTouch.reset();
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
  Serial.printf("[SYS] RoundOBD AA ready | PMU=%d bat=%dmV(%d%%) chg=%d usb=%d | TP=%d RTC=%d IMU=%d SD=%d(%luMB) AUD=%d\n",
                gHw.pmuOk, gHw.batMv, gHw.batPct, gHw.charging, gHw.usbPresent,
                gHw.touchOk, gHw.rtcOk, gHw.imuOk, gHw.sdOk, (unsigned long)gHw.sdTotalMB, gHw.audioOk);
}

void loop() {
  static uint32_t lastMs = millis();
  static uint32_t lastFrameMs = 0;
  uint32_t now = millis();
  float dt = constrain((now - lastMs) / 1000.0f, 0.001f, 0.05f);
  lastMs = now;

  // Poll touch first; skip sensor I2C during active finger drag for silky-smooth swipe/scroll
  pollTouch(now);
  if (!gApp.touchDown) hwPoll(dt);
  pollButtons(now);
  stepRuntime(dt, now);

  // Render full 466x466 AA frame & flush atomically in ONE 80MHz QSPI burst (~45-55 FPS, zero tearing)
  if (!gApp.screenOff && (now - lastFrameMs >= 16)) {
    lastFrameMs = now;
    const Theme &t = activeTheme();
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
      case SCR_HIKE_SOS: drawDialHikeSos(t, now); break;
      case SCR_SETUP:    drawDialSetup(t, now);  break;
    }

    drawPageDots(t);

    // Physical BOOT hold ring in Hike mode (5s TrackBack / 10s SOS)
    if (gCfg.appMode == 1 && gApp.bootDown && (now - gApp.bootDownMs) > 300) {
      float sec = (now - gApp.bootDownMs) / 1000.0f;
      bool st2 = (sec >= 5.0f);
      float frac = st2 ? constrain((sec - 5.0f) / 5.0f, 0.0f, 1.0f) : constrain(sec / 5.0f, 0.0f, 1.0f);
      uint16_t rc = st2 ? t.danger : t.amber;
      cv.drawThickArc(CX, CY, 224, -90.0f, -90.0f + frac * 360.0f, 6.0f, rc, true);
      cv.fillRoundRect(CX - 110, 22, 220, 44, 22, t.surface);
      cv.drawRoundRect(CX - 110, 22, 220, 44, 22, 1.6f, rc);
      char hb[28];
      snprintf(hb, sizeof(hb), st2 ? "应急呼救 %.1fs" : "原路回家 %.1fs",
               st2 ? max(0.0f, 10.0f - sec) : max(0.0f, 5.0f - sec));
      cv.drawText(hb, CX, 44, font_zh_26, t.bone, 0);
    }

    cv.flush(sPanel, gCfg.rotation);
  }
}
