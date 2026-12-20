// RoundOBD — Universal BLE OBD-II & Warm Trail Outdoor Firmware
// Target: Waveshare ESP32-S3-Touch-AMOLED-1.75-G (SKU 31264, 466x466 CO5300)
// Build:  esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <Arduino_GFX_Library.h>
#include <U8g2lib.h>
#include <TouchDrvCSTXXX.hpp>

#include "pin_config.h"
#include "hw_sys.h"
#include "ble_obd.h"

// ============================================================================
// DISPLAY (CO5300 466x466 QSPI + PSRAM Framebuffer) & TOUCH (CST9217)
// ============================================================================
static Arduino_DataBus *sBus = new Arduino_ESP32QSPI(
  LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
static Arduino_CO5300 *sPanel = new Arduino_CO5300(
  sBus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);
static Arduino_Canvas *gfx = new Arduino_Canvas(LCD_WIDTH, LCD_HEIGHT, sPanel);

static TouchDrvCST92xx sTouch;
static volatile bool sTouchIrq = false;
static void IRAM_ATTR onTouchIsr() { sTouchIrq = true; }

static constexpr int CX = 233;
static constexpr int CY = 233;
static constexpr float DEG2RAD = 0.0174532925f;

// RGB888 -> RGB565 helper
static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3);
}

// ============================================================================
// UNIFIED COLOR THEMES (Car: Dieter Rams x Leica | Hike: MUJI x NITORI x IKEA)
// ============================================================================
static const Theme kCarSkins[3] = {
  // 0: LEICA
  { false, rgb565(0,0,0), rgb565(17,17,17), rgb565(29,29,29), rgb565(30,30,30), rgb565(42,42,42),
    rgb565(58,58,58), rgb565(122,120,115), rgb565(245,243,238),
    rgb565(140,136,130), rgb565(216,212,204), rgb565(245,243,238),
    rgb565(255,36,36), rgb565(74,13,13), rgb565(255,36,36), rgb565(74,13,13),
    rgb565(255,184,0), rgb565(18,232,101),
    rgb565(30,30,30), rgb565(20,20,20), rgb565(28,28,28), rgb565(18,18,18), rgb565(255,255,255) },
  // 1: BRAUN
  { false, rgb565(0,0,0), rgb565(17,17,16), rgb565(28,28,26), rgb565(30,30,28), rgb565(42,42,39),
    rgb565(58,57,54), rgb565(122,118,112), rgb565(245,242,235),
    rgb565(142,138,130), rgb565(214,209,200), rgb565(245,242,235),
    rgb565(255,122,0), rgb565(76,34,0), rgb565(255,40,32), rgb565(76,16,12),
    rgb565(255,122,0), rgb565(20,235,106),
    rgb565(30,30,28), rgb565(20,20,18), rgb565(28,28,26), rgb565(18,18,16), rgb565(255,255,255) },
  // 2: MONO
  { false, rgb565(0,0,0), rgb565(16,16,16), rgb565(28,28,28), rgb565(29,29,29), rgb565(38,38,38),
    rgb565(56,56,56), rgb565(118,118,118), rgb565(255,255,255),
    rgb565(136,136,136), rgb565(212,212,212), rgb565(255,255,255),
    rgb565(255,255,255), rgb565(48,48,48), rgb565(255,36,36), rgb565(74,13,13),
    rgb565(224,224,224), rgb565(20,235,106),
    rgb565(28,28,28), rgb565(20,20,20), rgb565(28,28,28), rgb565(18,18,18), rgb565(255,255,255) },
};

static const Theme kHikeThemes[2] = {
  // 0: MUJI DAYLIGHT COTTON PAPER
  { true, rgb565(244,239,230), rgb565(251,248,242), rgb565(234,225,210), rgb565(223,214,199), rgb565(210,198,180),
    rgb565(194,182,163), rgb565(138,126,110), rgb565(43,37,31),
    rgb565(122,111,97), rgb565(76,67,57), rgb565(43,37,31),
    rgb565(200,91,50), rgb565(242,222,213), rgb565(198,61,48), rgb565(245,220,216),
    rgb565(212,141,31), rgb565(70,115,78),
    rgb565(227,217,199), rgb565(220,227,218), rgb565(230,220,203), rgb565(234,225,210), rgb565(251,248,242) },
  // 1: WARM NIGHT CAMP
  { false, rgb565(22,19,16), rgb565(34,29,24), rgb565(47,40,33), rgb565(48,41,34), rgb565(65,56,46),
    rgb565(80,69,57), rgb565(148,135,118), rgb565(243,236,224),
    rgb565(166,154,136), rgb565(223,214,198), rgb565(243,236,224),
    rgb565(224,109,59), rgb565(74,35,18), rgb565(223,85,73), rgb565(76,26,21),
    rgb565(232,180,76), rgb565(120,184,114),
    rgb565(38,32,26), rgb565(33,39,32), rgb565(41,35,29), rgb565(33,28,23), rgb565(251,248,242) },
};

static const Theme &activeTheme() {
  return (gCfg.appMode == 1) ? kHikeThemes[gCfg.hikeTheme % 2] : kCarSkins[gCfg.carSkin % 3];
}

// ============================================================================
// SCREEN IDS & APPLICATION STATE
// ============================================================================
enum ScreenId : uint8_t {
  SCR_CLOCK = 0,
  SCR_DIGITAL,
  SCR_ANALOG,
  SCR_RPM,
  SCR_DRAG,
  SCR_CHRONO,
  SCR_GMETER,
  SCR_OBD,
  SCR_HIKE_NAV,
  SCR_HIKE_ALT,
  SCR_HIKE_SOS,
  SCR_SETUP,
};

static const ScreenId kCarScreens[]  = { SCR_CLOCK, SCR_DIGITAL, SCR_ANALOG, SCR_RPM, SCR_DRAG, SCR_CHRONO, SCR_GMETER, SCR_OBD, SCR_SETUP };
static const int kCarScreenCount     = sizeof(kCarScreens) / sizeof(kCarScreens[0]);
static const ScreenId kHikeScreens[] = { SCR_CLOCK, SCR_HIKE_NAV, SCR_HIKE_ALT, SCR_CHRONO, SCR_HIKE_SOS, SCR_SETUP };
static const int kHikeScreenCount    = sizeof(kHikeScreens) / sizeof(kHikeScreens[0]);

enum SetupSub : uint8_t { SUB_NONE = 0, SUB_BLE = 1, SUB_HWCHECK = 2 };
enum DragPhase : uint8_t { DRAG_WARN = 0, DRAG_SELECT, DRAG_STAGING, DRAG_ARMED, DRAG_RUN, DRAG_DONE };

struct AppState {
  ScreenId screen = SCR_CLOCK;
  SetupSub setupSub = SUB_NONE;
  bool screenOff = false;
  uint32_t lastActivityMs = 0;
  uint32_t usbLostAtMs = 0;
  bool prevUsb = true;

  // Smoothed display values & Desk Demo simulator
  float dispRpm = 820.0f;
  float demoRpm = 820.0f;
  float demoSpd = 0.0f;
  int   demoGear = 1;
  float demoPhase = 0.0f;

  // Drag Race state machine
  DragPhase dragPhase = DRAG_WARN;
  bool dragModeAuto = false;
  int  stageStep = 0;
  float stageTimer = 0.0f;
  float stageHoldDur = 1.5f;
  float dragTime = 0.0f;
  float dragDist = 0.0f;
  float split60 = 0.0f;
  float split100 = 0.0f;
  float dragPeakG = 0.0f;
  int   perfectShifts = 0;
  int   totalShifts = 0;
  char  calloutText[20] = "";
  uint16_t calloutCol = 0;
  uint32_t calloutUntil = 0;

  // Stopwatch (approved Braun layout)
  bool swRunning = false;
  uint32_t swBaseMs = 0;
  uint32_t swStartMs = 0;
  uint32_t swResetUntil = 0;

  // Scrollable lists
  float obdScroll = 0.0f;
  float setupScroll = 0.0f;

  // G-Meter history trail
  float gHistX[12] = {};
  float gHistY[12] = {};
  int   gHistN = 0;

  // Hiking state
  int   hikeScaleIdx = 1; // 0=150m, 1=300m, 2=600m
  bool  hikeTrackBack = false;
  bool  sosActive = false;
  int   sosStep = 0;
  uint32_t sosNextMs = 0;
  char  hikeToast[28] = "";
  uint32_t hikeToastUntil = 0;

  // Physical BOOT hold progress (Hike: 5s TrackBack, 10s SOS)
  bool  bootDown = false;
  uint32_t bootDownMs = 0;
  bool  bootFired5 = false;
  bool  bootFired10 = false;
};

static AppState gApp;

// Touch gesture tracker
static bool sTouchDown = false;
static int16_t sDownX = 0, sDownY = 0, sLastX = 0, sLastY = 0;
static uint32_t sDownMs = 0;
static int8_t sAxis = 0; // 0=none, 1=horiz, 2=vert
static bool sDidHoldReset = false;

static int getMaxRpm() {
  static const int kSc[3] = {8000, 7000, 6000};
  return kSc[gCfg.rpmScaleIdx % 3];
}
static int getRedlineRpm() {
  static const int kSw[5] = {0, 5500, 6000, 6500, 7000};
  int v = kSw[gCfg.shiftWarnIdx % 5];
  return v > 0 ? min(getMaxRpm() - 300, v) : (int)(getMaxRpm() * 0.86f);
}
static int getTempWarnC() {
  static const int kTw[4] = {105, 100, 110, 0};
  return kTw[gCfg.tempWarnIdx % 4];
}
static int getSpeedWarnKmh() {
  static const int kSp[4] = {120, 100, 140, 0};
  return kSp[gCfg.speedWarnIdx % 4];
}

// ============================================================================
// DRAWING PRIMITIVES (Anti-Flicker PSRAM Canvas + U8g2 Chinese & Large Numerals)
// ============================================================================
static void drawText(const char *txt, int x, int y, const uint8_t *font, uint16_t col, int align = 0) {
  gfx->setFont(font);
  gfx->setTextColor(col);
  int16_t bx = 0, by = 0;
  uint16_t bw = 0, bh = 0;
  gfx->getTextBounds(txt, 0, 0, &bx, &by, &bw, &bh);
  int dx = x;
  if (align == 0) dx = x - (int)bw / 2 - bx;
  else if (align == 1) dx = x - (int)bw - bx;
  else dx = x - bx;
  int dy = y - (int)bh / 2 - by;
  gfx->setCursor(dx, dy);
  gfx->print(txt);
}

static void drawThickArc(int cx, int cy, int r, float deg0, float deg1, int thick, uint16_t col) {
  if (deg1 <= deg0 + 0.3f) return;
  int rIn = r - thick / 2;
  int rOut = r + (thick - thick / 2);
  float step = 3.5f;
  for (float a = deg0; a < deg1; a += step) {
    float b = (a + step > deg1) ? deg1 : (a + step);
    float ra = a * DEG2RAD, rb = b * DEG2RAD;
    int x0 = cx + (int)roundf(cosf(ra) * rIn),  y0 = cy + (int)roundf(sinf(ra) * rIn);
    int x1 = cx + (int)roundf(cosf(ra) * rOut), y1 = cy + (int)roundf(sinf(ra) * rOut);
    int x2 = cx + (int)roundf(cosf(rb) * rOut), y2 = cy + (int)roundf(sinf(rb) * rOut);
    int x3 = cx + (int)roundf(cosf(rb) * rIn),  y3 = cy + (int)roundf(sinf(rb) * rIn);
    gfx->fillTriangle(x0, y0, x1, y1, x2, y2, col);
    gfx->fillTriangle(x0, y0, x2, y2, x3, y3, col);
  }
}

static void drawThickLine(int x0, int y0, int x1, int y1, int w, uint16_t col) {
  if (w <= 1) { gfx->drawLine(x0, y0, x1, y1, col); return; }
  float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
  float len = sqrtf(dx * dx + dy * dy);
  if (len < 0.5f) { gfx->fillCircle(x0, y0, w / 2, col); return; }
  float nx = -dy / len * (w * 0.5f);
  float ny =  dx / len * (w * 0.5f);
  gfx->fillTriangle((int)(x0 + nx), (int)(y0 + ny), (int)(x0 - nx), (int)(y0 - ny), (int)(x1 + nx), (int)(y1 + ny), col);
  gfx->fillTriangle((int)(x0 - nx), (int)(y0 - ny), (int)(x1 - nx), (int)(y1 - ny), (int)(x1 + nx), (int)(y1 + ny), col);
  gfx->fillCircle(x0, y0, w / 2, col);
  gfx->fillCircle(x1, y1, w / 2, col);
}

static void drawTaperedHand(int cx, int cy, float deg, float backLen, float frontLen, float backW, float frontW, uint16_t col) {
  float rad = deg * DEG2RAD;
  float ca = cosf(rad), sa = sinf(rad);
  float px = -sa, py = ca;
  int x0 = cx + (int)(-backLen * ca + px * (backW * 0.5f));
  int y0 = cy + (int)(-backLen * sa + py * (backW * 0.5f));
  int x1 = cx + (int)(-backLen * ca - px * (backW * 0.5f));
  int y1 = cy + (int)(-backLen * sa - py * (backW * 0.5f));
  int x2 = cx + (int)(frontLen * ca - px * (frontW * 0.5f));
  int y2 = cy + (int)(frontLen * sa - py * (frontW * 0.5f));
  int x3 = cx + (int)(frontLen * ca + px * (frontW * 0.5f));
  int y3 = cy + (int)(frontLen * sa + py * (frontW * 0.5f));
  gfx->fillTriangle(x0, y0, x1, y1, x2, y2, col);
  gfx->fillTriangle(x0, y0, x2, y2, x3, y3, col);
}

static void drawTickMark(int cy, float deg, int r0, int r1, int w, uint16_t col) {
  float rad = deg * DEG2RAD;
  int x0 = CX + (int)roundf(cosf(rad) * r0), y0 = cy + (int)roundf(sinf(rad) * r0);
  int x1 = CX + (int)roundf(cosf(rad) * r1), y1 = cy + (int)roundf(sinf(rad) * r1);
  if (w <= 1) gfx->drawLine(x0, y0, x1, y1, col);
  else drawThickLine(x0, y0, x1, y1, w, col);
}

static void drawBraunBtn(const Theme &t, int cx, int cy, int r, bool active, uint16_t borderCol) {
  gfx->drawCircle(cx, cy, r + 4, t.rim);
  gfx->fillCircle(cx, cy, r, active ? t.signalDim : t.surface);
  gfx->drawCircle(cx, cy, r, borderCol);
  gfx->drawCircle(cx, cy, r - 1, borderCol);
}

static void drawPageDots(const Theme &t) {
  if (gApp.screen == SCR_CLOCK) return;
  const ScreenId *list = (gCfg.appMode == 1) ? kHikeScreens : kCarScreens;
  int cnt = (gCfg.appMode == 1) ? kHikeScreenCount : kCarScreenCount;
  int cur = 0;
  for (int i = 0; i < cnt; i++) if (list[i] == gApp.screen) cur = i;
  bool onSos = (gApp.screen == SCR_HIKE_SOS && gApp.sosActive);
  int gap = 11;
  int sx = CX - ((cnt - 1) * gap) / 2;
  for (int i = 0; i < cnt; i++) {
    uint16_t c = (i == cur) ? (onSos ? t.btnText : t.bone) : (onSos ? t.dangerDim : t.tickDim);
    gfx->fillCircle(sx + i * gap, 444, (i == cur) ? 3 : 2, c);
  }
}

static void drawMiniBattery(int x, int y, int pct, uint16_t fillCol, uint16_t rimCol) {
  gfx->drawRoundRect(x, y - 5, 20, 11, 2, rimCol);
  gfx->fillRect(x + 20, y - 2, 2, 5, rimCol);
  int w = max(2, (16 * constrain(pct, 0, 100)) / 100);
  gfx->fillRect(x + 2, y - 3, w, 7, fillCol);
}

// ============================================================================
// TELEMETRY SOURCE ABSTRACTION (Live BLE OBD-II vs Built-in Desk Demo)
// ============================================================================
static bool obdDataValid() { return gObd.connected || gCfg.demoMode; }
static float liveRpm()     { return gObd.connected ? gObd.rpm : gApp.demoRpm; }
static float liveSpeed()   { return gObd.connected ? gObd.speedKmh : gApp.demoSpd; }
static int   liveGear()    { return gObd.connected ? gObd.gear : gApp.demoGear; }
static int   liveCoolant() { return gObd.connected ? gObd.coolantC : 90; }

static void getGearBadge(const Theme &t, char *txt, size_t sz, uint16_t &col, const char *&sub) {
  if (!obdDataValid()) { strncpy(txt, "--", sz); col = t.muted; sub = "状态"; return; }
  if (gCfg.driveMode == 2) {
    if (liveRpm() < 120.0f) { strncpy(txt, "EV", sz); col = t.go; sub = "纯电"; }
    else { strncpy(txt, "HV", sz); col = t.bone; sub = "混动"; }
    return;
  }
  sub = (gCfg.driveMode == 1) ? "手动" : "挡位";
  int g = liveGear();
  if (g <= 0 && liveSpeed() < 2.0f) { strncpy(txt, "N", sz); col = t.muted; }
  else { snprintf(txt, sz, "G%d", max(1, g)); col = (liveRpm() >= getRedlineRpm()) ? t.danger : t.bone; }
}

// ============================================================================
// 00. CLOCKS — Car (3 Master Faces) & Hike (3 MUJI x NITORI x IKEA Faces)
// ============================================================================
static void drawTinySun(int x, int y, int r, uint16_t col) {
  gfx->fillCircle(x, y, r, col);
  for (int i = 0; i < 8; i++) {
    float a = i * 0.785398f;
    gfx->drawLine(x + (int)(cosf(a) * (r + 2)), y + (int)(sinf(a) * (r + 2)),
                  x + (int)(cosf(a) * (r + 5)), y + (int)(sinf(a) * (r + 5)), col);
  }
}

static void drawTinyPine(int x, int y, uint16_t col) {
  gfx->drawLine(x, y, x, y - 12, col);
  gfx->drawLine(x - 5, y - 3, x, y - 9, col);
  gfx->drawLine(x + 5, y - 3, x, y - 9, col);
  gfx->drawLine(x - 4, y - 7, x, y - 13, col);
  gfx->drawLine(x + 4, y - 7, x, y - 13, col);
}

static void drawDialHikeClock(const Theme &t) {
  int Y, M, D, W, H, Mn, S;
  hwGetLocalTime(Y, M, D, W, H, Mn, S);
  static const char *kWkShort[7] = {"周日","周一","周二","周三","周四","周五","周六"};
  static const char *kWkFull[7]  = {"星期日","星期一","星期二","星期三","星期四","星期五","星期六"};
  char hh[4], mm[4], timeBuf[8], dateBuf[24];
  snprintf(hh, sizeof(hh), "%02d", H);
  snprintf(mm, sizeof(mm), "%02d", Mn);
  snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", H, Mn);
  snprintf(dateBuf, sizeof(dateBuf), "%d月%d日 · %s", M, D, kWkShort[W % 7]);

  int face = gCfg.hikeClockFace % 3;
  if (face == 0) {
    // 1. MUJI PARK WALL CLOCK
    for (int i = 0; i < 60; i++) {
      float a = (i * 6 - 90) * DEG2RAD;
      int px = CX + (int)(cosf(a) * 208), py = CY + (int)(sinf(a) * 208);
      gfx->fillCircle(px, py, (i % 5 == 0) ? 3 : 1, (i % 5 == 0) ? t.bone : t.tickDim);
    }
    for (int h = 1; h <= 12; h++) {
      float a = (h * 30 - 90) * DEG2RAD;
      char nb[4]; snprintf(nb, sizeof(nb), "%d", h);
      drawText(nb, CX + (int)(cosf(a) * 170), CY + (int)(sinf(a) * 170), u8g2_font_logisoso24_tn, t.bone, 0);
    }
    drawText(dateBuf, CX, 306, u8g2_font_wqy16_t_gb2312, t.muted, 0);

    float smoothSec = S + (millis() % 1000) / 1000.0f;
    float hrDeg  = ((H % 12) + Mn / 60.0f) * 30.0f - 90.0f;
    float minDeg = (Mn + smoothSec / 60.0f) * 6.0f - 90.0f;
    float secDeg = smoothSec * 6.0f - 90.0f;
    drawThickLine(CX - (int)(cosf(hrDeg * DEG2RAD) * 16), CY - (int)(sinf(hrDeg * DEG2RAD) * 16),
                  CX + (int)(cosf(hrDeg * DEG2RAD) * 102), CY + (int)(sinf(hrDeg * DEG2RAD) * 102), 8, t.bone);
    drawThickLine(CX - (int)(cosf(minDeg * DEG2RAD) * 20), CY - (int)(sinf(minDeg * DEG2RAD) * 20),
                  CX + (int)(cosf(minDeg * DEG2RAD) * 146), CY + (int)(sinf(minDeg * DEG2RAD) * 146), 5, t.bone);
    drawThickLine(CX - (int)(cosf(secDeg * DEG2RAD) * 32), CY - (int)(sinf(secDeg * DEG2RAD) * 32),
                  CX + (int)(cosf(secDeg * DEG2RAD) * 166), CY + (int)(sinf(secDeg * DEG2RAD) * 166), 2, t.signal);
    gfx->fillCircle(CX - (int)(cosf(secDeg * DEG2RAD) * 24), CY - (int)(sinf(secDeg * DEG2RAD) * 24), 4, t.signal);
    gfx->fillCircle(CX, CY, 7, t.signal);
    gfx->fillCircle(CX, CY, 3, t.surface);
  } else if (face == 1) {
    // 2. NITORI CABIN DESK CALENDAR
    const char *greet = (H < 5) ? "夜色安静" : (H < 8) ? "清晨微凉" : (H < 11) ? "上午好"
                      : (H < 14) ? "午后阳光" : (H < 17) ? "山风正好" : (H < 19) ? "日暮归途" : "晚安山野";
    gfx->fillCircle(CX - 46, 68, 4, t.go);
    drawText(greet, CX + 6, 68, u8g2_font_wqy16_t_gb2312, t.go, 0);
    char subWk[24]; snprintf(subWk, sizeof(subWk), "%d月 · %s", M, kWkFull[W % 7]);
    drawText(subWk, CX, 98, u8g2_font_wqy16_t_gb2312, t.muted, 0);

    drawText(timeBuf, CX, 184, u8g2_font_logisoso78_tn, t.bone, 0);

    char pill[28]; snprintf(pill, sizeof(pill), "%d月%d日 · 日落 18:20", M, D);
    gfx->fillRoundRect(CX - 102, 240, 204, 34, 17, t.surface);
    gfx->drawRoundRect(CX - 102, 240, 204, 34, 17, t.hairline);
    drawText(pill, CX, 257, u8g2_font_wqy16_t_gb2312, t.subText, 0);

    // Layered paper-cut mountain horizon at bottom chord
    gfx->fillTriangle(0, 340, 125, 298, 255, 340, t.hillFar);
    gfx->fillTriangle(195, 340, 340, 290, 466, 340, t.hillFar);
    gfx->fillRect(0, 336, 466, 130, t.earthBand);
    gfx->fillTriangle(0, 340, 165, 316, 320, 340, t.earthBand);
    drawTinyPine(104, 334, t.go);
    drawTinyPine(118, 338, t.go);
    drawTinyPine(362, 335, t.go);

    char statBuf[32];
    int altShow = gHw.gpsFix ? (int)gHw.altM : 2140;
    snprintf(statBuf, sizeof(statBuf), "%lu 步 · %dm", (unsigned long)gHw.steps, altShow);
    drawText(statBuf, CX, 388, u8g2_font_wqy16_t_gb2312, t.subText, 0);
  } else {
    // 3. IKEA NORDIC 24-HOUR DAYLIGHT SUNDIAL (Large 92px time + "日落时间 18:20")
    const int ringR = 204;
    auto hourToDeg = [](float h) { return (h - 12.0f) * 15.0f - 90.0f; };
    float riseH = 6.167f, setH = 18.333f;
    float curH = H + Mn / 60.0f + S / 3600.0f;
    drawThickArc(CX, CY, ringR, -180.0f, 180.0f, 14, t.isLight ? rgb565(223,215,200) : rgb565(38,33,28));
    drawThickArc(CX, CY, ringR, hourToDeg(riseH), hourToDeg(setH), 14, t.isLight ? rgb565(237,209,154) : rgb565(92,70,32));
    if (curH > riseH) {
      float endH = (curH < setH) ? curH : setH;
      drawThickArc(CX, CY, ringR, hourToDeg(riseH), hourToDeg(endH), 14, t.amber);
    }
    for (int h = 0; h < 24; h++) {
      float a = hourToDeg((float)h) * DEG2RAD;
      gfx->fillCircle(CX + (int)(cosf(a) * (ringR - 13)), CY + (int)(sinf(a) * (ringR - 13)),
                      (h % 6 == 0) ? 3 : 1, (h % 6 == 0) ? t.tickMid : t.tickDim);
    }
    drawText("正午", CX, 66, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    drawText("子夜", CX, 400, u8g2_font_wqy16_t_gb2312, t.muted, 0);

    float ca = hourToDeg(curH) * DEG2RAD;
    int sx = CX + (int)(cosf(ca) * ringR), sy = CY + (int)(sinf(ca) * ringR);
    gfx->fillCircle(sx, sy, 13, t.surface);
    gfx->drawCircle(sx, sy, 13, (curH >= riseH && curH <= setH) ? t.signal : t.tickMid);
    if (curH >= riseH && curH <= setH) drawTinySun(sx, sy, 4, t.signal);
    else { gfx->fillCircle(sx, sy, 5, t.tickMid); gfx->fillCircle(sx + 3, sy - 2, 4, t.surface); }

    drawText(dateBuf, CX, 140, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    drawText(timeBuf, CX, 224, u8g2_font_logisoso92_tn, t.bone, 0);

    int remMin = (18 * 60 + 20) - (H * 60 + Mn);
    uint16_t sunCol = (remMin > 0 && remMin <= 45) ? t.danger : (remMin > 0 ? t.go : t.muted);
    drawText("日落时间 18:20", CX, 310, u8g2_font_wqy16_t_gb2312, sunCol, 0);
  }
}

static void drawDialCarClock(const Theme &t) {
  int Y, M, D, W, H, Mn, S;
  hwGetLocalTime(Y, M, D, W, H, Mn, S);
  static const char *kDays[7] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
  static const char *kMons[12] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
  char hh[4], mm[4], dstr[24];
  snprintf(hh, sizeof(hh), "%02d", H);
  snprintf(mm, sizeof(mm), "%02d", Mn);
  snprintf(dstr, sizeof(dstr), "%s %02d %s", kDays[W % 7], D, kMons[(M - 1) % 12]);

  int face = gCfg.carClockFace % 3;
  if (face == 0) {
    // 1. TYPE / BOLD
    gfx->fillCircle(CX, 40, 4, t.signal);
    drawText(hh, CX, 148, u8g2_font_logisoso92_tn, t.bone, 0);
    drawThickLine(CX - 22, 232, CX + 22, 232, 5, t.signal);
    drawText(mm, CX, 318, u8g2_font_logisoso92_tn, t.bone, 0);
    drawText(dstr, CX, 408, u8g2_font_helvB18_tf, t.muted, 0);
  } else if (face == 1) {
    // 2. DIETER RAMS AW10
    for (int i = 0; i < 60; i++) {
      bool maj = (i % 5 == 0);
      drawTickMark(CY, i * 6.0f - 90.0f, maj ? 194 : 201, 212, maj ? 3 : 1, maj ? t.bone : t.tickDim);
    }
    gfx->fillTriangle(CX, 54, CX - 6, 44, CX + 6, 44, t.signal);
    for (int h = 1; h <= 12; h++) {
      if (h == 3) continue;
      float a = (h * 30 - 90) * DEG2RAD;
      char nb[4]; snprintf(nb, sizeof(nb), "%d", h);
      drawText(nb, CX + (int)(cosf(a) * 164), CY + (int)(sinf(a) * 164), u8g2_font_helvB24_tf, t.bone, 0);
    }
    drawText("ROUNDOBD", CX, 136, u8g2_font_helvB12_tf, t.tickMid, 0);
    gfx->fillRoundRect(356, CY - 18, 44, 36, 4, t.surface);
    gfx->drawRoundRect(356, CY - 18, 44, 36, 4, t.tickDim);
    char dom[4]; snprintf(dom, sizeof(dom), "%02d", D);
    drawText(dom, 378, CY, u8g2_font_helvB18_tf, t.bone, 0);

    drawTaperedHand(CX, CY, ((H % 12) + Mn / 60.0f) * 30.0f - 90.0f, 18, 114, 8.5f, 6.5f, t.bone);
    drawTaperedHand(CX, CY, (Mn + S / 60.0f) * 6.0f - 90.0f, 22, 162, 5.5f, 4.5f, t.bone);
    drawTaperedHand(CX, CY, S * 6.0f - 90.0f, 34, 182, 2.2f, 1.8f, t.signal);
    gfx->fillCircle(CX, CY, 7, t.signal);
    gfx->fillCircle(CX, CY, 3, t.surface);
  } else {
    // 3. MASSIMO VIGNELLI
    drawText(hh, CX - 18, 214, u8g2_font_logisoso92_tn, t.bone, 1);
    gfx->fillRect(CX - 5, 206, 10, 10, t.signal);
    drawText(mm, CX + 18, 214, u8g2_font_logisoso92_tn, t.muted, -1);
    drawText(dstr, CX, 326, u8g2_font_helvB18_tf, t.muted, 0);
  }
}

// ============================================================================
// 01-03. CAR INSTRUMENT GAUGES (Digital / Analog / Pure RPM)
// ============================================================================
static void drawDialDigital(const Theme &t) {
  bool avail = obdDataValid();
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm(), maxK = maxRpm / 1000;
  float ratio = avail ? constrain(gApp.dispRpm / maxRpm, 0.0f, 1.0f) : 0.0f;
  float redFrac = (float)redRpm / maxRpm;
  float start = 142.0f, span = 256.0f;
  float curEnd = start + span * ratio;

  drawThickArc(CX, CY, 216, start, start + span * redFrac, 11, t.rim);
  drawThickArc(CX, CY, 216, start + span * redFrac, start + span, 11, t.dangerDim);
  if (avail && ratio > 0.005f) {
    float safeEnd = min(curEnd, start + span * redFrac);
    uint16_t barCol = (gApp.dispRpm >= redRpm * 0.88f) ? t.amber : t.bone;
    drawThickArc(CX, CY, 216, start, safeEnd, 11, barCol);
    if (curEnd > start + span * redFrac) drawThickArc(CX, CY, 216, start + span * redFrac, curEnd, 11, t.danger);
  }

  int totalTicks = maxK * 5;
  for (int i = 0; i <= totalTicks; i++) {
    float a = start + (span * i) / totalTicks;
    bool maj = (i % 5 == 0);
    bool isRed = ((float)i / totalTicks) >= redFrac - 0.001f;
    drawTickMark(CY, a, maj ? 188 : 196, 204, maj ? 3 : 1, isRed ? t.danger : (maj ? t.tickMajor : t.tickDim));
    if (maj) {
      char nb[4]; snprintf(nb, sizeof(nb), "%d", i / 5);
      drawText(nb, CX + (int)(cosf(a * DEG2RAD) * 164), CY + (int)(sinf(a * DEG2RAD) * 164),
               u8g2_font_helvB18_tf, isRed ? t.danger : t.bone, 0);
    }
  }
  drawText("x1000", CX, 108, u8g2_font_helvB14_tf, t.muted, 0);

  int spdLim = getSpeedWarnKmh();
  int spd = (int)roundf(liveSpeed());
  bool overSpd = (spdLim > 0 && spd >= spdLim);
  char spdBuf[8];
  if (avail) snprintf(spdBuf, sizeof(spdBuf), "%d", spd);
  else strcpy(spdBuf, "--");
  drawText(spdBuf, CX, 204, u8g2_font_logisoso92_tn, overSpd ? t.danger : t.bone, 0);
  drawText("km/h", CX, 274, u8g2_font_helvB14_tf, t.muted, 0);

  gfx->drawFastHLine(112, 300, 242, t.hairline);
  gfx->drawFastVLine(CX, 314, 72, t.hairline);

  char gTxt[8]; uint16_t gCol; const char *gSub;
  getGearBadge(t, gTxt, sizeof(gTxt), gCol, gSub);
  drawText(gTxt, 168, 338, u8g2_font_logisoso34_tn, gCol, 0);
  drawText(gSub, 168, 376, u8g2_font_wqy16_t_gb2312, t.muted, 0);

  int cTemp = liveCoolant();
  int tLim = getTempWarnC();
  bool isHev = (gCfg.driveMode == 2 && !(tLim > 0 && cTemp >= tLim));
  char rBuf[12];
  if (!avail) strcpy(rBuf, "--");
  else if (isHev) snprintf(rBuf, sizeof(rBuf), "%d%%", gObd.hvSocPct);
  else snprintf(rBuf, sizeof(rBuf), "%dC", cTemp);
  drawText(rBuf, 298, 338, u8g2_font_logisoso34_tn, (tLim > 0 && cTemp >= tLim) ? t.danger : t.bone, 0);
  drawText(isHev ? "电量" : "水温", 298, 376, u8g2_font_wqy16_t_gb2312, t.muted, 0);
}

static void drawDialAnalog(const Theme &t) {
  bool avail = obdDataValid();
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm(), maxK = maxRpm / 1000;
  int cy = 224;
  float start = 148.0f, span = 244.0f;
  float ratio = avail ? constrain(gApp.dispRpm / maxRpm, 0.0f, 1.0f) : 0.0f;
  float redFrac = (float)redRpm / maxRpm;
  float ang = start + span * ratio;

  drawThickArc(CX, cy, 210, start, start + span, 2, t.hairline);
  drawThickArc(CX, cy, 210, start + span * redFrac, start + span, 6, t.danger);

  int totalTicks = maxK * 10;
  for (int i = 0; i <= totalTicks; i++) {
    float a = start + (span * i) / totalTicks;
    bool thou = (i % 10 == 0), half = (i % 5 == 0 && !thou);
    bool isRed = ((float)i / totalTicks) >= redFrac - 0.001f;
    drawTickMark(cy, a, thou ? 182 : (half ? 192 : 199), 207, thou ? 3 : (half ? 2 : 1),
                 isRed ? t.danger : (thou ? t.tickMajor : (half ? t.tickMid : t.tickDim)));
    if (thou) {
      char nb[4]; snprintf(nb, sizeof(nb), "%d", i / 10);
      drawText(nb, CX + (int)(cosf(a * DEG2RAD) * 158), cy + (int)(sinf(a * DEG2RAD) * 158),
               u8g2_font_helvB24_tf, isRed ? t.danger : t.bone, 0);
    }
  }
  drawText("x1000", CX, 134, u8g2_font_helvB14_tf, t.muted, 0);

  char spdBuf[8];
  if (avail) snprintf(spdBuf, sizeof(spdBuf), "%d", (int)roundf(liveSpeed()));
  else strcpy(spdBuf, "--");
  drawText(spdBuf, CX, 314, u8g2_font_logisoso62_tn, t.bone, 0);

  gfx->drawFastHLine(136, 358, 194, t.hairline);
  char gTxt[8]; uint16_t gCol; const char *gSub;
  getGearBadge(t, gTxt, sizeof(gTxt), gCol, gSub);
  drawText(gTxt, 162, 382, u8g2_font_helvB18_tf, gCol, 0);
  drawText("KM/H", CX, 382, u8g2_font_helvB14_tf, t.muted, 0);
  char tb[8]; snprintf(tb, sizeof(tb), "%dC", liveCoolant());
  drawText(avail ? tb : "--", 304, 382, u8g2_font_helvB18_tf, t.bone, 0);

  if (avail) drawTaperedHand(CX, cy, ang, 30, 186, 9.0f, 2.4f, t.signal);
  gfx->fillCircle(CX, cy, 14, t.surfaceHi);
  gfx->drawCircle(CX, cy, 14, t.tickDim);
  gfx->fillCircle(CX, cy, 5, t.bone);
}

static void drawDialRpm(const Theme &t) {
  bool avail = obdDataValid();
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm();
  float ratio = avail ? constrain(gApp.dispRpm / maxRpm, 0.0f, 1.0f) : 0.0f;
  float redFrac = (float)redRpm / maxRpm;
  bool isRed = avail && gApp.dispRpm >= redRpm;
  bool isHigh = avail && gApp.dispRpm >= redRpm * 0.88f;
  bool isMid = avail && gApp.dispRpm >= 2200.0f && !isHigh;

  uint16_t ringCol = !avail ? t.tickDim : isHigh ? t.danger : isMid ? t.go : t.bone;
  drawThickArc(CX, CY, 224, -180.0f, 180.0f, 6, ringCol);
  drawThickArc(CX, CY, 203, 135.0f, 405.0f, 14, t.rim);
  drawTickMark(CY, 135.0f + 270.0f * redFrac, 196, 210, 3, t.danger);
  if (avail && ratio > 0.005f) {
    drawThickArc(CX, CY, 203, 135.0f, 135.0f + 270.0f * ratio, 14, isRed ? t.danger : t.signal);
  }

  gfx->drawFastHLine(CX - 32, 114, 21, t.hairline);
  gfx->drawFastHLine(CX + 11, 114, 21, t.hairline);
  gfx->fillCircle(CX, 114, 4, isRed ? t.danger : t.signal);

  char rbuf[8];
  if (avail) snprintf(rbuf, sizeof(rbuf), "%d", (int)roundf(gApp.dispRpm));
  else strcpy(rbuf, "--");
  drawText(rbuf, CX, 232, u8g2_font_logisoso78_tn, isRed ? t.danger : t.bone, 0);
  drawText("rpm", CX, 302, u8g2_font_helvB18_tf, t.muted, 0);
  if (isRed) drawText("高转速", CX, 374, u8g2_font_wqy16_t_gb2312, t.danger, 0);
}

// ============================================================================
// 04. DRAG MODE (Safety Gate -> Mode Select -> F1 5-Light -> 0-120 -> Result)
// ============================================================================
static void startDragRun() {
  gApp.dragTime = 0; gApp.dragDist = 0; gApp.split60 = 0; gApp.split100 = 0;
  gApp.dragPeakG = 0; gApp.perfectShifts = 0; gApp.totalShifts = 0;
  gApp.stageStep = 0; gApp.stageTimer = 0;
  gApp.stageHoldDur = 1.0f + (random(0, 14) * 0.1f);
  if (gApp.dragModeAuto) {
    gApp.dragPhase = DRAG_ARMED;
    audioPlay(SFX_TAP);
  } else {
    gApp.dragPhase = DRAG_STAGING;
    audioPlay(SFX_TAP);
  }
}

static void drawDialDrag(const Theme &t) {
  if (gApp.dragPhase == DRAG_WARN) {
    gfx->drawTriangle(CX, 62, CX + 17, 92, CX - 17, 92, t.danger);
    gfx->drawFastVLine(CX, 73, 10, t.danger);
    gfx->fillCircle(CX, 87, 2, t.danger);
    drawText("安全提示", CX, 116, u8g2_font_wqy16_t_gb2312, t.danger, 0);
    gfx->drawFastHLine(112, 138, 242, t.hairline);
    drawText("请在封闭路段或赛道使用", CX, 174, u8g2_font_wqy16_t_gb2312, t.bone, 0);
    drawText("确认路况干燥 · 无行人车辆", CX, 208, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    drawText("严禁公共道路超速驾驶", CX, 240, u8g2_font_wqy16_t_gb2312, t.danger, 0);
    gfx->drawFastHLine(112, 274, 242, t.hairline);
    drawBraunBtn(t, CX, 348, 38, false, t.bone);
    drawText("OK", CX, 348, u8g2_font_helvB18_tf, t.bone, 0);
    return;
  }

  if (gApp.dragPhase == DRAG_SELECT) {
    gfx->fillCircle(CX, 42, 3, t.signal);
    drawText("直线加速", CX, 68, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    gfx->drawFastHLine(112, 92, 242, t.hairline);

    bool a0 = !gApp.dragModeAuto;
    gfx->drawCircle(100, 138, 9, a0 ? t.signal : t.tickDim);
    if (a0) gfx->fillCircle(100, 138, 5, t.signal);
    drawText("F1 五灯发车", 124, 128, u8g2_font_wqy16_t_gb2312, a0 ? t.bone : t.muted, -1);
    drawText("五灯逐亮 · 熄灯起跑", 124, 154, u8g2_font_wqy16_t_gb2312, a0 ? t.muted : t.tickDim, -1);
    drawText("01", 364, 138, u8g2_font_helvB18_tf, a0 ? t.signal : t.tickDim, 1);

    gfx->drawFastHLine(94, 182, 278, t.hairline);

    bool a1 = gApp.dragModeAuto;
    gfx->drawCircle(100, 226, 9, a1 ? t.signal : t.tickDim);
    if (a1) gfx->fillCircle(100, 226, 5, t.signal);
    drawText("油门自动起表", 124, 216, u8g2_font_wqy16_t_gb2312, a1 ? t.bone : t.muted, -1);
    drawText("静止待命 · 车动即计", 124, 242, u8g2_font_wqy16_t_gb2312, a1 ? t.muted : t.tickDim, -1);
    drawText("02", 364, 226, u8g2_font_helvB18_tf, a1 ? t.signal : t.tickDim, 1);

    gfx->drawFastHLine(112, 272, 242, t.hairline);
    drawBraunBtn(t, CX, 348, 40, false, t.signal);
    gfx->fillCircle(CX, 334, 3, t.signal);
    drawText("开始", CX, 356, u8g2_font_wqy16_t_gb2312, t.bone, 0);
    return;
  }

  if (gApp.dragPhase == DRAG_DONE) {
    drawText("加速成绩", CX, 68, u8g2_font_wqy16_t_gb2312, t.go, 0);
    char b100[12];
    if (gApp.split100 > 0.1f) snprintf(b100, sizeof(b100), "%.2fs", gApp.split100);
    else strcpy(b100, "--");
    drawText(b100, CX, 138, u8g2_font_logisoso62_tn, t.bone, 0);
    char pb[28]; snprintf(pb, sizeof(pb), "0-100 · 最佳 %.2fs", gCfg.pb100);
    drawText(pb, CX, 192, u8g2_font_wqy16_t_gb2312, t.muted, 0);

    gfx->drawFastHLine(96, 216, 274, t.hairline);
    gfx->drawFastHLine(96, 288, 274, t.hairline);
    gfx->drawFastHLine(96, 360, 274, t.hairline);
    gfx->drawFastVLine(CX, 216, 144, t.hairline);

    char c0[12], c1[12], c2[12], c3[12];
    snprintf(c0, sizeof(c0), gApp.split60 > 0 ? "%.2fs" : "--", gApp.split60);
    snprintf(c1, sizeof(c1), "%.2fs", gApp.dragTime);
    snprintf(c2, sizeof(c2), "%.2fG", gApp.dragPeakG);
    snprintf(c3, sizeof(c3), "%d/%d", gApp.perfectShifts, gApp.totalShifts);

    drawText(c0, 164, 242, u8g2_font_helvB24_tf, t.bone, 0); drawText("0-60", 164, 270, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    drawText(c1, 302, 242, u8g2_font_helvB24_tf, t.bone, 0); drawText("0-120", 302, 270, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    drawText(c2, 164, 314, u8g2_font_helvB24_tf, t.bone, 0); drawText("峰值G", 164, 342, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    drawText(c3, 302, 314, u8g2_font_helvB24_tf, t.bone, 0); drawText("完美换挡", 302, 342, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    drawText("轻点屏幕重测", CX, 394, u8g2_font_wqy16_t_gb2312, t.muted, 0);
    return;
  }

  // STAGING / ARMED / RUNNING
  int maxRpm = getMaxRpm(), redRpm = getRedlineRpm();
  float ratio = constrain(gApp.dispRpm / maxRpm, 0.0f, 1.0f);
  float start = 142.0f, span = 256.0f;
  drawThickArc(CX, CY, 215, start, start + span, 11, t.rim);
  if (ratio > 0.01f) {
    uint16_t bc = (gApp.dispRpm >= redRpm) ? t.danger : (gApp.dispRpm >= redRpm * 0.88f ? t.go : t.bone);
    drawThickArc(CX, CY, 215, start, start + span * ratio, 11, bc);
  }

  // F1 5-Light Gantry visible during STAGING, vanishes once launched
  if (gApp.dragPhase == DRAG_STAGING) {
    gfx->drawFastHLine(CX - 62, 80, 124, t.rim);
    for (int i = 0; i < 5; i++) {
      int lx = CX - 52 + i * 26;
      bool lit = (gApp.stageStep >= i + 1 && gApp.stageStep <= 5);
      gfx->fillCircle(lx, 80, 7, lit ? t.danger : t.surface);
      gfx->drawCircle(lx, 80, 8, lit ? t.danger : t.tickDim);
    }
    drawText(gApp.stageStep < 5 ? "等待五灯全亮" : "准备熄灯出发", CX, 126, u8g2_font_wqy16_t_gb2312, t.bone, 0);
  } else if (gApp.dragPhase == DRAG_ARMED) {
    drawText("踩油门自动起表", CX, 114, u8g2_font_wqy16_t_gb2312, t.amber, 0);
  } else if (millis() < gApp.calloutUntil && gApp.calloutText[0]) {
    drawText(gApp.calloutText, CX, 114, u8g2_font_wqy16_t_gb2312, gApp.calloutCol, 0);
  }

  char tbuf[12]; snprintf(tbuf, sizeof(tbuf), "%.2f", gApp.dragTime);
  drawText(tbuf, CX, 198, u8g2_font_logisoso78_tn, (gApp.dragPhase == DRAG_RUN) ? t.bone : t.muted, 0);

  gfx->drawFastHLine(106, 288, 254, t.hairline);
  gfx->drawFastVLine(184, 304, 68, t.hairline);
  gfx->drawFastVLine(282, 304, 68, t.hairline);

  char gTxt[8]; uint16_t gCol; const char *gSub;
  getGearBadge(t, gTxt, sizeof(gTxt), gCol, gSub);
  drawText(gTxt, 142, 326, u8g2_font_helvB24_tf, gCol, 0);
  drawText(gSub, 142, 362, u8g2_font_wqy16_t_gb2312, t.muted, 0);

  char sb[8]; snprintf(sb, sizeof(sb), "%d", (int)roundf(liveSpeed()));
  drawText(sb, CX, 326, u8g2_font_logisoso34_tn, t.bone, 0);
  drawText("km/h", CX, 362, u8g2_font_helvB14_tf, t.muted, 0);

  char db[10]; snprintf(db, sizeof(db), "%dm", (int)roundf(gApp.dragDist));
  drawText(db, 324, 326, u8g2_font_helvB24_tf, t.bone, 0);
  drawText("距离", 324, 362, u8g2_font_wqy16_t_gb2312, t.muted, 0);

  // 0-120 km/h progress bar
  gfx->drawFastHLine(146, 392, 174, t.rim);
  int pw = (int)(174.0f * constrain(liveSpeed() / 120.0f, 0.0f, 1.0f));
  if (pw > 1) drawThickLine(146, 392, 146 + pw, 392, 3, t.signal);
}

// ============================================================================
// 05. STOPWATCH (Approved Braun Chronograph Layout)
// ============================================================================
static uint32_t swElapsed() {
  return gApp.swRunning ? gApp.swBaseMs + (millis() - gApp.swStartMs) : gApp.swBaseMs;
}

static void drawDialChrono(const Theme &t) {
  uint32_t ms = swElapsed();
  uint32_t totSec = ms / 1000;
  int mm = (totSec / 60) % 100, ss = totSec % 60, cs = (ms % 1000) / 10;

  for (int i = 0; i < 60; i++) {
    bool maj = (i % 5 == 0), card = (i % 15 == 0), pass = (ms > 0 && i <= ss);
    uint16_t col = card ? (i == 0 ? t.signal : (pass ? t.bone : t.tickMid))
                        : (pass ? (maj ? t.bone : t.muted) : (maj ? t.tickDim : t.rim));
    drawTickMark(CY, i * 6.0f - 90.0f, card ? 184 : (maj ? 190 : 199), 210, card ? 3 : (maj ? 2 : 1), col);
  }
  if (ms > 0) {
    float sweep = -90.0f + ((ms % 60000) / 60000.0f) * 360.0f;
    drawThickArc(CX, CY, 217, -90.0f, sweep, 3, gApp.swRunning ? t.signal : t.muted);
  }
  if (millis() < gApp.swResetUntil) drawText("ZEROED", CX, 114, u8g2_font_helvB14_tf, t.go, 0);
  else {
    gfx->fillCircle(CX, 92, 3, gApp.swRunning ? t.signal : (ms > 0 ? t.amber : t.tickDim));
    drawText("CHRONO", CX, 116, u8g2_font_helvB14_tf, t.tickMid, 0);
  }

  char tbuf[12], cbuf[8];
  snprintf(tbuf, sizeof(tbuf), "%02d:%02d", mm, ss);
  snprintf(cbuf, sizeof(cbuf), ".%02d", cs);
  drawText(tbuf, CX, 206, u8g2_font_logisoso78_tn, t.bone, 0);
  drawText(cbuf, CX, 282, u8g2_font_logisoso34_tn, gApp.swRunning ? t.signal : t.muted, 0);

  drawBraunBtn(t, CX, 362, 28, gApp.swRunning, gApp.swRunning ? t.signal : t.tickDim);
  if (gApp.swRunning) gfx->fillRoundRect(CX - 6, 356, 12, 12, 2, t.bone);
  else gfx->fillCircle(CX, 362, 6, t.signal);
}

// ============================================================================
// 06. G-METER (Live QMI8658 6-Axis IMU)
// ============================================================================
static void drawDialGMeter(const Theme &t) {
  const int gy = 196, maxR = 114;
  drawText("G 值", CX, 52, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  gfx->drawCircle(CX, gy, maxR / 3, t.rim);
  gfx->drawCircle(CX, gy, (maxR * 2) / 3, t.hairline);
  gfx->drawCircle(CX, gy, maxR, t.tickDim);
  gfx->drawFastHLine(CX - maxR, gy, maxR * 2, t.rim);
  gfx->drawFastVLine(CX, gy - maxR, maxR * 2, t.rim);

  for (int i = 0; i < gApp.gHistN; i++) {
    int tx = CX + (int)(constrain(gApp.gHistX[i] / 1.5f, -1.0f, 1.0f) * maxR);
    int ty = gy + (int)(constrain(gApp.gHistY[i] / 1.5f, -1.0f, 1.0f) * maxR);
    gfx->fillCircle(tx, ty, 2 + i / 4, t.tickDim);
  }
  int bx = CX + (int)(constrain(gHw.latG / 1.5f, -1.0f, 1.0f) * maxR);
  int by = gy + (int)(constrain(gHw.longG / 1.5f, -1.0f, 1.0f) * maxR);
  drawThickLine(CX, gy, bx, by, 2, t.signal);
  gfx->fillCircle(bx, by, 8, t.signal);
  gfx->fillCircle(bx, by, 3, t.bone);

  gfx->drawFastHLine(100, 330, 266, t.hairline);
  gfx->drawFastVLine(188, 344, 52, t.hairline);
  gfx->drawFastVLine(278, 344, 52, t.hairline);

  char b0[10], b1[10], b2[10];
  snprintf(b0, sizeof(b0), "%+.2f", gHw.latG);
  snprintf(b1, sizeof(b1), "%.2f", gHw.peakG);
  snprintf(b2, sizeof(b2), "%+.2f", gHw.longG);
  drawText(b0, 142, 356, u8g2_font_helvB24_tf, t.bone, 0); drawText("横向", 142, 388, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  drawText(b1, CX,  356, u8g2_font_helvB24_tf, t.signal, 0); drawText("峰值G", CX,  388, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  drawText(b2, 324, 356, u8g2_font_helvB24_tf, t.bone, 0); drawText("纵向", 324, 388, u8g2_font_wqy16_t_gb2312, t.muted, 0);
}

// ============================================================================
// 07. OBD DIAGNOSTICS (Scrollable Single-Line Live PIDs + DTC Clear)
// ============================================================================
static constexpr int LIST_TOP = 92;
static constexpr int LIST_BOT = 410;
static constexpr int ROW_H = 56;

static void drawDialObd(const Theme &t) {
  bool ok = obdDataValid();
  gfx->fillCircle(CX - 54, 56, 4, ok ? t.go : t.danger);
  drawText("OBD 诊断", CX + 8, 56, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  gfx->drawFastHLine(112, 82, 242, t.hairline);

  struct Row { const char *k; char v[16]; uint16_t col; bool dot; uint16_t dcol; };
  Row rows[10];
  int n = 0;
  auto add = [&](const char *k, const char *v, uint16_t c, bool d = false, uint16_t dc = 0) {
    rows[n].k = k; strncpy(rows[n].v, v, 15); rows[n].v[15] = '\0';
    rows[n].col = c; rows[n].dot = d; rows[n].dcol = dc; n++;
  };
  char b[16];
  if (gObd.dtcCount > 0) add(gObd.dtcCode, "点此清除", t.danger, true, t.danger);
  else add("故障码", "无故障", t.go, true, t.go);
  snprintf(b, sizeof(b), ok ? "%d C" : "--", liveCoolant()); add("冷却液温度", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%d C" : "--", gObd.oilTempC); add("机油温度", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%.1f V" : "--", gObd.voltageV); add("电瓶电压", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%d" : "--", (int)roundf(liveRpm())); add("发动机转速", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%d km/h" : "--", (int)roundf(liveSpeed())); add("实时车速", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%d kPa" : "--", gObd.mapKpa); add("进气压力", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%d %%" : "--", gObd.loadPct); add("发动机负荷", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%d %%" : "--", gObd.throttlePct); add("节气门开度", b, t.bone);
  snprintf(b, sizeof(b), ok ? "%d C" : "--", gObd.intakeTempC); add("进气温度", b, t.bone);

  float maxS = max(0.0f, (float)(n * ROW_H - (LIST_BOT - LIST_TOP)));
  gApp.obdScroll = constrain(gApp.obdScroll, 0.0f, maxS);

  for (int i = 0; i < n; i++) {
    int y = LIST_TOP + i * ROW_H - (int)gApp.obdScroll;
    int mid = y + ROW_H / 2;
    if (mid < LIST_TOP + 12 || mid > LIST_BOT - 12) continue;
    int dist = abs(mid - CY);
    int hw = min(160, (int)sqrtf(max(4000.0f, 198.0f * 198.0f - dist * dist)));
    int xL = CX - hw + 6, xR = CX + hw - 8;
    if (rows[i].dot) {
      gfx->fillCircle(xL + 4, mid, 4, rows[i].dcol);
      drawText(rows[i].k, xL + 16, mid, u8g2_font_wqy16_t_gb2312, rows[i].col, -1);
    } else {
      drawText(rows[i].k, xL, mid, u8g2_font_wqy16_t_gb2312, t.subText, -1);
    }
    drawText(rows[i].v, xR, mid, u8g2_font_wqy16_t_gb2312, rows[i].col, 1);
    if (i < n - 1 && (y + ROW_H) < LIST_BOT) gfx->drawFastHLine(xL, y + ROW_H, xR - xL, t.rim);
  }
}

// ============================================================================
// 08. OUTDOOR HIKING SCREENS (MUJI x NITORI x IKEA Reconstructed Objects)
// ============================================================================
static const int kHikeScales[3] = {150, 300, 600};

static void drawDialHikeNav(const Theme &t) {
  const int foldY = 330;
  const int mx = CX, my = 192;
  int scaleM = kHikeScales[gApp.hikeScaleIdx % 3];
  float pxPerM = 178.0f / scaleM;

  // Soft hand-printed topographic contour rings
  gfx->drawCircle(mx - 42, my - 30, 56, t.contour);
  gfx->drawCircle(mx - 42, my - 30, 108, t.contour);
  gfx->drawCircle(mx + 64, my + 24, 74, t.contour);
  gfx->drawCircle(mx + 64, my + 24, 134, t.contour);

  // Trail breadcrumbs (live LC76G GNSS crumbs or sample ridge preview when indoors)
  float curX = 0, curY = 0, curAlt = gHw.gpsFix ? gHw.altM : 2140.0f;
  float hdgRad = gHw.gpsFix ? (gHw.gpsCourseDeg * DEG2RAD) : 0.25f;
  float ch = cosf(hdgRad), sh = sinf(hdgRad);

  if (gCrumbCount >= 2) {
    curX = gCrumbs[gCrumbCount - 1].x;
    curY = gCrumbs[gCrumbCount - 1].y;
    curAlt = gCrumbs[gCrumbCount - 1].alt;
    uint16_t lineCol = gApp.hikeTrackBack ? t.signal : t.go;
    for (int i = 0; i < gCrumbCount - 1; i++) {
      float dx0 = gCrumbs[i].x - curX, dy0 = gCrumbs[i].y - curY;
      float dx1 = gCrumbs[i + 1].x - curX, dy1 = gCrumbs[i + 1].y - curY;
      int x0 = mx + (int)((dx0 * ch - dy0 * sh) * pxPerM);
      int y0 = my - (int)((dx0 * sh + dy0 * ch) * pxPerM);
      int x1 = mx + (int)((dx1 * ch - dy1 * sh) * pxPerM);
      int y1 = my - (int)((dx1 * sh + dy1 * ch) * pxPerM);
      if (y0 < foldY && y1 < foldY) drawThickLine(x0, y0, x1, y1, gApp.hikeTrackBack ? 7 : 5, lineCol);
      if (gCrumbs[i].mark && y0 < foldY - 12 && y0 > 68) {
        gfx->fillCircle(x0, y0, 9, t.surface);
        gfx->drawCircle(x0, y0, 9, t.go);
        gfx->fillCircle(x0, y0, 4, t.go);
      }
    }
  } else {
    // Graceful indoor preview footpath when waiting for outdoor GNSS satellite fix
    int pts[5][2] = {{mx - 36, my + 82}, {mx - 12, my + 38}, {mx, my}, {mx + 22, my - 48}, {mx + 46, my - 98}};
    for (int i = 0; i < 2; i++) drawThickLine(pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], 4, t.go);
    for (int i = 2; i < 4; i++) drawThickLine(pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], 7, gApp.hikeTrackBack ? t.signal : t.bone);
    gfx->fillCircle(pts[4][0], pts[4][1], 11, t.surface);
    gfx->drawCircle(pts[4][0], pts[4][1], 11, t.signal);
    drawText("山顶", pts[4][0] + 18, pts[4][1], u8g2_font_wqy16_t_gb2312, t.signal, -1);
  }

  // Warm terracotta traveler pin
  gfx->fillTriangle(mx, my - 15, mx - 9, my + 4, mx + 9, my + 4, t.signal);
  gfx->fillCircle(mx, my + 3, 9, t.signal);
  gfx->drawCircle(mx, my + 3, 10, t.surface);
  gfx->fillCircle(mx, my + 3, 3, t.surface);

  // Rotating North stamp on rim
  float na = -hdgRad - 1.570796f;
  int nx = CX + (int)(cosf(na) * 200), ny = CY + (int)(sinf(na) * 200);
  if (ny < foldY - 22) {
    gfx->fillCircle(nx, ny, 14, t.surface);
    gfx->drawCircle(nx, ny, 14, t.signal);
    drawText("北", nx, ny, u8g2_font_wqy16_t_gb2312, t.signal, 0);
  }

  // Cartographic paper scale bar at top
  gfx->drawFastHLine(CX - 36, 56, 72, t.tickMid);
  gfx->drawFastVLine(CX - 36, 50, 7, t.tickMid);
  gfx->drawFastVLine(CX + 36, 50, 7, t.tickMid);
  char scBuf[12]; snprintf(scBuf, sizeof(scBuf), "%d m", scaleM);
  drawText(scBuf, CX, 40, u8g2_font_helvB14_tf, t.muted, 0);

  // Folded-paper bottom note strip
  gfx->fillRect(0, foldY, 466, 466 - foldY, t.surface);
  gfx->drawFastHLine(0, foldY, 466, t.hairline);

  if (millis() < gApp.hikeToastUntil && gApp.hikeToast[0]) {
    drawText(gApp.hikeToast, CX, 366, u8g2_font_wqy16_t_gb2312, t.go, 0);
    char ab[20]; snprintf(ab, sizeof(ab), "海拔 %d 米", (int)roundf(curAlt));
    drawText(ab, CX, 400, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  } else {
    float homeDist = (gCrumbCount > 0) ? sqrtf(curX * curX + curY * curY) : 0.0f;
    const char *lead = gApp.hikeTrackBack ? "沿来路返回起点"
                     : (gHw.gpsFix ? "正在记录山野轨迹" : "等待户外 GPS 定位");
    drawText(lead, CX, 356, u8g2_font_wqy16_t_gb2312, gApp.hikeTrackBack ? t.signal : t.muted, 0);
    char info[32];
    if (gApp.hikeTrackBack) snprintf(info, sizeof(info), "%dm · %dm海拔", (int)roundf(homeDist), (int)roundf(curAlt));
    else snprintf(info, sizeof(info), "%d星 · 海拔 %dm", gHw.gpsSats, (int)roundf(curAlt));
    drawText(info, CX, 396, u8g2_font_wqy16_t_gb2312, gApp.hikeTrackBack ? t.signal : t.bone, 0);
  }
}

static void drawDialHikeAlt(const Theme &t) {
  int Y, M, D, W, H, Mn, S;
  hwGetLocalTime(Y, M, D, W, H, Mn, S);
  float dayFrac = constrain(((H * 60 + Mn) - 370) / 730.0f, 0.0f, 1.0f);
  float arc0 = -146.0f, arc1 = -34.0f;
  float sunDeg = arc0 + (arc1 - arc0) * dayFrac;

  drawThickArc(CX, CY, 198, arc0, arc1, 2, t.hairline);
  if (dayFrac > 0.02f) drawThickArc(CX, CY, 198, arc0, sunDeg, 3, t.amber);
  drawTinySun(CX + (int)(cosf(sunDeg * DEG2RAD) * 198), CY + (int)(sinf(sunDeg * DEG2RAD) * 198), 5, t.amber);

  drawText("日落时间 18:20", CX, 86, u8g2_font_wqy16_t_gb2312, t.go, 0);

  float curAlt = gHw.gpsFix ? gHw.altM : 2140.0f;
  char ab[12]; snprintf(ab, sizeof(ab), "%d", (int)roundf(curAlt));
  drawText(ab, CX - 10, 148, u8g2_font_logisoso78_tn, t.bone, 0);
  drawText("米", CX + 98, 166, u8g2_font_wqy16_t_gb2312, t.muted, -1);
  drawText(gHw.gpsFix ? "GNSS 实时海拔" : "户外定位后自动更新", CX, 198, u8g2_font_wqy16_t_gb2312, t.muted, 0);

  // Full-bleed layered Japanese paper-cut mountains
  const int baseY = 320;
  gfx->fillTriangle(0, baseY, 130, 232, 265, baseY, t.hillFar);
  gfx->fillTriangle(190, baseY, 340, 218, 466, baseY, t.hillFar);
  gfx->fillTriangle(0, baseY, 185, 252, 345, baseY, t.hillMid);
  gfx->fillTriangle(240, baseY, 390, 240, 466, baseY, t.hillMid);
  gfx->fillTriangle(0, baseY, 245, 258, 466, baseY, t.earthBand);
  drawTinyPine(76, 306, t.go);
  gfx->fillCircle(245, 258, 6, t.signal);

  // Seamless oak earth footer
  gfx->fillRect(0, baseY, 466, 466 - baseY, t.earthBand);
  gfx->drawFastHLine(68, baseY, 330, t.hairline);

  int gain = (gCrumbCount > 1) ? max(0, (int)(curAlt - gCrumbs[0].alt)) : 0;
  float km = (gCrumbCount > 1) ? (gCrumbCount * 0.01f) : 0.0f;
  char s0[12], s1[12], s2[12];
  snprintf(s0, sizeof(s0), "+%dm", gain);
  snprintf(s1, sizeof(s1), "%.1fkm", km);
  snprintf(s2, sizeof(s2), "%lu", (unsigned long)gHw.steps);
  drawText(s0, 122, 360, u8g2_font_helvB24_tf, t.go, 0);   drawText("爬升", 122, 394, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  drawText(s1, CX,  360, u8g2_font_helvB24_tf, t.bone, 0); drawText("里程", CX,  394, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  drawText(s2, 344, 360, u8g2_font_helvB24_tf, t.bone, 0); drawText("步数", 344, 394, u8g2_font_wqy16_t_gb2312, t.muted, 0);
}

static void drawDialHikeSos(const Theme &t) {
  double lat = gHw.gpsFix ? gHw.lat : 30.9812;
  double lon = gHw.gpsFix ? gHw.lon : 102.9005;
  int alt = gHw.gpsFix ? (int)roundf(gHw.altM) : 2140;
  char latS[20], lonS[20], altS[20];
  snprintf(latS, sizeof(latS), "%.4f %c", fabs(lat), lat >= 0 ? 'N' : 'S');
  snprintf(lonS, sizeof(lonS), "%.4f %c", fabs(lon), lon >= 0 ? 'E' : 'W');
  snprintf(altS, sizeof(altS), "海拔 %d 米", alt);

  if (gApp.sosActive) {
    gfx->fillScreen(t.danger);
    drawText("留在原地 · 正在呼救", CX, 68, u8g2_font_wqy16_t_gb2312, t.btnText, 0);

    // Synchronized visual Morse SOS strip: . . .  - - -  . . .
    static const int kW[9] = {13,13,13, 32,32,32, 13,13,13};
    int activeGlyph = (gApp.sosStep % 2 == 0) ? (gApp.sosStep / 2) : -1;
    int mx = CX - 134;
    for (int i = 0; i < 9; i++) {
      if (i == 3 || i == 6) mx += 10;
      bool lit = (i == activeGlyph);
      gfx->fillRoundRect(mx, 128, kW[i], 13, 6, lit ? t.btnText : t.dangerDim);
      mx += kW[i] + 9;
    }
    drawText("S  .  O  .  S", CX, 162, u8g2_font_helvB14_tf, t.btnText, 0);
    drawText(latS, CX, 206, u8g2_font_helvB24_tf, t.btnText, 0);
    drawText(lonS, CX, 242, u8g2_font_helvB24_tf, t.btnText, 0);
    drawText(altS, CX, 276, u8g2_font_wqy16_t_gb2312, t.btnText, 0);

    gfx->fillCircle(CX, 344, 44, t.btnText);
    drawText("停止", CX, 344, u8g2_font_wqy16_t_gb2312, t.danger, 0);
    return;
  }

  char satS[24];
  snprintf(satS, sizeof(satS), gHw.gpsFix ? "定位正常 · %d星" : "搜星中 · %d星", gHw.gpsSats);
  gfx->fillCircle(CX - 66, 66, 4, gHw.gpsFix ? t.go : t.amber);
  drawText(satS, CX + 8, 66, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  gfx->drawFastHLine(CX - 52, 92, 104, t.hairline);

  drawText("当前位置", CX, 116, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  drawText(latS, CX, 156, u8g2_font_logisoso28_tn, t.bone, 0);
  drawText(lonS, CX, 200, u8g2_font_logisoso28_tn, t.bone, 0);
  drawText(altS, CX, 244, u8g2_font_wqy16_t_gb2312, t.go, 0);

  gfx->drawCircle(CX, 338, 50, t.signalDim);
  gfx->fillCircle(CX, 338, 44, t.signal);
  drawText("SOS", CX, 328, u8g2_font_helvB24_tf, t.btnText, 0);
  drawText("呼救", CX, 356, u8g2_font_wqy16_t_gb2312, t.btnText, 0);
  drawText("长按 BOOT 10秒", CX, 410, u8g2_font_wqy16_t_gb2312, t.muted, 0);
}

// ============================================================================
// 09. SETUP + BLE OBD PAIR SUB-SCREEN + HARDWARE SELF-TEST SUB-SCREEN
// ============================================================================
struct SettingItem {
  const char *id;
  const char *name;
  bool carOnly;
  bool hikeOnly;
};

static const SettingItem kAllSettings[] = {
  { "mode",    "使用场景", false, false },
  { "ble",     "蓝牙 OBD", true,  false },
  { "demo",    "桌面演示", true,  false },
  { "hthm",    "徒步画面", false, true  },
  { "gpx",     "GPX 记录", false, true  },
  { "skin",    "仪表配色", true,  false },
  { "rscale",  "转速量程", true,  false },
  { "drv",     "动力类型", true,  false },
  { "brt",     "屏幕亮度", false, false },
  { "rot",     "屏幕旋转", false, false },
  { "slp",     "自动息屏", false, false },
  { "ign",     "熄火策略", true,  false },
  { "vol",     "提示音量", false, false },
  { "imu",     "G 值归零", false, false },
  { "tz",      "时区设置", false, false },
  { "clk",     "手动校时", false, false },
  { "hw",      "硬件自检", false, false },
  { "reboot",  "重启设备", false, false },
  { "pwroff",  "立即关机", false, false },
  { "reset",   "恢复默认", false, false },
};
static constexpr int kAllSettingCount = sizeof(kAllSettings) / sizeof(kAllSettings[0]);

static int getVisibleSettings(int *idxs, int maxOut) {
  int n = 0;
  for (int i = 0; i < kAllSettingCount && n < maxOut; i++) {
    if (kAllSettings[i].carOnly && gCfg.appMode != 0) continue;
    if (kAllSettings[i].hikeOnly && gCfg.appMode != 1) continue;
    idxs[n++] = i;
  }
  return n;
}

static void formatSettingVal(const char *id, const Theme &t, char *out, size_t sz, uint16_t &col) {
  col = t.bone;
  if (!strcmp(id, "mode"))    { strcpy(out, gCfg.appMode ? "户外徒步" : "车载 OBD"); col = t.signal; }
  else if (!strcmp(id, "ble")) {
    if (gObd.connected) { snprintf(out, sz, "%s >", gObd.activeName); col = t.go; }
    else { strcpy(out, "扫描配对 >"); col = t.danger; }
  }
  else if (!strcmp(id, "demo"))   { strcpy(out, gCfg.demoMode ? "开启" : "关闭"); col = gCfg.demoMode ? t.amber : t.muted; }
  else if (!strcmp(id, "hthm"))   { strcpy(out, gCfg.hikeTheme ? "夜间柔炭" : "日光纸感"); col = t.signal; }
  else if (!strcmp(id, "gpx"))    { strcpy(out, gCfg.hikeGpxLog ? "记录中" : "关闭"); col = gCfg.hikeGpxLog ? t.go : t.muted; }
  else if (!strcmp(id, "skin"))   { static const char *s[3] = {"徕卡","博朗","纯黑"}; strcpy(out, s[gCfg.carSkin % 3]); col = t.signal; }
  else if (!strcmp(id, "rscale")) { snprintf(out, sz, "%dk", getMaxRpm() / 1000); }
  else if (!strcmp(id, "drv"))    { static const char *d[3] = {"自动","手动","混动"}; strcpy(out, d[gCfg.driveMode % 3]); }
  else if (!strcmp(id, "brt"))    { static const char *b[4] = {"100%","75%","45%","20%"}; strcpy(out, b[gCfg.brightIdx % 4]); }
  else if (!strcmp(id, "rot"))    { snprintf(out, sz, "%d度", (gCfg.rotation % 4) * 90); }
  else if (!strcmp(id, "slp"))    { static const char *s[4] = {"常亮","30秒","2分","5分"}; strcpy(out, s[gCfg.sleepTimeout % 4]); }
  else if (!strcmp(id, "ign"))    { static const char *g[3] = {"忽略","15s息屏","15s关机"}; strcpy(out, g[gCfg.ignOffAction % 3]); }
  else if (!strcmp(id, "vol"))    { static const char *v[4] = {"静音","低","中","高"}; strcpy(out, v[gCfg.volume % 4]); }
  else if (!strcmp(id, "imu"))    { strcpy(out, "点击校准"); col = t.go; }
  else if (!strcmp(id, "tz"))     { snprintf(out, sz, "UTC%+d", gCfg.tzOffset); }
  else if (!strcmp(id, "clk"))    { strcpy(out, "+15分"); col = t.muted; }
  else if (!strcmp(id, "hw"))     { strcpy(out, "查看 >"); col = t.go; }
  else if (!strcmp(id, "reboot")) { strcpy(out, "执行"); col = t.amber; }
  else if (!strcmp(id, "pwroff")) { strcpy(out, "关机"); col = t.danger; }
  else if (!strcmp(id, "reset"))  { strcpy(out, "重置"); col = t.danger; }
}

static void applyDisplayRotation() {
  uint8_t r = gCfg.rotation % 4;
  // CO5300 hardware does not support 90/270 rotation; rotate in PSRAM Arduino_Canvas instead
  gfx->setRotation(r);
  // CST9217 native panel orientation is 180 deg inverted relative to CO5300 rotation 0
  if (r == 0)      { sTouch.setSwapXY(false); sTouch.setMirrorXY(true,  true);  }
  else if (r == 1) { sTouch.setSwapXY(true);  sTouch.setMirrorXY(false, true);  }
  else if (r == 2) { sTouch.setSwapXY(false); sTouch.setMirrorXY(false, false); }
  else             { sTouch.setSwapXY(true);  sTouch.setMirrorXY(true,  false); }
}

static void triggerSetting(const char *id) {
  if (!strcmp(id, "mode")) {
    gCfg.appMode = (gCfg.appMode + 1) % 2;
    gApp.setupScroll = 0;
    gApp.setupSub = SUB_NONE;
    gApp.sosActive = false;
  } else if (!strcmp(id, "ble")) {
    gApp.setupSub = SUB_BLE;
    bleObdStartScan();
    return;
  } else if (!strcmp(id, "demo"))   { gCfg.demoMode = !gCfg.demoMode; }
  else if (!strcmp(id, "hthm"))     { gCfg.hikeTheme = (gCfg.hikeTheme + 1) % 2; }
  else if (!strcmp(id, "gpx"))      { gCfg.hikeGpxLog = !gCfg.hikeGpxLog; }
  else if (!strcmp(id, "skin"))     { gCfg.carSkin = (gCfg.carSkin + 1) % 3; }
  else if (!strcmp(id, "rscale"))   { gCfg.rpmScaleIdx = (gCfg.rpmScaleIdx + 1) % 3; }
  else if (!strcmp(id, "drv"))      { gCfg.driveMode = (gCfg.driveMode + 1) % 3; }
  else if (!strcmp(id, "brt"))      { gCfg.brightIdx = (gCfg.brightIdx + 1) % 4; sPanel->setBrightness(hwBrightnessValue()); }
  else if (!strcmp(id, "rot"))      { gCfg.rotation = (gCfg.rotation + 1) % 4; applyDisplayRotation(); }
  else if (!strcmp(id, "slp"))      { gCfg.sleepTimeout = (gCfg.sleepTimeout + 1) % 4; }
  else if (!strcmp(id, "ign"))      { gCfg.ignOffAction = (gCfg.ignOffAction + 1) % 3; }
  else if (!strcmp(id, "vol"))      { gCfg.volume = (gCfg.volume + 1) % 4; audioApplyVolume(); }
  else if (!strcmp(id, "imu"))      { hwCalibrateImuZero(); audioPlay(SFX_OK); return; }
  else if (!strcmp(id, "tz"))       { gCfg.tzOffset = (gCfg.tzOffset >= 12) ? -12 : (gCfg.tzOffset + 1); }
  else if (!strcmp(id, "clk"))      { hwAdjustClockMinutes(15); }
  else if (!strcmp(id, "hw"))       { gApp.setupSub = SUB_HWCHECK; return; }
  else if (!strcmp(id, "reboot"))   { hwRestart(); return; }
  else if (!strcmp(id, "pwroff"))   { hwPowerOff(); return; }
  else if (!strcmp(id, "reset"))    { cfgResetDefaults(); sPanel->setBrightness(hwBrightnessValue()); applyDisplayRotation(); }
  cfgSave();
}

static void drawSubBlePair(const Theme &t) {
  drawText("< 蓝牙 OBD", CX, 46, u8g2_font_wqy16_t_gb2312, t.bone, 0);
  uint16_t sc = gObd.connected ? t.go : (gObd.connecting ? t.amber : t.muted);
  drawText(gObd.statusText[0] ? gObd.statusText : "点选设备免密配对", CX, 80, u8g2_font_wqy16_t_gb2312, sc, 0);
  gfx->drawFastHLine(92, 104, 282, t.hairline);

  int showN = min(gBleCount, 3);
  if (showN == 0) {
    drawText(gObd.scanning ? "正在扫描附近 OBD..." : "未发现设备 · 点下方重扫", CX, 212, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  } else {
    for (int i = 0; i < showN; i++) {
      int y = 112 + i * 68;
      int mid = y + 34;
      bool isConn = gObd.connected && !strcmp(gCfg.obdMac, gBleList[i].mac);
      gfx->drawCircle(86, mid, 6, isConn ? t.go : t.tickDim);
      if (isConn) gfx->fillCircle(86, mid, 4, t.go);
      drawText(gBleList[i].name, 106, mid - 10, u8g2_font_helvB18_tf, isConn ? t.go : t.bone, -1);
      char sub[32]; snprintf(sub, sizeof(sub), "%s  %ddBm", gBleList[i].likelyObd ? "OBD" : "BLE", gBleList[i].rssi);
      drawText(sub, 106, mid + 14, u8g2_font_helvB12_tf, t.muted, -1);
      if (i < showN - 1) gfx->drawFastHLine(82, y + 68, 302, t.rim);
    }
  }

  gfx->drawFastHLine(112, 324, 242, t.hairline);
  if (gObd.connected) {
    gfx->fillRoundRect(102, 344, 122, 44, 22, t.surface);
    gfx->drawRoundRect(102, 344, 122, 44, 22, t.hairline);
    drawText("重新扫描", 163, 366, u8g2_font_wqy16_t_gb2312, t.bone, 0);
    gfx->fillRoundRect(242, 344, 122, 44, 22, t.surface);
    gfx->drawRoundRect(242, 344, 122, 44, 22, t.danger);
    drawText("断开连接", 303, 366, u8g2_font_wqy16_t_gb2312, t.danger, 0);
  } else {
    gfx->fillRoundRect(CX - 84, 344, 168, 44, 22, t.surface);
    gfx->drawRoundRect(CX - 84, 344, 168, 44, 22, gObd.scanning ? t.signal : t.hairline);
    drawText(gObd.scanning ? "扫描中..." : "重新扫描", CX, 366, u8g2_font_wqy16_t_gb2312, gObd.scanning ? t.signal : t.bone, 0);
  }
}

static void drawSubHwCheck(const Theme &t) {
  drawText("< 硬件自检", CX, 46, u8g2_font_wqy16_t_gb2312, t.bone, 0);
  char pwr[36];
  snprintf(pwr, sizeof(pwr), "电池 %dmV · %.0fC · %s", gHw.batMv, gHw.pmuTempC, gHw.usbPresent ? "USB" : "电池");
  drawText(pwr, CX, 80, u8g2_font_wqy16_t_gb2312, t.muted, 0);
  gfx->drawFastHLine(92, 102, 282, t.hairline);

  struct Chip { const char *name; bool ok; const char *extra; };
  char sdStr[16], gpsStr[16];
  snprintf(sdStr, sizeof(sdStr), gHw.sdOk ? "%luMB" : "无卡", (unsigned long)gHw.sdTotalMB);
  snprintf(gpsStr, sizeof(gpsStr), gHw.gpsOk ? "%d星" : "未就绪", gHw.gpsSats);
  Chip chips[8] = {
    { "AXP2101 电源", gHw.pmuOk,   gHw.pmuOk   ? "OK" : "ERR" },
    { "CST9217 触摸", gHw.touchOk, gHw.touchOk ? "OK" : "ERR" },
    { "QMI8658 六轴", gHw.imuOk,   gHw.imuOk   ? "OK" : "ERR" },
    { "PCF85063 RTC", gHw.rtcOk,   gHw.rtcOk   ? "OK" : "ERR" },
    { "ES8311 音频",  gHw.audioOk, gHw.audioOk ? "OK" : "ERR" },
    { "TCA9554 扩展", gHw.tcaOk,   gHw.tcaOk   ? "OK" : "ERR" },
    { "LC76G GNSS",   gHw.gpsOk,   gpsStr },
    { "microSD 卡",   gHw.sdOk,    sdStr },
  };
  for (int i = 0; i < 8; i++) {
    int y = 124 + i * 34;
    gfx->fillCircle(96, y, 4, chips[i].ok ? t.go : t.danger);
    drawText(chips[i].name, 110, y, u8g2_font_wqy16_t_gb2312, t.bone, -1);
    drawText(chips[i].extra, 368, y, u8g2_font_wqy16_t_gb2312, chips[i].ok ? t.go : t.danger, 1);
  }
  drawText("v" FW_VERSION " · 轻点顶部返回", CX, 404, u8g2_font_wqy16_t_gb2312, t.muted, 0);
}

static void drawDialSetup(const Theme &t) {
  if (gApp.setupSub == SUB_BLE)     { drawSubBlePair(t); return; }
  if (gApp.setupSub == SUB_HWCHECK) { drawSubHwCheck(t); return; }

  drawText("设置", CX, 42, u8g2_font_wqy16_t_gb2312, t.muted, 0);

  // 3-Column Hardware Status Strip
  const int sy = 76;
  gfx->drawFastVLine(184, sy - 8, 16, t.hairline);
  gfx->drawFastVLine(284, sy - 8, 16, t.hairline);
  if (gCfg.appMode == 0) {
    gfx->fillCircle(98, sy, 4, obdDataValid() ? t.go : t.danger);
    drawText(gObd.connected ? "OBD 连" : (gCfg.demoMode ? "演示中" : "OBD 断"), 108, sy, u8g2_font_wqy16_t_gb2312,
             obdDataValid() ? t.bone : t.danger, -1);
  } else {
    gfx->fillCircle(100, sy, 4, gCfg.hikeGpxLog ? t.go : t.muted);
    drawText(gCfg.hikeGpxLog ? "GPX 录" : "GPX 停", 110, sy, u8g2_font_wqy16_t_gb2312, t.bone, -1);
  }
  gfx->fillCircle(200, sy, 4, gHw.gpsFix ? t.go : t.amber);
  char gS[12]; snprintf(gS, sizeof(gS), "GPS %d", gHw.gpsSats);
  drawText(gS, 210, sy, u8g2_font_helvB14_tf, t.bone, -1);

  uint16_t bCol = (gHw.batPct <= 20) ? t.danger : (gHw.batPct <= 40 ? t.amber : t.go);
  drawMiniBattery(296, sy, gHw.batPct, bCol, t.tickMid);
  char bS[8]; snprintf(bS, sizeof(bS), "%d%%", gHw.batPct);
  drawText(bS, 324, sy, u8g2_font_helvB14_tf, t.bone, -1);
  gfx->drawFastHLine(92, 102, 282, t.hairline);

  int idxs[24];
  int cnt = getVisibleSettings(idxs, 24);
  float maxS = max(0.0f, (float)(cnt * ROW_H - (LIST_BOT - 108)));
  gApp.setupScroll = constrain(gApp.setupScroll, 0.0f, maxS);

  for (int i = 0; i < cnt; i++) {
    int y = 108 + i * ROW_H - (int)gApp.setupScroll;
    int mid = y + ROW_H / 2;
    if (mid < 118 || mid > LIST_BOT - 12) continue;
    int dist = abs(mid - CY);
    int hw = min(160, (int)sqrtf(max(4000.0f, 198.0f * 198.0f - dist * dist)));
    int xL = CX - hw + 6, xR = CX + hw - 8;

    const SettingItem &it = kAllSettings[idxs[i]];
    char val[28]; uint16_t vc = t.bone;
    formatSettingVal(it.id, t, val, sizeof(val), vc);
    drawText(it.name, xL, mid, u8g2_font_wqy16_t_gb2312, t.subText, -1);
    drawText(val, xR, mid, u8g2_font_wqy16_t_gb2312, vc, 1);
    if (i < cnt - 1 && (y + ROW_H) < LIST_BOT) gfx->drawFastHLine(xL, y + ROW_H, xR - xL, t.rim);
  }
}

// ============================================================================
// SCREEN NAVIGATION, GESTURES & PHYSICAL BUTTONS
// ============================================================================
static void switchScreen(int delta) {
  const ScreenId *list = (gCfg.appMode == 1) ? kHikeScreens : kCarScreens;
  int cnt = (gCfg.appMode == 1) ? kHikeScreenCount : kCarScreenCount;
  int cur = 0;
  for (int i = 0; i < cnt; i++) if (list[i] == gApp.screen) cur = i;
  gApp.screen = list[(cur + delta + cnt) % cnt];
  gApp.setupSub = SUB_NONE;
  if (gApp.screen == SCR_DRAG && gApp.dragPhase != DRAG_RUN && gApp.dragPhase != DRAG_STAGING) {
    gApp.dragPhase = DRAG_WARN;
  }
  audioPlay(SFX_TAP);
}

static void wakeScreen() {
  gApp.lastActivityMs = millis();
  if (gApp.screenOff) {
    gApp.screenOff = false;
    sPanel->displayOn();
    sPanel->setBrightness(hwBrightnessValue());
    audioSetIdle(false);
  }
}

static void sleepScreen() {
  if (!gApp.screenOff) {
    gApp.screenOff = true;
    sPanel->displayOff();
    audioSetIdle(true);
  }
}

static void handleTap(int16_t x, int16_t y) {
  if (gApp.screen == SCR_CLOCK) {
    if (gCfg.appMode == 1) gCfg.hikeClockFace = (gCfg.hikeClockFace + 1) % 3;
    else gCfg.carClockFace = (gCfg.carClockFace + 1) % 3;
    cfgSave();
    audioPlay(SFX_TAP);
  } else if (gApp.screen == SCR_CHRONO) {
    if (gApp.swRunning) { gApp.swBaseMs += millis() - gApp.swStartMs; gApp.swRunning = false; audioPlay(SFX_BACK); }
    else { gApp.swStartMs = millis(); gApp.swRunning = true; audioPlay(SFX_OK); }
  } else if (gApp.screen == SCR_GMETER) {
    hwResetPeakG();
    audioPlay(SFX_TAP);
  } else if (gApp.screen == SCR_DRAG) {
    if (gApp.dragPhase == DRAG_WARN) {
      if (hypot(x - CX, y - 348) <= 48) { gApp.dragPhase = DRAG_SELECT; audioPlay(SFX_OK); }
    } else if (gApp.dragPhase == DRAG_SELECT) {
      if (y >= 94 && y <= 182)      { gApp.dragModeAuto = false; audioPlay(SFX_TAP); }
      else if (y >= 186 && y <= 274){ gApp.dragModeAuto = true;  audioPlay(SFX_TAP); }
      else if (hypot(x - CX, y - 348) <= 48) startDragRun();
    } else if (gApp.dragPhase == DRAG_DONE) {
      gApp.dragPhase = DRAG_SELECT; audioPlay(SFX_TAP);
    } else if (gApp.dragPhase == DRAG_RUN && gApp.demoGear < 6) {
      // Manual shift tap during Demo Drag Run
      int red = getRedlineRpm();
      gApp.totalShifts++;
      if (gApp.demoRpm >= red * 0.85f && gApp.demoRpm <= red + 120) {
        gApp.perfectShifts++;
        strcpy(gApp.calloutText, "完美换挡"); gApp.calloutCol = activeTheme().go;
        audioPlay(SFX_SHIFT_PERFECT);
      } else if (gApp.demoRpm > red + 120) {
        strcpy(gApp.calloutText, "换挡过慢"); gApp.calloutCol = activeTheme().danger;
        audioPlay(SFX_SHIFT_LATE);
      } else {
        strcpy(gApp.calloutText, "换挡过早"); gApp.calloutCol = activeTheme().amber;
        audioPlay(SFX_SHIFT_EARLY);
      }
      gApp.calloutUntil = millis() + 1000;
      gApp.demoGear++;
      gApp.demoRpm *= 0.68f;
    }
  } else if (gApp.screen == SCR_OBD) {
    int idx = (int)((y - LIST_TOP + gApp.obdScroll) / ROW_H);
    if (idx == 0 && gObd.dtcCount > 0) bleObdRequestClearDtc();
  } else if (gApp.screen == SCR_HIKE_NAV) {
    gApp.hikeScaleIdx = (gApp.hikeScaleIdx + 1) % 3;
    audioPlay(SFX_TAP);
  } else if (gApp.screen == SCR_HIKE_SOS) {
    if (hypot(x - CX, y - 340) <= 52) {
      gApp.sosActive = !gApp.sosActive;
      gApp.sosStep = 0; gApp.sosNextMs = millis();
      audioPlay(gApp.sosActive ? SFX_WARN : SFX_BACK);
    }
  } else if (gApp.screen == SCR_SETUP) {
    if (gApp.setupSub == SUB_BLE) {
      if (y <= 96) { gApp.setupSub = SUB_NONE; audioPlay(SFX_BACK); }
      else if (y >= 112 && y <= 316) {
        int idx = (y - 112) / 68;
        if (idx >= 0 && idx < min(gBleCount, 3)) { bleObdConnectIndex(idx); audioPlay(SFX_TAP); }
      } else if (y >= 332 && y <= 402) {
        if (gObd.connected) {
          if (x < CX) bleObdStartScan();
          else bleObdDisconnect();
        } else bleObdStartScan();
        audioPlay(SFX_TAP);
      }
    } else if (gApp.setupSub == SUB_HWCHECK) {
      if (y <= 96 || y >= 380) { gApp.setupSub = SUB_NONE; audioPlay(SFX_BACK); }
    } else if (y >= 108 && y <= LIST_BOT) {
      int idxs[24];
      int cnt = getVisibleSettings(idxs, 24);
      int row = (int)((y - 108 + gApp.setupScroll) / ROW_H);
      if (row >= 0 && row < cnt) {
        triggerSetting(kAllSettings[idxs[row]].id);
        audioPlay(SFX_TAP);
      }
    }
  }
}

static void pollTouch() {
  static uint32_t lastPoll = 0;
  uint32_t now = millis();
  if (now - lastPoll < 20) return;
  lastPoll = now;
  if (!gHw.touchOk) return;
  if (!sTouchIrq && !sTouchDown) return;
  sTouchIrq = false;

  int16_t x = 0, y = 0;
  bool pressed = false;
  if (i2cLock(15)) {
    // Address-only wake ping prevents CST9217 1000ms I2C timeout lockups
    Wire.beginTransmission(I2C_ADDR_CST9217);
    if (Wire.endTransmission() == 0) {
      pressed = (sTouch.getPoint(&x, &y, 1) > 0);
    }
    i2cUnlock();
  }

  if (pressed) {
    if (gApp.screenOff) { wakeScreen(); sTouchDown = true; sAxis = 1; return; }
    gApp.lastActivityMs = now;
    if (!sTouchDown) {
      sTouchDown = true; sDownX = sLastX = x; sDownY = sLastY = y;
      sDownMs = now; sAxis = 0; sDidHoldReset = false;
    } else {
      int dx = x - sDownX, dy = y - sDownY;
      if (sAxis == 0 && (dx * dx + dy * dy) > 144) {
        bool canVert = (gApp.screen == SCR_OBD || (gApp.screen == SCR_SETUP && gApp.setupSub == SUB_NONE));
        sAxis = (canVert && abs(dy) > abs(dx)) ? 2 : 1;
      }
      if (sAxis == 2) {
        int stepY = sLastY - y;
        if (gApp.screen == SCR_OBD) gApp.obdScroll += stepY;
        else if (gApp.screen == SCR_SETUP) gApp.setupScroll += stepY;
      }
      // Stopwatch long-press reset (800ms)
      if (sAxis == 0 && gApp.screen == SCR_CHRONO && !sDidHoldReset && (now - sDownMs) > 800) {
        gApp.swRunning = false; gApp.swBaseMs = 0; gApp.swResetUntil = now + 900;
        sDidHoldReset = true;
        audioPlay(SFX_BACK);
      }
      sLastX = x; sLastY = y;
    }
  } else if (sTouchDown) {
    sTouchDown = false;
    if (sDidHoldReset) return;
    int dx = sLastX - sDownX;
    if (sAxis == 1) {
      if (gApp.screen == SCR_SETUP && gApp.setupSub != SUB_NONE && dx > 48) {
        gApp.setupSub = SUB_NONE; audioPlay(SFX_BACK);
      } else if (dx < -52) switchScreen(1);
      else if (dx > 52)    switchScreen(-1);
    } else if (sAxis == 0) {
      handleTap(sDownX, sDownY);
    }
  }
}

static void pollButtons(uint32_t now) {
  // 1. PWR button short press (via AXP2101 INTSTS2)
  if (hwPwrShortPressed()) {
    if (gApp.screenOff) wakeScreen();
    else if (gApp.screen == SCR_CHRONO) { handleTap(CX, CY); }
    else sleepScreen();
  }

  // 2. BOOT button (GPIO0, active LOW)
  bool down = (digitalRead(BOOT_BTN_PIN) == LOW);
  if (down && !gApp.bootDown) {
    gApp.bootDown = true;
    gApp.bootDownMs = now;
    gApp.bootFired5 = false;
    gApp.bootFired10 = false;
    wakeScreen();
  } else if (down && gApp.bootDown && gCfg.appMode == 1) {
    uint32_t held = now - gApp.bootDownMs;
    if (held >= 5000 && !gApp.bootFired5) {
      gApp.bootFired5 = true;
      gApp.screen = SCR_HIKE_NAV;
      gApp.hikeTrackBack = !gApp.hikeTrackBack;
      snprintf(gApp.hikeToast, sizeof(gApp.hikeToast), gApp.hikeTrackBack ? "开始原路回家" : "继续向前走");
      gApp.hikeToastUntil = now + 1800;
      audioPlay(SFX_OK);
    }
    if (held >= 10000 && !gApp.bootFired10) {
      gApp.bootFired10 = true;
      gApp.screen = SCR_HIKE_SOS;
      gApp.sosActive = true;
      gApp.sosStep = 0; gApp.sosNextMs = now;
      audioPlay(SFX_WARN);
    }
  } else if (!down && gApp.bootDown) {
    gApp.bootDown = false;
    if (!gApp.bootFired5 && !gApp.bootFired10 && (now - gApp.bootDownMs) > 35) {
      if (gCfg.appMode == 0) {
        if (gCfg.demoMode && (gApp.screen == SCR_DIGITAL || gApp.screen == SCR_ANALOG || gApp.screen == SCR_RPM)) {
          // Demo shift test sound on desk!
          if (gApp.demoGear < 6) { gApp.demoGear++; audioPlay(SFX_SHIFT_PERFECT); }
          else { gApp.demoGear = 3; audioPlay(SFX_SHIFT_DOWN); }
        } else {
          gCfg.carSkin = (gCfg.carSkin + 1) % 3;
          cfgSave();
          audioPlay(SFX_TAP);
        }
      } else {
        gApp.screen = SCR_HIKE_NAV;
        hwDropWaypoint();
        snprintf(gApp.hikeToast, sizeof(gApp.hikeToast), "已记下 · 路点%d", gCrumbCount);
        gApp.hikeToastUntil = now + 1800;
        audioPlay(SFX_OK);
      }
    }
  }
}

// ============================================================================
// RUNTIME SIMULATION, DRAG ENGINE, SOS MORSE & AUTO-SLEEP
// ============================================================================
static void stepRuntime(float dt, uint32_t now) {
  // Built-in smooth Demo Driving when no live OBD is connected (so user can test on desk!)
  if (gCfg.demoMode && !gObd.connected) {
    if (gApp.screen == SCR_DRAG && gApp.dragPhase == DRAG_RUN) {
      gApp.demoRpm += 2600.0f * dt;
      gApp.demoSpd += (38.0f / max(1, gApp.demoGear)) * dt;
      if (gApp.demoRpm > getRedlineRpm() && gApp.demoGear < 6 && gCfg.driveMode == 0) {
        gApp.demoGear++; gApp.totalShifts++; gApp.perfectShifts++;
        strcpy(gApp.calloutText, "完美换挡"); gApp.calloutCol = activeTheme().go;
        gApp.calloutUntil = now + 950;
        audioPlay(SFX_SHIFT_PERFECT);
        gApp.demoRpm *= 0.68f;
      }
    } else if (gApp.screen == SCR_DRAG && gApp.dragPhase == DRAG_STAGING) {
      gApp.demoRpm = 3100.0f + sinf(now * 0.01f) * 140.0f;
      gApp.demoSpd = 0.0f; gApp.demoGear = 1;
    } else {
      gApp.demoPhase += dt;
      float target = 1100.0f + 4600.0f * (0.5f + 0.5f * sinf(gApp.demoPhase * 0.75f));
      gApp.demoRpm += (target - gApp.demoRpm) * min(1.0f, dt * 3.5f);
      gApp.demoSpd = constrain((gApp.demoRpm - 800.0f) * 0.022f, 0.0f, 165.0f);
      int ng = constrain((int)(gApp.demoSpd / 28.0f) + 1, 1, 6);
      gApp.demoGear = ng;
    }
  }

  // Asymmetric smoothed RPM display (snappy climb, silky flywheel drop)
  float tgtRpm = liveRpm();
  float rate = (tgtRpm >= gApp.dispRpm) ? 20.0f : 9.0f;
  gApp.dispRpm += (tgtRpm - gApp.dispRpm) * min(1.0f, dt * rate);

  // Drag Race state progression
  if (gApp.screen == SCR_DRAG) {
    if (gApp.dragPhase == DRAG_STAGING) {
      gApp.stageTimer += dt;
      if (gApp.stageTimer >= 0.5f) {
        int step = min(5, (int)((gApp.stageTimer - 0.5f) / 1.0f) + 1);
        if (step > gApp.stageStep) { gApp.stageStep = step; audioPlay(SFX_F1_LIGHT); }
      }
      if (gApp.stageTimer >= 4.5f + gApp.stageHoldDur) {
        gApp.stageStep = 6;
        gApp.dragPhase = DRAG_RUN;
        gApp.demoSpd = 0; gApp.demoGear = 1;
        audioPlay(SFX_F1_GO);
      }
    } else if (gApp.dragPhase == DRAG_ARMED) {
      if (liveSpeed() > 3.0f || (gCfg.demoMode && gApp.stageTimer > 1.2f)) {
        gApp.dragPhase = DRAG_RUN;
        audioPlay(SFX_F1_GO);
      }
      gApp.stageTimer += dt;
    } else if (gApp.dragPhase == DRAG_RUN) {
      gApp.dragTime += dt;
      float spd = liveSpeed();
      gApp.dragDist += (spd / 3.6f) * dt;
      float gMag = sqrtf(gHw.latG * gHw.latG + gHw.longG * gHw.longG);
      if (gMag > gApp.dragPeakG) gApp.dragPeakG = gMag;
      if (gApp.split60 == 0 && spd >= 60.0f)  { gApp.split60 = gApp.dragTime; audioPlay(SFX_TAP); }
      if (gApp.split100 == 0 && spd >= 100.0f) {
        gApp.split100 = gApp.dragTime;
        if (gApp.split100 < gCfg.pb100) { gCfg.pb100 = gApp.split100; cfgSave(); }
        audioPlay(SFX_OK);
      }
      if (spd >= 120.0f) { gApp.dragPhase = DRAG_DONE; audioPlay(SFX_FINISH); }
    }
  }

  // G-Meter trail history (~15Hz)
  static uint32_t lastG = 0;
  if (now - lastG >= 65) {
    lastG = now;
    if (gApp.gHistN < 12) { gApp.gHistX[gApp.gHistN] = gHw.latG; gApp.gHistY[gApp.gHistN] = gHw.longG; gApp.gHistN++; }
    else {
      memmove(gApp.gHistX, gApp.gHistX + 1, sizeof(float) * 11);
      memmove(gApp.gHistY, gApp.gHistY + 1, sizeof(float) * 11);
      gApp.gHistX[11] = gHw.latG; gApp.gHistY[11] = gHw.longG;
    }
  }

  // International Morse SOS Audio + Visual Synchronization
  if (gApp.sosActive && (int32_t)(now - gApp.sosNextMs) >= 0) {
    static const uint16_t kDur[18] = {
      140,120, 140,120, 140,280,
      360,120, 360,120, 360,280,
      140,120, 140,120, 140,900
    };
    bool isOn = (gApp.sosStep % 2 == 0);
    if (isOn) audioPlay((gApp.sosStep >= 6 && gApp.sosStep <= 10) ? SFX_SOS_DASH : SFX_SOS_DOT);
    gApp.sosNextMs = now + kDur[gApp.sosStep % 18];
    gApp.sosStep = (gApp.sosStep + 1) % 18;
  }

  // Auto-sleep timeout (AMOLED burn-in protection)
  static const uint32_t kSleepMs[4] = {0, 30000, 120000, 300000};
  uint32_t lim = kSleepMs[gCfg.sleepTimeout % 4];
  if (lim > 0 && !gApp.screenOff && !gApp.sosActive && (now - gApp.lastActivityMs) > lim) {
    sleepScreen();
  }

  // Car Ignition-Off Auto-Sleep / Auto-Shutdown (AXP2101 VBUS drop detection)
  if (gCfg.appMode == 0 && gCfg.ignOffAction > 0 && gHw.pmuOk) {
    if (gApp.prevUsb && !gHw.usbPresent) gApp.usbLostAtMs = now;
    if (gHw.usbPresent) gApp.usbLostAtMs = 0;
    gApp.prevUsb = gHw.usbPresent;
    if (gApp.usbLostAtMs > 0 && (now - gApp.usbLostAtMs) > 15000) {
      gApp.usbLostAtMs = 0;
      if (gCfg.ignOffAction == 1) sleepScreen();
      else if (gCfg.ignOffAction == 2) hwPowerOff();
    }
  }
}

// ============================================================================
// ARDUINO SETUP & MAIN LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  cfgLoad();

  // 1. Power up AXP2101 BLDO1 (3.3V AMOLED rail) & TCA9554 GPS_RST BEFORE display init
  hwEarlyPowerInit();

  // 2. Initialize 466x466 CO5300 AMOLED & PSRAM Canvas at 80MHz QSPI
  gfx->begin(LCD_QSPI_HZ);
  gfx->setUTF8Print(true);
  sPanel->setBrightness(hwBrightnessValue());
  const Theme &bootT = activeTheme();
  gfx->fillScreen(bootT.bg);
  gfx->fillCircle(CX, CY - 34, 8, bootT.signal);
  drawText("ROUNDOBD", CX, CY + 6, u8g2_font_helvB24_tf, bootT.bone, 0);
  gfx->flush();

  // 3. Initialize CST9217 touch (reset() required after begin() to exit command mode)
  sTouch.setPins(TP_RESET, TP_INT);
  for (int i = 0; i < 3 && !gHw.touchOk; i++) {
    gHw.touchOk = sTouch.begin(Wire, I2C_ADDR_CST9217, IIC_SDA, IIC_SCL);
    if (!gHw.touchOk) delay(120);
  }
  if (gHw.touchOk) {
    sTouch.reset();
    sTouch.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
    applyDisplayRotation();
    pinMode(TP_INT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TP_INT), onTouchIsr, FALLING);
  }

  // 4. Initialize RTC, IMU, SD, ES8311 Audio, LC76G GNSS, and BLE OBD-II client
  hwInitPeripherals();
  bleObdBegin();

  gApp.screen = (gCfg.appMode == 1) ? SCR_HIKE_NAV : SCR_CLOCK;
  gApp.lastActivityMs = millis();
  audioPlay(SFX_OK);
  Serial.printf("[SYS] RoundOBD ready | PMU=%d TCA=%d TP=%d RTC=%d IMU=%d SD=%d(%luMB) AUD=%d\n",
                gHw.pmuOk, gHw.tcaOk, gHw.touchOk, gHw.rtcOk, gHw.imuOk,
                gHw.sdOk, (unsigned long)gHw.sdTotalMB, gHw.audioOk);
}

void loop() {
  static uint32_t lastMs = millis();
  static uint32_t lastDrawMs = 0;
  uint32_t now = millis();
  float dt = constrain((now - lastMs) / 1000.0f, 0.001f, 0.05f);
  lastMs = now;

  hwPoll(dt);
  pollTouch();
  pollButtons(now);
  stepRuntime(dt, now);

  // Render at ~30 FPS when screen is active
  if (!gApp.screenOff && (now - lastDrawMs >= 33)) {
    lastDrawMs = now;
    const Theme &t = activeTheme();
    gfx->fillScreen(t.bg);

    switch (gApp.screen) {
      case SCR_CLOCK:
        if (gCfg.appMode == 1) drawDialHikeClock(t);
        else drawDialCarClock(t);
        break;
      case SCR_DIGITAL:  drawDialDigital(t); break;
      case SCR_ANALOG:   drawDialAnalog(t);  break;
      case SCR_RPM:      drawDialRpm(t);     break;
      case SCR_DRAG:     drawDialDrag(t);    break;
      case SCR_CHRONO:   drawDialChrono(t);  break;
      case SCR_GMETER:   drawDialGMeter(t);  break;
      case SCR_OBD:      drawDialObd(t);     break;
      case SCR_HIKE_NAV: drawDialHikeNav(t); break;
      case SCR_HIKE_ALT: drawDialHikeAlt(t); break;
      case SCR_HIKE_SOS: drawDialHikeSos(t); break;
      case SCR_SETUP:    drawDialSetup(t);   break;
    }

    drawPageDots(t);

    // Physical BOOT hold ring in Hike mode (5s TrackBack / 10s SOS)
    if (gCfg.appMode == 1 && gApp.bootDown && (now - gApp.bootDownMs) > 300) {
      float sec = (now - gApp.bootDownMs) / 1000.0f;
      bool st2 = (sec >= 5.0f);
      float frac = st2 ? constrain((sec - 5.0f) / 5.0f, 0.0f, 1.0f) : constrain(sec / 5.0f, 0.0f, 1.0f);
      uint16_t rc = st2 ? t.danger : t.amber;
      drawThickArc(CX, CY, 224, -90.0f, -90.0f + frac * 360.0f, 5, rc);
      gfx->fillRoundRect(CX - 94, 24, 188, 34, 17, t.surface);
      gfx->drawRoundRect(CX - 94, 24, 188, 34, 17, rc);
      char hb[24];
      snprintf(hb, sizeof(hb), st2 ? "应急呼救 %.1fs" : "原路回家 %.1fs",
               st2 ? max(0.0f, 10.0f - sec) : max(0.0f, 5.0f - sec));
      drawText(hb, CX, 41, u8g2_font_wqy16_t_gb2312, t.bone, 0);
    }

    gfx->flush();
  } else {
    delay(5);
  }
}
