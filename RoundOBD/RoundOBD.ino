// RoundOBD — LVGL 8.4 Anti-Aliased Firmware (Physical 1.75" Ergonomic Benchmark)
// Target: Waveshare ESP32-S3-Touch-AMOLED-1.75-G (SKU 31264, 466x466 CO5300, 376 PPI)
// Build:  ./RoundOBD/flash.sh

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <esp_heap_caps.h>
#include <Arduino_GFX_Library.h>
#include <TouchDrvCSTXXX.hpp>
#include <lvgl.h>

#include "pin_config.h"
#include "hw_sys.h"
#include "ble_obd.h"
#include "ui_fonts.h"

// ============================================================================
// DISPLAY (CO5300 466x466 QSPI) & TOUCH (CST9217)
// ============================================================================
static Arduino_DataBus *sBus = new Arduino_ESP32QSPI(
  LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
static Arduino_CO5300 *sPanel = new Arduino_CO5300(
  sBus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);

static TouchDrvCST92xx sTouch;
static volatile bool sTouchIrq = false;
static void IRAM_ATTR onTouchIsr() { sTouchIrq = true; }

// LVGL display/input handles & PSRAM double draw buffers
static constexpr int LV_BUF_LINES = 120;
static lv_disp_draw_buf_t sDrawBuf;
static lv_color_t *sBuf1 = nullptr;
static lv_color_t *sBuf2 = nullptr;
static lv_disp_drv_t sDispDrv;
static lv_disp_t *sDisp = nullptr;
static lv_indev_drv_t sIndevDrv;

// ============================================================================
// THEME PALETTES (Dieter Rams x Leica — High-Contrast OLED)
// ============================================================================
struct LvPalette {
  const char *name;
  uint32_t bg;
  uint32_t card;
  uint32_t cardPressed;
  uint32_t border;
  uint32_t textPrimary;
  uint32_t textSub;
  uint32_t accent;
  uint32_t amber;
  uint32_t danger;
  uint32_t ok;
  uint32_t track;
};

static const LvPalette kSkins[3] = {
  // 0: Leica Signal Red
  { "徕卡红", 0x000000, 0x151515, 0x242424, 0x2A2A2A, 0xF5F3EE, 0x9C9890, 0xFF2424, 0xFFB800, 0xFF2424, 0x16E867, 0x1F1F1F },
  // 1: Braun Industrial Amber
  { "博朗橙", 0x000000, 0x151514, 0x242320, 0x2B2926, 0xF5F2EB, 0x9E998E, 0xFF7A00, 0xFF7A00, 0xFF2820, 0x16E867, 0x1F1E1C },
  // 2: Minimalist Monochrome
  { "极简白", 0x000000, 0x141414, 0x242424, 0x2A2A2A, 0xFFFFFF, 0x9A9A9A, 0xF5F3EE, 0xD8D8D8, 0xFF2424, 0x16E867, 0x1E1E1E },
};

#define curSkin() (kSkins[gCfg.carSkin % 3])

// ============================================================================
// RUNTIME STATE (Demo Telemetry + UI Handles)
// ============================================================================
struct AppState {
  bool screenOff = false;
  uint32_t lastActivityMs = 0;

  // Desk Demo simulator (auto rev & shift with NFS9 audio when OBD disconnected)
  bool demoEnabled = true;
  float demoPhase = 0.0f;
  float speedKmh = 0.0f;
  float rpm = 820.0f;
  float coolantC = 88.0f;
  int gear = 1;
  int prevGear = 1;

  // Physical BOOT button state
  bool bootDown = false;
  uint32_t bootDownMs = 0;
  int lastActiveTile = 0;
} gApp;

// UI object references
static lv_obj_t *sTileView = nullptr;
static lv_obj_t *sTileClock = nullptr;
static lv_obj_t *sTileGauge = nullptr;
static lv_obj_t *sTileSetup = nullptr;
static lv_obj_t *sPageDots[3] = { nullptr, nullptr, nullptr };

// Screen 1: Clock widgets
static lv_obj_t *sClkDot = nullptr;
static lv_obj_t *sClkHour = nullptr;
static lv_obj_t *sClkBar = nullptr;
static lv_obj_t *sClkMin = nullptr;
static lv_obj_t *sClkHorizBox = nullptr;
static lv_obj_t *sClkHorizH = nullptr;
static lv_obj_t *sClkHorizDot = nullptr;
static lv_obj_t *sClkHorizM = nullptr;
static lv_obj_t *sClkDate = nullptr;

// Screen 2: Gauge widgets
static lv_obj_t *sGaugeArc = nullptr;
static lv_obj_t *sGaugeRedArc = nullptr;
static lv_obj_t *sGaugeGearPill = nullptr;
static lv_obj_t *sGaugeGearLbl = nullptr;
static lv_obj_t *sGaugeSpeedLbl = nullptr;
static lv_obj_t *sGaugeUnitLbl = nullptr;
static lv_obj_t *sGaugeSubLbl = nullptr;
static lv_obj_t *sGaugeModeDot = nullptr;

// Screen 3: Setup big-card widgets
static lv_obj_t *sSetupList = nullptr;
static lv_obj_t *sSetupStatusLbl = nullptr;
static lv_obj_t *sValSkin = nullptr;
static lv_obj_t *sValBright = nullptr;
static lv_obj_t *sValRot = nullptr;
static lv_obj_t *sValSound = nullptr;
static lv_obj_t *sValDemo = nullptr;
static lv_obj_t *sSetupCards[9] = {};
static int sSetupCardCount = 0;
static lv_obj_t *sHwModal = nullptr;

// ============================================================================
// LVGL <-> CO5300 & CST9217 BRIDGE
// ============================================================================
// CO5300 QSPI AMOLED requires even start coordinates and odd end coordinates
static void lvRounderCb(lv_disp_drv_t *, lv_area_t *area) {
  area->x1 = area->x1 & ~1;
  area->y1 = area->y1 & ~1;
  area->x2 = area->x2 | 1;
  area->y2 = area->y2 | 1;
  if (area->x2 >= LCD_WIDTH)  area->x2 = LCD_WIDTH - 1;
  if (area->y2 >= LCD_HEIGHT) area->y2 = LCD_HEIGHT - 1;
}

static void lvFlushCb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p) {
  uint32_t w = (uint32_t)(area->x2 - area->x1 + 1);
  uint32_t h = (uint32_t)(area->y2 - area->y1 + 1);
  // LV_COLOR_16_SWAP=1 produces native Big-Endian RGB565 for zero-copy QSPI writeBytes
  sPanel->draw16bitBeRGBBitmap(area->x1, area->y1, (uint16_t *)&color_p->full, w, h);
  lv_disp_flush_ready(drv);
}

static void lvTouchReadCb(lv_indev_drv_t *, lv_indev_data_t *data) {
  static lv_coord_t lastX = LCD_WIDTH / 2;
  static lv_coord_t lastY = LCD_HEIGHT / 2;

  if (!gHw.touchOk) {
    data->state = LV_INDEV_STATE_REL;
    return;
  }

  // Only poll I2C when INT is asserted or finger was already pressed
  static bool wasPressed = false;
  bool pinActive = (digitalRead(TP_INT) == LOW);
  if (!sTouchIrq && !pinActive && !wasPressed) {
    data->state = LV_INDEV_STATE_REL;
    data->point.x = lastX;
    data->point.y = lastY;
    return;
  }
  sTouchIrq = false;

  int16_t tx[2], ty[2];
  uint8_t n = 0;
  if (i2cLock(12)) {
    Wire.beginTransmission(I2C_ADDR_CST9217);
    if (Wire.endTransmission() == 0) {
      n = sTouch.getPoint(tx, ty, 1);
    }
    i2cUnlock();
  }

  if (n > 0) {
    lastX = constrain(tx[0], 0, LCD_WIDTH - 1);
    lastY = constrain(ty[0], 0, LCD_HEIGHT - 1);
    data->point.x = lastX;
    data->point.y = lastY;
    data->state = LV_INDEV_STATE_PR;
    wasPressed = true;
    gApp.lastActivityMs = millis();
  } else {
    data->point.x = lastX;
    data->point.y = lastY;
    data->state = LV_INDEV_STATE_REL;
    wasPressed = false;
  }
}

static void applyRotation() {
  if (!sDisp) return;
  static const lv_disp_rot_t kRots[4] = {
    LV_DISP_ROT_NONE, LV_DISP_ROT_90, LV_DISP_ROT_180, LV_DISP_ROT_270
  };
  lv_disp_set_rotation(sDisp, kRots[gCfg.rotation & 3]);
}

static void wakeScreen() {
  gApp.lastActivityMs = millis();
  if (gApp.screenOff) {
    gApp.screenOff = false;
    sPanel->displayOn();
    sPanel->setBrightness(hwBrightnessValue());
    lv_obj_invalidate(lv_scr_act());
  }
}

static void sleepScreen() {
  if (!gApp.screenOff) {
    gApp.screenOff = true;
    sPanel->setBrightness(0);
    sPanel->displayOff();
  }
}

// ============================================================================
// UI STYLING & THEME SYNC
// ============================================================================
static void updatePageDots(int activeIdx) {
  const LvPalette &p = curSkin();
  for (int i = 0; i < 3; i++) {
    if (!sPageDots[i]) continue;
    bool act = (i == activeIdx);
    lv_obj_set_size(sPageDots[i], act ? 22 : 8, 8);
    lv_obj_set_style_bg_color(sPageDots[i], lv_color_hex(act ? p.accent : 0x3A3A3A), 0);
  }
}

static void syncClockStyleVisibility() {
  bool stacked = ((gCfg.carClockFace % 2) == 0);
  if (stacked) {
    lv_obj_clear_flag(sClkHour, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(sClkBar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(sClkMin, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(sClkHorizBox, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(sClkHour, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(sClkBar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(sClkMin, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(sClkHorizBox, LV_OBJ_FLAG_HIDDEN);
  }
}

static void applyTheme() {
  const LvPalette &p = curSkin();
  lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(p.bg), 0);
  if (sTileView) lv_obj_set_style_bg_color(sTileView, lv_color_hex(p.bg), 0);

  // Clock
  if (sClkDot)      lv_obj_set_style_bg_color(sClkDot, lv_color_hex(p.accent), 0);
  if (sClkHour)     lv_obj_set_style_text_color(sClkHour, lv_color_hex(p.textPrimary), 0);
  if (sClkBar)      lv_obj_set_style_bg_color(sClkBar, lv_color_hex(p.accent), 0);
  if (sClkMin)      lv_obj_set_style_text_color(sClkMin, lv_color_hex(p.textPrimary), 0);
  if (sClkHorizH)   lv_obj_set_style_text_color(sClkHorizH, lv_color_hex(p.textPrimary), 0);
  if (sClkHorizDot) lv_obj_set_style_bg_color(sClkHorizDot, lv_color_hex(p.accent), 0);
  if (sClkHorizM)   lv_obj_set_style_text_color(sClkHorizM, lv_color_hex(p.textSub), 0);
  if (sClkDate)     lv_obj_set_style_text_color(sClkDate, lv_color_hex(p.textSub), 0);

  // Gauge
  if (sGaugeArc) {
    lv_obj_set_style_arc_color(sGaugeArc, lv_color_hex(p.track), LV_PART_MAIN);
    lv_obj_set_style_arc_color(sGaugeArc, lv_color_hex(p.textPrimary), LV_PART_INDICATOR);
  }
  if (sGaugeRedArc) {
    lv_obj_set_style_arc_color(sGaugeRedArc, lv_color_hex(0x4A1010), LV_PART_MAIN);
  }
  if (sGaugeGearPill) {
    lv_obj_set_style_bg_color(sGaugeGearPill, lv_color_hex(p.card), 0);
    lv_obj_set_style_border_color(sGaugeGearPill, lv_color_hex(p.accent), 0);
  }
  if (sGaugeGearLbl)  lv_obj_set_style_text_color(sGaugeGearLbl, lv_color_hex(p.textPrimary), 0);
  if (sGaugeSpeedLbl) lv_obj_set_style_text_color(sGaugeSpeedLbl, lv_color_hex(p.textPrimary), 0);
  if (sGaugeUnitLbl)  lv_obj_set_style_text_color(sGaugeUnitLbl, lv_color_hex(p.textSub), 0);
  if (sGaugeSubLbl)   lv_obj_set_style_text_color(sGaugeSubLbl, lv_color_hex(p.textSub), 0);

  // Setup cards
  for (int i = 0; i < sSetupCardCount; i++) {
    if (!sSetupCards[i]) continue;
    lv_obj_set_style_bg_color(sSetupCards[i], lv_color_hex(p.card), LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(sSetupCards[i], lv_color_hex(p.cardPressed), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(sSetupCards[i], lv_color_hex(p.border), LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(sSetupCards[i], lv_color_hex(p.accent), LV_STATE_PRESSED);
  }
  if (sValSkin) lv_obj_set_style_text_color(sValSkin, lv_color_hex(p.accent), 0);

  updatePageDots(gApp.lastActiveTile);
}

static void refreshSetupLabels() {
  static const char *kBrightLbl[4] = { "100%", "80%", "55%", "30%" };
  static const char *kRotLbl[4]    = { "0°", "90°", "180°", "270°" };
  if (sValSkin)   lv_label_set_text(sValSkin, curSkin().name);
  if (sValBright) lv_label_set_text(sValBright, kBrightLbl[gCfg.brightIdx % 4]);
  if (sValRot)    lv_label_set_text(sValRot, kRotLbl[gCfg.rotation & 3]);
  if (sValSound)  lv_label_set_text(sValSound, gCfg.volume > 0 ? "开启" : "静音");
  if (sValDemo)   lv_label_set_text(sValDemo, gApp.demoEnabled ? "运行中" : "已暂停");
}

// ============================================================================
// HARDWARE SELF-TEST FULL-SCREEN BIG-CARD MODAL
// ============================================================================
static void onCloseHwModal(lv_event_t *) {
  audioPlay(SFX_TAP);
  if (sHwModal) {
    lv_obj_del(sHwModal);
    sHwModal = nullptr;
  }
}

static void openHwSelfTestModal() {
  if (sHwModal) return;
  const LvPalette &p = curSkin();

  sHwModal = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(sHwModal);
  lv_obj_set_size(sHwModal, LCD_WIDTH, LCD_HEIGHT);
  lv_obj_set_style_bg_color(sHwModal, lv_color_hex(p.bg), 0);
  lv_obj_set_style_bg_opa(sHwModal, LV_OPA_COVER, 0);
  lv_obj_set_flex_flow(sHwModal, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(sHwModal, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(sHwModal, 64, 0);
  lv_obj_set_style_pad_bottom(sHwModal, 82, 0);
  lv_obj_set_style_pad_row(sHwModal, 14, 0);
  lv_obj_set_scrollbar_mode(sHwModal, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_flag(sHwModal, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *title = lv_label_create(sHwModal);
  lv_label_set_text(title, "硬件自检");
  lv_obj_set_style_text_font(title, &font_ui_28, 0);
  lv_obj_set_style_text_color(title, lv_color_hex(p.textPrimary), 0);

  struct HwItem { const char *name; const char *val; bool ok; };
  char sdVal[24], gpsVal[24], pmuVal[24];
  if (gHw.sdOk) snprintf(sdVal, sizeof(sdVal), "%luGB", (unsigned long)((gHw.sdTotalMB + 512) / 1024));
  else snprintf(sdVal, sizeof(sdVal), "未插卡");
  snprintf(gpsVal, sizeof(gpsVal), gHw.gpsOk ? "%d星" : "异常", gHw.gpsSats);
  snprintf(pmuVal, sizeof(pmuVal), gHw.pmuOk ? (gHw.usbPresent ? "USB" : "电池") : "异常");

  HwItem items[8] = {
    { "电源管理", pmuVal, gHw.pmuOk },
    { "电容触控", gHw.touchOk ? "正常" : "异常", gHw.touchOk },
    { "时钟芯片", gHw.rtcOk ? "正常" : "异常", gHw.rtcOk },
    { "六轴陀螺仪", gHw.imuOk ? "正常" : "异常", gHw.imuOk },
    { "存储卡",   sdVal, gHw.sdOk },
    { "音频功放", gHw.audioOk ? "正常" : "异常", gHw.audioOk },
    { "卫星定位", gpsVal, gHw.gpsOk },
    { "IO 扩展",  gHw.tcaOk ? "正常" : "异常", gHw.tcaOk },
  };

  for (int i = 0; i < 8; i++) {
    lv_obj_t *row = lv_obj_create(sHwModal);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 356, 78);
    lv_obj_set_style_radius(row, 26, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(p.card), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(p.border), 0);
    lv_obj_set_style_pad_hor(row, 26, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, items[i].name);
    lv_obj_set_style_text_font(l, &font_ui_28, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(p.textPrimary), 0);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *r = lv_label_create(row);
    lv_label_set_text(r, items[i].val);
    lv_obj_set_style_text_font(r, &font_ui_28, 0);
    lv_obj_set_style_text_color(r, lv_color_hex(items[i].ok ? p.ok : p.danger), 0);
    lv_obj_align(r, LV_ALIGN_RIGHT_MID, 0, 0);
  }

  // Big circular-safe close button (84px tall)
  lv_obj_t *btn = lv_btn_create(sHwModal);
  lv_obj_set_size(btn, 240, 84);
  lv_obj_set_style_radius(btn, 42, 0);
  lv_obj_set_style_bg_color(btn, lv_color_hex(p.accent), 0);
  lv_obj_set_style_shadow_width(btn, 0, 0);
  lv_obj_add_event_cb(btn, onCloseHwModal, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *bl = lv_label_create(btn);
  lv_label_set_text(bl, "返回");
  lv_obj_set_style_text_font(bl, &font_ui_28, 0);
  lv_obj_set_style_text_color(bl, lv_color_hex(0x000000), 0);
  lv_obj_center(bl);
}

// ============================================================================
// INTERACTION CALLBACKS
// ============================================================================
static void onTileChanged(lv_event_t *) {
  lv_obj_t *act = lv_tileview_get_tile_act(sTileView);
  int idx = (act == sTileClock) ? 0 : (act == sTileGauge ? 1 : 2);
  if (idx != gApp.lastActiveTile) {
    gApp.lastActiveTile = idx;
    updatePageDots(idx);
    audioPlay(SFX_TAP);
  }
}

static void onClockTap(lv_event_t *) {
  gCfg.carClockFace = (gCfg.carClockFace + 1) % 2;
  cfgSave();
  syncClockStyleVisibility();
  audioPlay(SFX_TAP);
}

static void onGaugeTap(lv_event_t *) {
  gApp.demoEnabled = !gApp.demoEnabled;
  refreshSetupLabels();
  audioPlay(gApp.demoEnabled ? SFX_OK : SFX_TAP);
}

static void onSetupAction(lv_event_t *e) {
  intptr_t id = (intptr_t)lv_event_get_user_data(e);
  switch (id) {
    case 0: // Skin
      gCfg.carSkin = (gCfg.carSkin + 1) % 3;
      cfgSave();
      applyTheme();
      refreshSetupLabels();
      audioPlay(SFX_TAP);
      break;
    case 1: // Brightness
      gCfg.brightIdx = (gCfg.brightIdx + 1) % 4;
      cfgSave();
      sPanel->setBrightness(hwBrightnessValue());
      refreshSetupLabels();
      audioPlay(SFX_TAP);
      break;
    case 2: // Rotation
      gCfg.rotation = (gCfg.rotation + 1) % 4;
      cfgSave();
      applyRotation();
      refreshSetupLabels();
      audioPlay(SFX_TAP);
      break;
    case 3: // Sound
      gCfg.volume = (gCfg.volume > 0) ? 0 : 2;
      cfgSave();
      audioApplyVolume();
      refreshSetupLabels();
      if (gCfg.volume > 0) audioPlay(SFX_SHIFT_UP);
      break;
    case 4: // Desk Demo
      gApp.demoEnabled = !gApp.demoEnabled;
      refreshSetupLabels();
      audioPlay(gApp.demoEnabled ? SFX_OK : SFX_TAP);
      break;
    case 5: // Hardware Self-Test
      audioPlay(SFX_TAP);
      openHwSelfTestModal();
      break;
    case 6: // Reboot
      audioPlay(SFX_TAP);
      delay(120);
      ESP.restart();
      break;
    case 7: // Power Off
      audioPlay(SFX_TAP);
      delay(150);
      hwPowerOff();
      break;
  }
}

// Helper: create an 88px tall thumb-friendly watch card inside setup list
static lv_obj_t *addSetupCard(const char *title, const char *valText, intptr_t actionId, lv_obj_t **outValLbl) {
  const LvPalette &p = curSkin();
  lv_obj_t *btn = lv_btn_create(sSetupList);
  lv_obj_remove_style_all(btn);
  lv_obj_set_size(btn, 366, 88);
  lv_obj_set_style_radius(btn, 28, 0);
  lv_obj_set_style_bg_color(btn, lv_color_hex(p.card), LV_STATE_DEFAULT);
  lv_obj_set_style_bg_color(btn, lv_color_hex(p.cardPressed), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(btn, 1, 0);
  lv_obj_set_style_border_color(btn, lv_color_hex(p.border), LV_STATE_DEFAULT);
  lv_obj_set_style_border_color(btn, lv_color_hex(p.accent), LV_STATE_PRESSED);
  lv_obj_set_style_pad_hor(btn, 28, 0);
  lv_obj_add_event_cb(btn, onSetupAction, LV_EVENT_CLICKED, (void *)actionId);

  lv_obj_t *lbl = lv_label_create(btn);
  lv_label_set_text(lbl, title);
  lv_obj_set_style_text_font(lbl, &font_ui_28, 0);
  lv_obj_set_style_text_color(lbl, lv_color_hex(p.textPrimary), 0);
  lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);

  lv_obj_t *val = lv_label_create(btn);
  lv_label_set_text(val, valText);
  lv_obj_set_style_text_font(val, &font_ui_28, 0);
  lv_obj_set_style_text_color(val, lv_color_hex(p.textSub), 0);
  lv_obj_align(val, LV_ALIGN_RIGHT_MID, 0, 0);

  if (outValLbl) *outValLbl = val;
  if (sSetupCardCount < 9) sSetupCards[sSetupCardCount++] = btn;
  return btn;
}

// ============================================================================
// BUILD 3 PHYSICAL-GRADE 1.75" BENCHMARK SCREENS
// ============================================================================
static void buildBenchmarkUi() {
  const LvPalette &p = curSkin();
  lv_obj_t *scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, lv_color_hex(p.bg), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  // Horizontal swipe tileview across 3 benchmark screens
  sTileView = lv_tileview_create(scr);
  lv_obj_set_size(sTileView, LCD_WIDTH, LCD_HEIGHT);
  lv_obj_set_style_bg_color(sTileView, lv_color_hex(p.bg), 0);
  lv_obj_set_style_bg_opa(sTileView, LV_OPA_COVER, 0);
  lv_obj_set_scrollbar_mode(sTileView, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_event_cb(sTileView, onTileChanged, LV_EVENT_VALUE_CHANGED, nullptr);

  sTileClock = lv_tileview_add_tile(sTileView, 0, 0, LV_DIR_RIGHT);
  sTileGauge = lv_tileview_add_tile(sTileView, 1, 0, (lv_dir_t)(LV_DIR_LEFT | LV_DIR_RIGHT));
  sTileSetup = lv_tileview_add_tile(sTileView, 2, 0, LV_DIR_LEFT);

  // --------------------------------------------------------------------------
  // TILE 0: CAR CLOCK (Dieter Rams x Leica — 144px AA Tabular DIN Bold)
  // --------------------------------------------------------------------------
  lv_obj_clear_flag(sTileClock, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(sTileClock, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(sTileClock, onClockTap, LV_EVENT_SHORT_CLICKED, nullptr);

  // Iconic Leica signal dot at top center
  sClkDot = lv_obj_create(sTileClock);
  lv_obj_remove_style_all(sClkDot);
  lv_obj_set_size(sClkDot, 14, 14);
  lv_obj_set_style_radius(sClkDot, 7, 0);
  lv_obj_set_style_bg_opa(sClkDot, LV_OPA_COVER, 0);
  lv_obj_align(sClkDot, LV_ALIGN_TOP_MID, 0, 42);

  // Style A: Giant stacked 144px hours / Leica red rule / 144px minutes
  sClkHour = lv_label_create(sTileClock);
  lv_label_set_text(sClkHour, "10");
  lv_obj_set_style_text_font(sClkHour, &font_din_144, 0);
  lv_obj_align(sClkHour, LV_ALIGN_CENTER, 0, -74);

  sClkBar = lv_obj_create(sTileClock);
  lv_obj_remove_style_all(sClkBar);
  lv_obj_set_size(sClkBar, 58, 5);
  lv_obj_set_style_radius(sClkBar, 3, 0);
  lv_obj_set_style_bg_opa(sClkBar, LV_OPA_COVER, 0);
  lv_obj_align(sClkBar, LV_ALIGN_CENTER, 0, -4);

  sClkMin = lv_label_create(sTileClock);
  lv_label_set_text(sClkMin, "08");
  lv_obj_set_style_text_font(sClkMin, &font_din_144, 0);
  lv_obj_align(sClkMin, LV_ALIGN_CENTER, 0, 68);

  // Style B: Swiss horizontal (Massimo Vignelli bold/stone contrast)
  sClkHorizBox = lv_obj_create(sTileClock);
  lv_obj_remove_style_all(sClkHorizBox);
  lv_obj_set_size(sClkHorizBox, 380, 120);
  lv_obj_set_flex_flow(sClkHorizBox, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(sClkHorizBox, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(sClkHorizBox, 18, 0);
  lv_obj_align(sClkHorizBox, LV_ALIGN_CENTER, 0, -6);
  lv_obj_add_flag(sClkHorizBox, LV_OBJ_FLAG_EVENT_BUBBLE);

  sClkHorizH = lv_label_create(sClkHorizBox);
  lv_label_set_text(sClkHorizH, "10");
  lv_obj_set_style_text_font(sClkHorizH, &font_din_144, 0);

  sClkHorizDot = lv_obj_create(sClkHorizBox);
  lv_obj_remove_style_all(sClkHorizDot);
  lv_obj_set_size(sClkHorizDot, 14, 14);
  lv_obj_set_style_radius(sClkHorizDot, 3, 0);
  lv_obj_set_style_bg_opa(sClkHorizDot, LV_OPA_COVER, 0);

  sClkHorizM = lv_label_create(sClkHorizBox);
  lv_label_set_text(sClkHorizM, "08");
  lv_obj_set_style_text_font(sClkHorizM, &font_din_144, 0);

  // Crisp 28px date at bottom (2.7mm physical height)
  sClkDate = lv_label_create(sTileClock);
  lv_label_set_text(sClkDate, "12月20日 周日");
  lv_obj_set_style_text_font(sClkDate, &font_ui_28, 0);
  lv_obj_align(sClkDate, LV_ALIGN_BOTTOM_MID, 0, -56);

  syncClockStyleVisibility();

  // --------------------------------------------------------------------------
  // TILE 1: CAR GAUGE (26px AA Perimeter RPM Arc + 144px Speed + Bold Gear)
  // --------------------------------------------------------------------------
  lv_obj_clear_flag(sTileGauge, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(sTileGauge, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(sTileGauge, onGaugeTap, LV_EVENT_SHORT_CLICKED, nullptr);

  // Redline warning arc zone (top-right 5800..7000 RPM = 224..270 deg in 135 deg rotated frame)
  sGaugeRedArc = lv_arc_create(sTileGauge);
  lv_obj_set_size(sGaugeRedArc, 444, 444);
  lv_obj_center(sGaugeRedArc);
  lv_arc_set_rotation(sGaugeRedArc, 135);
  lv_arc_set_bg_angles(sGaugeRedArc, 224, 270);
  lv_arc_set_value(sGaugeRedArc, 0);
  lv_obj_remove_style(sGaugeRedArc, nullptr, LV_PART_KNOB);
  lv_obj_clear_flag(sGaugeRedArc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(sGaugeRedArc, 26, LV_PART_MAIN);
  lv_obj_set_style_arc_width(sGaugeRedArc, 0, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(sGaugeRedArc, true, LV_PART_MAIN);

  // Primary smooth anti-aliased RPM arc (270 deg sweep, 26px thick)
  sGaugeArc = lv_arc_create(sTileGauge);
  lv_obj_set_size(sGaugeArc, 444, 444);
  lv_obj_center(sGaugeArc);
  lv_arc_set_rotation(sGaugeArc, 135);
  lv_arc_set_bg_angles(sGaugeArc, 0, 270);
  lv_arc_set_range(sGaugeArc, 0, 7000);
  lv_arc_set_value(sGaugeArc, 1800);
  lv_obj_remove_style(sGaugeArc, nullptr, LV_PART_KNOB);
  lv_obj_clear_flag(sGaugeArc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(sGaugeArc, 26, LV_PART_MAIN);
  lv_obj_set_style_arc_width(sGaugeArc, 26, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(sGaugeArc, true, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(sGaugeArc, true, LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(sGaugeArc, LV_OPA_70, LV_PART_MAIN);

  // Top bold Gear Pill (104x56 px)
  sGaugeGearPill = lv_obj_create(sTileGauge);
  lv_obj_remove_style_all(sGaugeGearPill);
  lv_obj_set_size(sGaugeGearPill, 108, 56);
  lv_obj_set_style_radius(sGaugeGearPill, 28, 0);
  lv_obj_set_style_bg_opa(sGaugeGearPill, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(sGaugeGearPill, 2, 0);
  lv_obj_align(sGaugeGearPill, LV_ALIGN_TOP_MID, 0, 72);
  lv_obj_add_flag(sGaugeGearPill, LV_OBJ_FLAG_EVENT_BUBBLE);

  sGaugeGearLbl = lv_label_create(sGaugeGearPill);
  lv_label_set_text(sGaugeGearLbl, "G1");
  lv_obj_set_style_text_font(sGaugeGearLbl, &font_ui_28, 0);
  lv_obj_center(sGaugeGearLbl);

  // Hero 144px tabular speed centered in the dial
  sGaugeSpeedLbl = lv_label_create(sTileGauge);
  lv_label_set_text(sGaugeSpeedLbl, "0");
  lv_obj_set_style_text_font(sGaugeSpeedLbl, &font_din_144, 0);
  lv_obj_align(sGaugeSpeedLbl, LV_ALIGN_CENTER, 0, -4);

  // Unit right below speed (22px minimum floor)
  sGaugeUnitLbl = lv_label_create(sTileGauge);
  lv_label_set_text(sGaugeUnitLbl, "km/h");
  lv_obj_set_style_text_font(sGaugeUnitLbl, &font_ui_22, 0);
  lv_obj_align(sGaugeUnitLbl, LV_ALIGN_CENTER, 0, 68);

  // Bottom clean telemetry row (RPM + Coolant)
  sGaugeSubLbl = lv_label_create(sTileGauge);
  lv_label_set_text(sGaugeSubLbl, "820 RPM · 88°C");
  lv_obj_set_style_text_font(sGaugeSubLbl, &font_ui_28, 0);
  lv_obj_align(sGaugeSubLbl, LV_ALIGN_BOTTOM_MID, 0, -76);

  // Tiny status dot (green = OBD live, amber = Desk Demo, gray = paused)
  sGaugeModeDot = lv_obj_create(sTileGauge);
  lv_obj_remove_style_all(sGaugeModeDot);
  lv_obj_set_size(sGaugeModeDot, 10, 10);
  lv_obj_set_style_radius(sGaugeModeDot, 5, 0);
  lv_obj_set_style_bg_color(sGaugeModeDot, lv_color_hex(p.amber), 0);
  lv_obj_set_style_bg_opa(sGaugeModeDot, LV_OPA_COVER, 0);
  lv_obj_align(sGaugeModeDot, LV_ALIGN_BOTTOM_MID, 0, -46);

  // --------------------------------------------------------------------------
  // TILE 2: WATCH-GRADE BIG-CARD SETUP (88px tall pills + inertial scroll)
  // --------------------------------------------------------------------------
  lv_obj_clear_flag(sTileSetup, LV_OBJ_FLAG_SCROLLABLE);

  sSetupList = lv_obj_create(sTileSetup);
  lv_obj_remove_style_all(sSetupList);
  lv_obj_set_size(sSetupList, LCD_WIDTH, LCD_HEIGHT);
  lv_obj_set_flex_flow(sSetupList, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(sSetupList, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(sSetupList, 66, 0);
  lv_obj_set_style_pad_bottom(sSetupList, 88, 0);
  lv_obj_set_style_pad_row(sSetupList, 14, 0);
  lv_obj_set_scrollbar_mode(sSetupList, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_flag(sSetupList, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(sSetupList, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
  lv_obj_set_scroll_dir(sSetupList, LV_DIR_VER);

  lv_obj_t *setupTitle = lv_label_create(sSetupList);
  lv_label_set_text(setupTitle, "系统设置");
  lv_obj_set_style_text_font(setupTitle, &font_ui_28, 0);
  lv_obj_set_style_text_color(setupTitle, lv_color_hex(p.textPrimary), 0);

  // Compact live status pill (64px tall, 22px crisp text)
  lv_obj_t *statCard = lv_obj_create(sSetupList);
  lv_obj_remove_style_all(statCard);
  lv_obj_set_size(statCard, 352, 64);
  lv_obj_set_style_radius(statCard, 22, 0);
  lv_obj_set_style_bg_color(statCard, lv_color_hex(0x111111), 0);
  lv_obj_set_style_bg_opa(statCard, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(statCard, 1, 0);
  lv_obj_set_style_border_color(statCard, lv_color_hex(p.border), 0);
  lv_obj_clear_flag(statCard, LV_OBJ_FLAG_SCROLLABLE);

  sSetupStatusLbl = lv_label_create(statCard);
  lv_label_set_text(sSetupStatusLbl, "USB · SD 29G · GPS 0星");
  lv_obj_set_style_text_font(sSetupStatusLbl, &font_ui_22, 0);
  lv_obj_set_style_text_color(sSetupStatusLbl, lv_color_hex(p.textSub), 0);
  lv_obj_center(sSetupStatusLbl);

  // 88px tall thumb-friendly setting cards
  addSetupCard("配色皮肤", curSkin().name, 0, &sValSkin);
  addSetupCard("屏幕亮度", "100%", 1, &sValBright);
  addSetupCard("屏幕旋转", "0°", 2, &sValRot);
  addSetupCard("换挡音效", "开启", 3, &sValSound);
  addSetupCard("模拟试驾", "运行中", 4, &sValDemo);
  addSetupCard("硬件自检", "8项 ›", 5, nullptr);
  addSetupCard("重启设备", "›", 6, nullptr);
  addSetupCard("安全关机", "›", 7, nullptr);

  // --------------------------------------------------------------------------
  // GLOBAL SUBTLE BOTTOM PAGE PILL INDICATOR
  // --------------------------------------------------------------------------
  lv_obj_t *dotRow = lv_obj_create(scr);
  lv_obj_remove_style_all(dotRow);
  lv_obj_set_size(dotRow, 76, 12);
  lv_obj_set_flex_flow(dotRow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(dotRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(dotRow, 8, 0);
  lv_obj_align(dotRow, LV_ALIGN_BOTTOM_MID, 0, -20);
  lv_obj_clear_flag(dotRow, LV_OBJ_FLAG_CLICKABLE);

  for (int i = 0; i < 3; i++) {
    sPageDots[i] = lv_obj_create(dotRow);
    lv_obj_remove_style_all(sPageDots[i]);
    lv_obj_set_size(sPageDots[i], 8, 8);
    lv_obj_set_style_radius(sPageDots[i], 4, 0);
    lv_obj_set_style_bg_opa(sPageDots[i], LV_OPA_COVER, 0);
    lv_obj_clear_flag(sPageDots[i], LV_OBJ_FLAG_CLICKABLE);
  }

  // Start directly on Tile 1 (Car Gauge) or Tile 0 (Clock) — start on Clock (Tile 0)
  lv_obj_set_tile(sTileView, sTileClock, LV_ANIM_OFF);
  applyTheme();
  refreshSetupLabels();
}

// ============================================================================
// TELEMETRY SIMULATION & UI DATA REFRESH (30Hz)
// ============================================================================
static void stepTelemetry(float dt) {
  if (gObd.connected) {
    gApp.speedKmh += (gObd.speedKmh - gApp.speedKmh) * min(1.0f, dt * 10.0f);
    gApp.rpm      += (gObd.rpm - gApp.rpm) * min(1.0f, dt * 12.0f);
    gApp.coolantC  = (float)gObd.coolantC;
    gApp.gear      = gObd.gear;
    return;
  }

  if (!gApp.demoEnabled) {
    gApp.speedKmh += (0.0f - gApp.speedKmh) * min(1.0f, dt * 5.0f);
    gApp.rpm      += (780.0f - gApp.rpm) * min(1.0f, dt * 6.0f);
    gApp.gear = 1;
    return;
  }

  // Smooth lively driving demo cycle (0 -> 148 km/h across gears 1..5 -> brake downshift)
  gApp.demoPhase += dt;
  if (gApp.demoPhase > 16.0f) gApp.demoPhase -= 16.0f;
  float ph = gApp.demoPhase;

  float targetSpeed = 0.0f;
  if (ph < 10.5f) {
    targetSpeed = (ph / 10.5f) * 148.0f;
  } else if (ph < 14.2f) {
    targetSpeed = 148.0f * (1.0f - (ph - 10.5f) / 3.7f);
  } else {
    targetSpeed = 0.0f;
  }
  gApp.speedKmh += (targetSpeed - gApp.speedKmh) * min(1.0f, dt * 6.0f);

  // Derive realistic gear & RPM curve
  static const float kGearRatios[6] = { 0.0f, 155.0f, 96.0f, 67.0f, 50.0f, 38.0f };
  int ng = 1;
  if (gApp.speedKmh > 118.0f) ng = 5;
  else if (gApp.speedKmh > 86.0f) ng = 4;
  else if (gApp.speedKmh > 56.0f) ng = 3;
  else if (gApp.speedKmh > 28.0f) ng = 2;
  else ng = 1;

  if (ng != gApp.prevGear) {
    if (ng > gApp.prevGear) audioPlay(SFX_SHIFT_UP);
    else audioPlay(SFX_SHIFT_DOWN);
    gApp.prevGear = ng;
  }
  gApp.gear = ng;

  float targetRpm = 800.0f + gApp.speedKmh * kGearRatios[ng];
  targetRpm = constrain(targetRpm, 780.0f, 6850.0f);
  gApp.rpm += (targetRpm - gApp.rpm) * min(1.0f, dt * 11.0f);
  gApp.coolantC = 90.0f;
}

static void updateUiWidgets(uint32_t now) {
  static uint32_t lastFastMs = 0;
  static uint32_t lastSlowMs = 0;
  const LvPalette &p = curSkin();

  // Fast 30Hz gauge updates (only mutate LVGL labels when text changes)
  if (now - lastFastMs >= 33) {
    lastFastMs = now;
    int rpmInt = (int)roundf(gApp.rpm);
    int spdInt = (int)roundf(gApp.speedKmh);

    static int prevArcRpm = -1;
    if (abs(rpmInt - prevArcRpm) >= 15) {
      prevArcRpm = rpmInt;
      lv_arc_set_value(sGaugeArc, constrain(rpmInt, 0, 7000));
      uint32_t arcCol = (rpmInt >= 5800) ? p.danger : ((rpmInt >= 4500) ? p.amber : p.textPrimary);
      lv_obj_set_style_arc_color(sGaugeArc, lv_color_hex(arcCol), LV_PART_INDICATOR);
    }

    static int prevSpd = -1;
    if (spdInt != prevSpd) {
      prevSpd = spdInt;
      char sb[8];
      snprintf(sb, sizeof(sb), "%d", spdInt);
      lv_label_set_text(sGaugeSpeedLbl, sb);
    }

    static int prevGearDisp = -1;
    if (gApp.gear != prevGearDisp) {
      prevGearDisp = gApp.gear;
      char gb[8];
      snprintf(gb, sizeof(gb), "G%d", gApp.gear);
      lv_label_set_text(sGaugeGearLbl, gb);
    }

    static int prevSubRpm = -1;
    int dispRpm = (rpmInt / 10) * 10;
    if (dispRpm != prevSubRpm) {
      prevSubRpm = dispRpm;
      char sub[28];
      snprintf(sub, sizeof(sub), "%d RPM · %d°C", dispRpm, (int)roundf(gApp.coolantC));
      lv_label_set_text(sGaugeSubLbl, sub);
    }

    uint32_t dotCol = gObd.connected ? p.ok : (gApp.demoEnabled ? p.amber : 0x444444);
    lv_obj_set_style_bg_color(sGaugeModeDot, lv_color_hex(dotCol), 0);
  }

  // Slow 2Hz clock & status bar updates
  if (now - lastSlowMs >= 500) {
    lastSlowMs = now;
    int yr = 2026, mon = 12, day = 20, wday = 0, hour = 10, minute = 8, second = 0;
    hwGetLocalTime(yr, mon, day, wday, hour, minute, second);

    char hh[4], mm[4], dtStr[28];
    snprintf(hh, sizeof(hh), "%02d", hour);
    snprintf(mm, sizeof(mm), "%02d", minute);
    lv_label_set_text(sClkHour, hh);
    lv_label_set_text(sClkMin, mm);
    lv_label_set_text(sClkHorizH, hh);
    lv_label_set_text(sClkHorizM, mm);

    // Subtle 1Hz Leica red pulse on divider bar & horizontal dot
    lv_opa_t pulse = ((second & 1) == 0) ? LV_OPA_COVER : LV_OPA_40;
    lv_obj_set_style_bg_opa(sClkBar, pulse, 0);
    lv_obj_set_style_bg_opa(sClkHorizDot, pulse, 0);

    static const char *kWdayZh[7] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };
    snprintf(dtStr, sizeof(dtStr), "%d月%d日 %s", mon, day, kWdayZh[wday % 7]);
    lv_label_set_text(sClkDate, dtStr);

    // Update setup status card
    char st[48];
    const char *pwr = gHw.usbPresent ? "USB供电" : "电池";
    if (gHw.sdOk) {
      snprintf(st, sizeof(st), "%s · SD %luG · GPS %d星",
               pwr, (unsigned long)((gHw.sdTotalMB + 512) / 1024), gHw.gpsSats);
    } else {
      snprintf(st, sizeof(st), "%s · 无SD · GPS %d星", pwr, gHw.gpsSats);
    }
    lv_label_set_text(sSetupStatusLbl, st);
  }
}

// ============================================================================
// PHYSICAL BUTTONS (PWR = Sleep/Wake, BOOT = Cycle Tile)
// ============================================================================
static void pollButtons(uint32_t now) {
  if (hwPwrShortPressed()) {
    if (gApp.screenOff) wakeScreen();
    else sleepScreen();
    return;
  }

  bool down = (digitalRead(BOOT_BTN_PIN) == LOW);
  if (down && !gApp.bootDown) {
    gApp.bootDown = true;
    gApp.bootDownMs = now;
  } else if (!down && gApp.bootDown) {
    uint32_t held = now - gApp.bootDownMs;
    gApp.bootDown = false;
    if (held > 30 && held < 1200) {
      if (gApp.screenOff) {
        wakeScreen();
      } else {
        int nextIdx = (gApp.lastActiveTile + 1) % 3;
        lv_obj_t *tiles[3] = { sTileClock, sTileGauge, sTileSetup };
        lv_obj_set_tile(sTileView, tiles[nextIdx], LV_ANIM_ON);
        gApp.lastActiveTile = nextIdx;
        updatePageDots(nextIdx);
        audioPlay(SFX_TAP);
      }
    }
  }
}

// ============================================================================
// ARDUINO SETUP & LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  cfgLoad();

  // 1. Power up AXP2101 BLDO1 (3.3V AMOLED rail) & TCA9554 GPS_RST BEFORE display init
  hwEarlyPowerInit();

  // 2. Initialize 466x466 CO5300 AMOLED at 80MHz QSPI
  sPanel->begin(LCD_QSPI_HZ);
  sPanel->setBrightness(hwBrightnessValue());
  sPanel->fillScreen(0x0000);

  // 3. Initialize CST9217 touch (reset() exits command mode; native orientation is 180 deg inverted)
  sTouch.setPins(TP_RESET, TP_INT);
  for (int i = 0; i < 3 && !gHw.touchOk; i++) {
    gHw.touchOk = sTouch.begin(Wire, I2C_ADDR_CST9217, IIC_SDA, IIC_SCL);
    if (!gHw.touchOk) delay(120);
  }
  if (gHw.touchOk) {
    sTouch.reset();
    sTouch.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
    sTouch.setMirrorXY(true, true);
    pinMode(TP_INT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TP_INT), onTouchIsr, FALLING);
  }

  // 4. Initialize LVGL 8.4 with PSRAM double draw buffers + CO5300 even-pixel rounder
  lv_init();
  size_t bufPixels = (size_t)LCD_WIDTH * LV_BUF_LINES;
  sBuf1 = (lv_color_t *)heap_caps_malloc(bufPixels * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  sBuf2 = (lv_color_t *)heap_caps_malloc(bufPixels * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  lv_disp_draw_buf_init(&sDrawBuf, sBuf1, sBuf2, bufPixels);

  lv_disp_drv_init(&sDispDrv);
  sDispDrv.hor_res = LCD_WIDTH;
  sDispDrv.ver_res = LCD_HEIGHT;
  sDispDrv.flush_cb = lvFlushCb;
  sDispDrv.rounder_cb = lvRounderCb;
  sDispDrv.draw_buf = &sDrawBuf;
  sDispDrv.sw_rotate = 1;
  sDisp = lv_disp_drv_register(&sDispDrv);
  applyRotation();

  lv_indev_drv_init(&sIndevDrv);
  sIndevDrv.type = LV_INDEV_TYPE_POINTER;
  sIndevDrv.read_cb = lvTouchReadCb;
  lv_indev_drv_register(&sIndevDrv);

  // 5. Build the 3 physical-grade 1.75" benchmark screens and flush first frame immediately
  buildBenchmarkUi();
  lv_timer_handler();

  // 6. Initialize RTC, IMU, SD, ES8311 Audio, LC76G GNSS, and BLE OBD-II client
  hwInitPeripherals();
  bleObdBegin();

  gApp.lastActivityMs = millis();
  audioPlay(SFX_OK);
  Serial.printf("[SYS] RoundOBD LVGL ready | PMU=%d TCA=%d TP=%d RTC=%d IMU=%d SD=%d(%luMB) AUD=%d\n",
                gHw.pmuOk, gHw.tcaOk, gHw.touchOk, gHw.rtcOk, gHw.imuOk,
                gHw.sdOk, (unsigned long)gHw.sdTotalMB, gHw.audioOk);
}

void loop() {
  static uint32_t lastMs = millis();
  uint32_t now = millis();
  float dt = constrain((now - lastMs) / 1000.0f, 0.001f, 0.05f);
  lastMs = now;

  hwPoll(dt);
  pollButtons(now);
  stepTelemetry(dt);

  if (!gApp.screenOff) {
    updateUiWidgets(now);
    lv_timer_handler();
  }
  delay(5);
}
