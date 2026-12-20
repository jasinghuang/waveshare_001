#include "ui_app.h"
#include "board_config.h"
#include "ble_obd.h"
#include "display.h"
#include "hw_bsp.h"
#include "ui_fonts.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ============================================================================
// THEME TOKENS (1:1 match with approved obd-prototype/index.html)
// ============================================================================
typedef struct {
  uint32_t bg;
  uint32_t card;
  uint32_t ink;
  uint32_t muted;
  uint32_t accent;
  uint32_t green;
  uint32_t amber;
  uint32_t track;
  uint32_t hairline;
  bool     light;
} theme_t;

static theme_t get_theme(void) {
  if (g_cfg.app_mode == 1) {
    if (g_cfg.hike_theme == 0) {
      // Outdoor Hike — 日光纸感 (MUJI / NITORI / IKEA warm paper)
      return (theme_t){
        .bg = 0xF3EFE6, .card = 0xEAE3D5, .ink = 0x2B2A27, .muted = 0x767166,
        .accent = 0xC85A3A, .green = 0x4E6E52, .amber = 0xC2883A,
        .track = 0xDCD4C4, .hairline = 0xD4CCBC, .light = true
      };
    }
    // Outdoor Hike — 夜间柔炭
    return (theme_t){
      .bg = 0x181A18, .card = 0x232623, .ink = 0xEFEBE0, .muted = 0x959286,
      .accent = 0xD96B4A, .green = 0x6C9A72, .amber = 0xD9A14A,
      .track = 0x2F332F, .hairline = 0x313531, .light = false
    };
  }
  if (g_cfg.car_skin == 1) {
    // Car OBD — 博朗橙 (Dieter Rams Braun)
    return (theme_t){
      .bg = 0x0A0B0C, .card = 0x16171A, .ink = 0xF2F0EA, .muted = 0x908E88,
      .accent = 0xFF6A00, .green = 0x2EE66B, .amber = 0xFFB800,
      .track = 0x252522, .hairline = 0x2B2926, .light = false
    };
  }
  if (g_cfg.car_skin == 2) {
    // Car OBD — 极简白 (Mono)
    return (theme_t){
      .bg = 0x050506, .card = 0x141518, .ink = 0xFFFFFF, .muted = 0x8A8E96,
      .accent = 0xFFFFFF, .green = 0x2EE66B, .amber = 0xFF9E1B,
      .track = 0x24262B, .hairline = 0x282A30, .light = false
    };
  }
  // Car OBD — 徕卡红 (Leica default)
  return (theme_t){
    .bg = 0x07080A, .card = 0x14161B, .ink = 0xF5F3EE, .muted = 0x8E929B,
    .accent = 0xE62429, .green = 0x2EE66B, .amber = 0xFF9E1B,
    .track = 0x22252D, .hairline = 0x272A33, .light = false
  };
}

static inline lv_color_t C(uint32_t hex) { return lv_color_hex(hex); }

static int rpm_scale_max(void) {
  static const int kMax[3] = { 8000, 7000, 6000 };
  return kMax[g_cfg.rpm_scale_idx % 3];
}

// ============================================================================
// GLOBAL UI STATE & WIDGET HANDLES
// ============================================================================
static lv_obj_t *s_root = NULL;
static lv_obj_t *s_tv = NULL;
static lv_obj_t *s_modal = NULL;
static lv_obj_t *s_toast = NULL;
static lv_obj_t *s_toast_lbl = NULL;
static int64_t   s_toast_until_ms = 0;

static bool      s_screen_sleep = false;
static int       s_boot_press_ms = 0;
static bool      s_boot_was_down = false;
static bool      s_boot_5s_fired = false;
static bool      s_boot_10s_fired = false;

// --- Car Clock widgets ---
static lv_obj_t *s_cc_wrap[3];
static lv_obj_t *s_cc_bold_h, *s_cc_bold_m, *s_cc_bold_date;
static lv_obj_t *s_cc_braun_date, *s_cc_braun_h, *s_cc_braun_m, *s_cc_braun_s;
static lv_point_precise_t s_braun_h_pts[2], s_braun_m_pts[2], s_braun_s_pts[2];
static lv_obj_t *s_cc_vig_h, *s_cc_vig_m, *s_cc_vig_date;

// --- Car Digital Dash ---
static lv_obj_t *s_dig_arc, *s_dig_spd, *s_dig_gear;

// --- Car Analog Tach ---
static lv_obj_t *s_ana_needle, *s_ana_spd, *s_ana_gear;
static lv_point_precise_t s_ana_pts[2];

// --- Car Tach Ring ---
static lv_obj_t *s_ring_outer, *s_ring_inner, *s_ring_rpm, *s_ring_alert;

// --- Car Drag (NFS9 4-Step) ---
typedef enum { DRAG_WARN = 0, DRAG_MODE, DRAG_RUN, DRAG_DONE } drag_step_t;
static drag_step_t s_drag_step = DRAG_WARN;
static bool      s_drag_f1_mode = true;
static int       s_drag_f1_lights = 0;
static float     s_drag_f1_timer = 0.0f;
static bool      s_drag_launched = false;
static float     s_drag_elapsed = 0.0f;
static float     s_drag_t100 = 0.0f;
static float     s_drag_t120 = 0.0f;
static float     s_drag_rpm = 1200.0f;
static float     s_drag_spd = 0.0f;
static int       s_drag_gear = 1;
static int64_t   s_drag_callout_until = 0;
static lv_obj_t *s_drag_pane[4];
static lv_obj_t *s_drag_gantry, *s_drag_dot[5];
static lv_obj_t *s_drag_time_lbl, *s_drag_callout_lbl, *s_drag_gear_lbl, *s_drag_spd_lbl, *s_drag_bar;
static lv_obj_t *s_drag_res_100, *s_drag_res_sub;

// --- Shared Stopwatch (Car Tile 5 / Hike Tile 3) ---
static bool      s_sw_running = false;
static uint32_t  s_sw_accum_ms = 0;
static int64_t   s_sw_start_us = 0;
static bool      s_sw_pressing = false;
static int64_t   s_sw_press_start_ms = 0;
static bool      s_sw_did_reset = false;
static lv_obj_t *s_sw_arc, *s_sw_reset_arc, *s_sw_time, *s_sw_sub, *s_sw_btn_icon;

// --- Car G-Meter ---
static lv_obj_t *s_g_vec, *s_g_dot, *s_g_cur, *s_g_peak;
static lv_point_precise_t s_g_pts[2];

// --- Car Diag labels ---
#define DIAG_ROW_CNT 12
static lv_obj_t *s_diag_val[DIAG_ROW_CNT];

// --- Settings status pill & value labels ---
static lv_obj_t *s_set_pill_lbl;
static lv_obj_t *s_set_val[12];

// --- Hike Clock widgets ---
static lv_obj_t *s_hc_wrap[3];
static lv_obj_t *s_hc_muji_date, *s_hc_muji_h, *s_hc_muji_m, *s_hc_muji_s;
static lv_point_precise_t s_muji_h_pts[2], s_muji_m_pts[2], s_muji_s_pts[2];
static lv_obj_t *s_hc_nit_date, *s_hc_nit_time;
static lv_obj_t *s_hc_ikea_arc, *s_hc_ikea_sun, *s_hc_ikea_date, *s_hc_ikea_time;

// --- Hike Nav ---
static bool      s_hike_trackback = false;
static int       s_hike_waypoints = 2;
static lv_obj_t *s_hnav_top_lbl, *s_hnav_next_title, *s_hnav_next_dist;

// --- Hike Alt ---
static lv_obj_t *s_halt_val, *s_halt_gain, *s_halt_dist;

// --- Hike SOS ---
static bool      s_sos_active = false;
static int       s_sos_morse_idx = 0;
static int64_t   s_sos_next_ms = 0;
static bool      s_sos_light_on = false;
static lv_obj_t *s_sos_tile, *s_sos_std_pane, *s_sos_act_pane, *s_sos_coord, *s_sos_bar;

// --- BLE Modal state ---
static lv_obj_t *s_ble_list_box = NULL;
static lv_obj_t *s_ble_status_lbl = NULL;
static bool      s_ble_modal_open = false;
static int64_t   s_ble_modal_refresh_ms = 0;

// --- Hardware Self-Test Modal state ---
static lv_obj_t *s_hw_modal_lbl = NULL;
static bool      s_hw_modal_open = false;

static void rebuild_ui(void);

// ============================================================================
// UTILITY HELPERS
// ============================================================================
static void style_clean(lv_obj_t *o) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_outline_width(o, 0, 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *txt, const lv_font_t *f, uint32_t col) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, C(col), 0);
  return l;
}

static void show_toast(const char *msg, uint32_t ms) {
  if (!s_toast || !s_toast_lbl) return;
  lv_label_set_text(s_toast_lbl, msg);
  lv_obj_remove_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(s_toast);
  s_toast_until_ms = esp_timer_get_time() / 1000 + (int64_t)ms;
}

static void set_clock_hand(lv_obj_t *line, lv_point_precise_t pts[2],
                           float cx, float cy, float deg_from_12, float len_fwd, float len_back) {
  float rad = (deg_from_12 - 90.0f) * (float)(M_PI / 180.0);
  pts[0].x = cx - cosf(rad) * len_back;
  pts[0].y = cy - sinf(rad) * len_back;
  pts[1].x = cx + cosf(rad) * len_fwd;
  pts[1].y = cy + sinf(rad) * len_fwd;
  lv_line_set_points(line, pts, 2);
}

static lv_obj_t *make_pill_btn(lv_obj_t *parent, const char *txt, int w, int h,
                               uint32_t bg_hex, uint32_t fg_hex, uint32_t border_hex,
                               const lv_font_t *f, lv_event_cb_t cb, void *ud) {
  lv_obj_t *b = lv_obj_create(parent);
  style_clean(b);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_radius(b, h / 2, 0);
  lv_obj_set_style_bg_color(b, C(bg_hex), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  if (border_hex) {
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_border_color(b, C(border_hex), 0);
  }
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *l = make_label(b, txt, f, fg_hex);
  lv_obj_center(l);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}

// Circular safe-area top status pill (y=52..90, w<=252 -> >=20px bezel margin on BOTH sides!)
static lv_obj_t *make_safe_top_pill(lv_obj_t *parent, const char *txt, const theme_t *th, int w) {
  lv_obj_t *p = lv_obj_create(parent);
  style_clean(p);
  lv_obj_set_size(p, w, 38);
  lv_obj_set_style_radius(p, 19, 0);
  lv_obj_set_style_bg_color(p, C(th->card), 0);
  lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(p, 1, 0);
  lv_obj_set_style_border_color(p, C(th->hairline), 0);
  lv_obj_align(p, LV_ALIGN_TOP_MID, 0, 52);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *l = make_label(p, txt, &font_ui_20, th->ink);
  lv_obj_center(l);
  return l;
}

// Scrollable 3-row unboxed hairline list container (304px wide, y=102..392 -> chord >=341px, ZERO clipping!)
static lv_obj_t *make_hairline_list(lv_obj_t *parent) {
  lv_obj_t *box = lv_obj_create(parent);
  style_clean(box);
  lv_obj_set_size(box, 304, 290);
  lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 102);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(box, 0, 0);
  lv_obj_set_style_pad_bottom(box, 28, 0);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  return box;
}

// Single unboxed hairline row (height=92 -> 3 crisp rows visible with full side clearance)
static lv_obj_t *add_hairline_row(lv_obj_t *list, const char *left_txt, const char *right_txt,
                                  const theme_t *th, lv_event_cb_t cb, void *ud) {
  lv_obj_t *row = lv_obj_create(list);
  style_clean(row);
  lv_obj_set_size(row, 304, 92);
  lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(row, 1, 0);
  lv_obj_set_style_border_color(row, C(th->hairline), 0);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  if (cb) {
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, ud);
  }
  lv_obj_t *ll = make_label(row, left_txt, &font_ui_26, th->ink);
  lv_obj_align(ll, LV_ALIGN_LEFT_MID, 4, 0);

  lv_obj_t *rl = make_label(row, right_txt, &font_ui_26, th->accent);
  lv_obj_set_width(rl, 148);
  lv_label_set_long_mode(rl, LV_LABEL_LONG_SCROLL_CIRCULAR);
  lv_obj_set_style_text_align(rl, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(rl, LV_ALIGN_RIGHT_MID, -4, 0);
  return rl;
}

// ============================================================================
// MODALS: BLE OBD PAIRING & 8-CHIP HARDWARE SELF-TEST
// ============================================================================
static void close_modal(void) {
  if (s_modal) {
    lv_obj_delete(s_modal);
    s_modal = NULL;
  }
  s_ble_modal_open = false;
  s_hw_modal_open = false;
  s_ble_list_box = NULL;
  s_ble_status_lbl = NULL;
  s_hw_modal_lbl = NULL;
}

static void on_modal_close_cb(lv_event_t *e) {
  (void)e;
  audio_play(SFX_BACK);
  close_modal();
}

static void on_ble_rescan_cb(lv_event_t *e) {
  (void)e;
  audio_play(SFX_TAP);
  ble_obd_start_scan();
}

static void on_ble_dev_tap_cb(lv_event_t *e) {
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  audio_play(SFX_OK);
  ble_obd_connect_idx(idx);
  show_toast("正在连接...", 1800);
}

static void on_ble_disc_cb(lv_event_t *e) {
  (void)e;
  audio_play(SFX_BACK);
  ble_obd_disconnect();
  show_toast("已断开连接", 1400);
}

static void refresh_ble_modal_list(void) {
  if (!s_ble_modal_open || !s_ble_list_box) return;
  theme_t th = get_theme();
  ble_state_t st = ble_obd_get_state();
  if (s_ble_status_lbl) {
    if (st == BLE_ST_SCANNING)      lv_label_set_text(s_ble_status_lbl, "扫描中...");
    else if (st == BLE_ST_CONNECTING) lv_label_set_text(s_ble_status_lbl, "连接中...");
    else if (st == BLE_ST_READY)    lv_label_set_text_fmt(s_ble_status_lbl, "已连 %s", ble_obd_get_peer_name());
    else                            lv_label_set_text(s_ble_status_lbl, "蓝牙 OBD");
  }

  lv_obj_clean(s_ble_list_box);
  ble_scan_dev_t devs[8];
  int n = ble_obd_get_scan_results(devs, 8);
  if (n == 0) {
    lv_obj_t *empty = make_label(s_ble_list_box,
      st == BLE_ST_SCANNING ? "正在搜索附近 OBD..." : "未发现设备 · 点下方扫描",
      &font_ui_26, th.muted);
    lv_obj_set_style_pad_top(empty, 40, 0);
    lv_obj_set_width(empty, 320);
    lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    return;
  }
  for (int i = 0; i < n; i++) {
    char rssi_buf[16];
    snprintf(rssi_buf, sizeof(rssi_buf), "%ddBm", devs[i].rssi);
    lv_obj_t *row = lv_obj_create(s_ble_list_box);
    style_clean(row);
    lv_obj_set_size(row, 326, 74);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, C(th.hairline), 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(row, on_ble_dev_tap_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

    lv_obj_t *nl = make_label(row, devs[i].name, &font_ui_26, devs[i].likely_obd ? th.green : th.ink);
    lv_obj_set_width(nl, 224);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(nl, LV_ALIGN_LEFT_MID, 4, 0);

    lv_obj_t *sl = make_label(row, rssi_buf, &font_ui_20, th.muted);
    lv_obj_align(sl, LV_ALIGN_RIGHT_MID, -4, 0);
  }
}

static void open_ble_modal(void) {
  close_modal();
  theme_t th = get_theme();
  s_modal = lv_obj_create(s_root);
  style_clean(s_modal);
  lv_obj_set_size(s_modal, LCD_H_RES, LCD_V_RES);
  lv_obj_set_style_bg_color(s_modal, C(th.bg), 0);
  lv_obj_set_style_bg_opa(s_modal, LV_OPA_COVER, 0);
  lv_obj_remove_flag(s_modal, LV_OBJ_FLAG_SCROLLABLE);

  s_ble_status_lbl = make_safe_top_pill(s_modal, "蓝牙 OBD", &th, 240);

  s_ble_list_box = lv_obj_create(s_modal);
  style_clean(s_ble_list_box);
  lv_obj_set_size(s_ble_list_box, 304, 224);
  lv_obj_align(s_ble_list_box, LV_ALIGN_TOP_MID, 0, 102);
  lv_obj_set_flex_flow(s_ble_list_box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(s_ble_list_box, LV_DIR_VER);
  lv_obj_add_flag(s_ble_list_box, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *btn_row = lv_obj_create(s_modal);
  style_clean(btn_row);
  lv_obj_set_size(btn_row, 280, 56);
  lv_obj_align(btn_row, LV_ALIGN_BOTTOM_MID, 0, -54);
  lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(btn_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(btn_row, 14, 0);

  if (ble_obd_get_state() == BLE_ST_READY) {
    make_pill_btn(btn_row, "断开", 122, 52, th.card, th.accent, th.accent, &font_ui_26, on_ble_disc_cb, NULL);
  } else {
    make_pill_btn(btn_row, "扫描", 122, 52, th.accent, 0xFFFFFF, 0, &font_ui_26, on_ble_rescan_cb, NULL);
  }
  make_pill_btn(btn_row, "返回", 122, 52, th.card, th.ink, th.hairline, &font_ui_26, on_modal_close_cb, NULL);

  s_ble_modal_open = true;
  ble_obd_start_scan();
  refresh_ble_modal_list();
}

static void update_hw_modal_text(void) {
  if (!s_hw_modal_open || !s_hw_modal_lbl) return;
  char buf[320];
  snprintf(buf, sizeof(buf),
    "电源 AXP2101: %s\n"
    "电池: %dmV %d%% %s\n"
    "触控 CST9217: %s   时钟: %s\n"
    "六轴 QMI8658: %s   扩展: %s\n"
    "音频 ES8311: %s\n"
    "GPS LC76G: %s (%d星)\n"
    "TF卡: %s (%luMB)\n"
    "固件: %s",
    g_hw.pmu_ok ? "正常" : "异常",
    g_hw.bat_mv, g_hw.bat_pct, g_hw.charging ? "充电中" : (g_hw.usb_present ? "USB供电" : "电池"),
    g_hw.touch_ok ? "正常" : "异常", g_hw.rtc_ok ? "正常" : "异常",
    g_hw.imu_ok ? "正常" : "异常", g_hw.tca_ok ? "正常" : "异常",
    g_hw.audio_ok ? "正常" : "异常",
    g_hw.gps_ok ? "正常" : "异常", g_hw.gps_sats,
    g_hw.sd_ok ? "已挂载" : "未插卡", (unsigned long)g_hw.sd_total_mb,
    FW_VERSION);
  lv_label_set_text(s_hw_modal_lbl, buf);
}

static void open_hw_modal(void) {
  close_modal();
  theme_t th = get_theme();
  s_modal = lv_obj_create(s_root);
  style_clean(s_modal);
  lv_obj_set_size(s_modal, LCD_H_RES, LCD_V_RES);
  lv_obj_set_style_bg_color(s_modal, C(th.bg), 0);
  lv_obj_set_style_bg_opa(s_modal, LV_OPA_COVER, 0);
  lv_obj_remove_flag(s_modal, LV_OBJ_FLAG_SCROLLABLE);

  make_safe_top_pill(s_modal, "硬件自检", &th, 200);

  s_hw_modal_lbl = make_label(s_modal, "", &font_ui_20, th.ink);
  lv_obj_set_width(s_hw_modal_lbl, 304);
  lv_obj_set_style_text_line_space(s_hw_modal_lbl, 8, 0);
  lv_obj_set_style_text_align(s_hw_modal_lbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(s_hw_modal_lbl, LV_ALIGN_CENTER, 0, -4);

  lv_obj_t *back = make_pill_btn(s_modal, "返回", 150, 52, th.card, th.ink, th.hairline, &font_ui_26, on_modal_close_cb, NULL);
  lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 0, -52);

  s_hw_modal_open = true;
  update_hw_modal_text();
}

// ============================================================================
// CAR TILE 0: MASTER CLOCKS (BOLD / BRAUN / VIGNELLI)
// ============================================================================
static void sync_car_clock_face(void) {
  for (int i = 0; i < 3; i++) {
    if (!s_cc_wrap[i]) continue;
    if (i == (g_cfg.car_clock_face % 3)) lv_obj_remove_flag(s_cc_wrap[i], LV_OBJ_FLAG_HIDDEN);
    else                                 lv_obj_add_flag(s_cc_wrap[i], LV_OBJ_FLAG_HIDDEN);
  }
}

static void on_car_clock_tap(lv_event_t *e) {
  (void)e;
  g_cfg.car_clock_face = (uint8_t)((g_cfg.car_clock_face + 1) % 3);
  cfg_save();
  audio_play(SFX_TAP);
  sync_car_clock_face();
}

static void build_car_clock_tile(lv_obj_t *tile, const theme_t *th) {
  lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tile, on_car_clock_tap, LV_EVENT_CLICKED, NULL);

  // Face 0: BOLD (Rubik 900 stacked HH / MM + Leica dot + red rule + date)
  s_cc_wrap[0] = lv_obj_create(tile);
  style_clean(s_cc_wrap[0]);
  lv_obj_set_size(s_cc_wrap[0], LCD_H_RES, LCD_V_RES);
  lv_obj_remove_flag(s_cc_wrap[0], LV_OBJ_FLAG_CLICKABLE);

  lv_obj_t *dot = lv_obj_create(s_cc_wrap[0]);
  style_clean(dot);
  lv_obj_set_size(dot, 12, 12);
  lv_obj_set_style_radius(dot, 6, 0);
  lv_obj_set_style_bg_color(dot, C(th->accent), 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  lv_obj_align(dot, LV_ALIGN_TOP_MID, 0, 44);

  s_cc_bold_h = make_label(s_cc_wrap[0], "10", &font_rubik_148, th->ink);
  lv_obj_align(s_cc_bold_h, LV_ALIGN_CENTER, 0, -82);

  lv_obj_t *rule = lv_obj_create(s_cc_wrap[0]);
  style_clean(rule);
  lv_obj_set_size(rule, 58, 5);
  lv_obj_set_style_radius(rule, 3, 0);
  lv_obj_set_style_bg_color(rule, C(th->accent), 0);
  lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
  lv_obj_align(rule, LV_ALIGN_CENTER, 0, 2);

  s_cc_bold_m = make_label(s_cc_wrap[0], "08", &font_rubik_148, th->ink);
  lv_obj_align(s_cc_bold_m, LV_ALIGN_CENTER, 0, 84);

  s_cc_bold_date = make_label(s_cc_wrap[0], "SUN 20 DEC", &font_ui_26, th->muted);
  lv_obj_align(s_cc_bold_date, LV_ALIGN_BOTTOM_MID, 0, -40);

  // Face 1: BRAUN (Dieter Rams minimal analog dial + 12h red marker + 3h date window)
  s_cc_wrap[1] = lv_obj_create(tile);
  style_clean(s_cc_wrap[1]);
  lv_obj_set_size(s_cc_wrap[1], LCD_H_RES, LCD_V_RES);
  lv_obj_remove_flag(s_cc_wrap[1], LV_OBJ_FLAG_CLICKABLE);

  lv_obj_t *sc = lv_scale_create(s_cc_wrap[1]);
  style_clean(sc);
  lv_obj_set_size(sc, 434, 434);
  lv_obj_center(sc);
  lv_scale_set_mode(sc, LV_SCALE_MODE_ROUND_INNER);
  lv_scale_set_total_tick_count(sc, 61);
  lv_scale_set_major_tick_every(sc, 5);
  lv_scale_set_range(sc, 0, 60);
  lv_scale_set_angle_range(sc, 360);
  lv_scale_set_rotation(sc, 270);
  lv_scale_set_label_show(sc, false);
  lv_obj_set_style_length(sc, 10, LV_PART_ITEMS);
  lv_obj_set_style_line_width(sc, 2, LV_PART_ITEMS);
  lv_obj_set_style_line_color(sc, C(th->muted), LV_PART_ITEMS);
  lv_obj_set_style_length(sc, 22, LV_PART_INDICATOR);
  lv_obj_set_style_line_width(sc, 4, LV_PART_INDICATOR);
  lv_obj_set_style_line_color(sc, C(th->ink), LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(sc, LV_OPA_TRANSP, LV_PART_MAIN);

  lv_obj_t *m12 = lv_obj_create(s_cc_wrap[1]);
  style_clean(m12);
  lv_obj_set_size(m12, 12, 12);
  lv_obj_set_style_radius(m12, 6, 0);
  lv_obj_set_style_bg_color(m12, C(th->accent), 0);
  lv_obj_set_style_bg_opa(m12, LV_OPA_COVER, 0);
  lv_obj_align(m12, LV_ALIGN_TOP_MID, 0, 52);

  // 11 bold hour numerals (skip 3 for date window) matching obd-prototype/index.html
  for (int h = 1; h <= 12; h++) {
    if (h == 3) continue;
    float rad = (h * 30.0f - 90.0f) * (float)(M_PI / 180.0);
    int x = (int)(233.0f + cosf(rad) * 158.0f);
    int y = (int)(233.0f + sinf(rad) * 158.0f);
    char hb[8];
    snprintf(hb, sizeof(hb), "%d", h);
    lv_obj_t *hl = make_label(s_cc_wrap[1], hb, &font_ui_26, th->ink);
    lv_obj_set_pos(hl, x - (h >= 10 ? 15 : 8), y - 16);
  }

  lv_obj_t *brand = make_label(s_cc_wrap[1], "ROUNDOBD", &font_ui_20, th->muted);
  lv_obj_align(brand, LV_ALIGN_TOP_MID, 0, 126);

  lv_obj_t *dbox = lv_obj_create(s_cc_wrap[1]);
  style_clean(dbox);
  lv_obj_set_size(dbox, 54, 42);
  lv_obj_set_style_radius(dbox, 8, 0);
  lv_obj_set_style_bg_color(dbox, C(th->card), 0);
  lv_obj_set_style_bg_opa(dbox, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(dbox, 1, 0);
  lv_obj_set_style_border_color(dbox, C(th->hairline), 0);
  lv_obj_align(dbox, LV_ALIGN_RIGHT_MID, -68, 0);
  s_cc_braun_date = make_label(dbox, "20", &font_ui_26, th->ink);
  lv_obj_center(s_cc_braun_date);

  s_cc_braun_h = lv_line_create(s_cc_wrap[1]);
  lv_obj_set_style_line_width(s_cc_braun_h, 9, 0);
  lv_obj_set_style_line_rounded(s_cc_braun_h, true, 0);
  lv_obj_set_style_line_color(s_cc_braun_h, C(th->ink), 0);

  s_cc_braun_m = lv_line_create(s_cc_wrap[1]);
  lv_obj_set_style_line_width(s_cc_braun_m, 6, 0);
  lv_obj_set_style_line_rounded(s_cc_braun_m, true, 0);
  lv_obj_set_style_line_color(s_cc_braun_m, C(th->ink), 0);

  s_cc_braun_s = lv_line_create(s_cc_wrap[1]);
  lv_obj_set_style_line_width(s_cc_braun_s, 3, 0);
  lv_obj_set_style_line_rounded(s_cc_braun_s, true, 0);
  lv_obj_set_style_line_color(s_cc_braun_s, C(th->accent), 0);

  lv_obj_t *hub = lv_obj_create(s_cc_wrap[1]);
  style_clean(hub);
  lv_obj_set_size(hub, 18, 18);
  lv_obj_set_style_radius(hub, 9, 0);
  lv_obj_set_style_bg_color(hub, C(th->accent), 0);
  lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, 0);
  lv_obj_center(hub);

  // Face 2: VIGNELLI (Swiss Inter 900 bold HH + Leica red square + Inter 300 light MM, centered!)
  s_cc_wrap[2] = lv_obj_create(tile);
  style_clean(s_cc_wrap[2]);
  lv_obj_set_size(s_cc_wrap[2], LCD_H_RES, LCD_V_RES);
  lv_obj_remove_flag(s_cc_wrap[2], LV_OBJ_FLAG_CLICKABLE);

  lv_obj_t *vrow = lv_obj_create(s_cc_wrap[2]);
  style_clean(vrow);
  lv_obj_set_size(vrow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(vrow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(vrow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(vrow, 14, 0);
  lv_obj_align(vrow, LV_ALIGN_CENTER, 0, -14);
  lv_obj_remove_flag(vrow, LV_OBJ_FLAG_CLICKABLE);

  s_cc_vig_h = make_label(vrow, "10", &font_inter_132_b, th->ink);
  lv_obj_t *vdot = lv_obj_create(vrow);
  style_clean(vdot);
  lv_obj_set_size(vdot, 12, 12);
  lv_obj_set_style_radius(vdot, 2, 0);
  lv_obj_set_style_bg_color(vdot, C(th->accent), 0);
  lv_obj_set_style_bg_opa(vdot, LV_OPA_COVER, 0);
  s_cc_vig_m = make_label(vrow, "08", &font_inter_132_l, th->muted);

  s_cc_vig_date = make_label(s_cc_wrap[2], "SUN · 20 DEC", &font_ui_26, th->muted);
  lv_obj_align(s_cc_vig_date, LV_ALIGN_CENTER, 0, 102);

  sync_car_clock_face();
}

// ============================================================================
// CAR TILE 1: DIGITAL DASH (No coolant, big 0..7 ticks, giant speed + centered gear)
// ============================================================================
static void build_car_digital_tile(lv_obj_t *tile, const theme_t *th) {
  int max_k = rpm_scale_max() / 1000;

  s_dig_arc = lv_arc_create(tile);
  lv_obj_set_size(s_dig_arc, 434, 434);
  lv_obj_center(s_dig_arc);
  lv_arc_set_rotation(s_dig_arc, 135);
  lv_arc_set_bg_angles(s_dig_arc, 0, 270);
  lv_arc_set_range(s_dig_arc, 0, rpm_scale_max());
  lv_arc_set_value(s_dig_arc, 2400);
  lv_obj_remove_style(s_dig_arc, NULL, LV_PART_KNOB);
  lv_obj_remove_flag(s_dig_arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(s_dig_arc, 18, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_dig_arc, 18, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(s_dig_arc, C(th->track), LV_PART_MAIN);
  lv_obj_set_style_arc_color(s_dig_arc, C(th->accent), LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(s_dig_arc, true, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(s_dig_arc, true, LV_PART_INDICATOR);

  // Big bold RPM numbers 0..max_k around inner rim
  for (int k = 0; k <= max_k; k++) {
    float deg = 135.0f + (270.0f * (float)k / (float)max_k);
    float rad = deg * (float)(M_PI / 180.0);
    int x = (int)(233.0f + cosf(rad) * 172.0f);
    int y = (int)(233.0f + sinf(rad) * 172.0f);
    char b[12];
    snprintf(b, sizeof(b), "%d", k);
    lv_obj_t *nl = make_label(tile, b, &font_ui_34, (k >= max_k - 1) ? th->accent : th->muted);
    lv_obj_set_pos(nl, x - 12, y - 18);
  }

  s_dig_spd = make_label(tile, "0", &font_mont_136, th->ink);
  lv_obj_align(s_dig_spd, LV_ALIGN_CENTER, 0, -14);

  lv_obj_t *unit = make_label(tile, "KM/H", &font_ui_20, th->muted);
  lv_obj_align(unit, LV_ALIGN_CENTER, 0, 62);

  s_dig_gear = make_label(tile, "G1", &font_rubik_54, th->accent);
  lv_obj_align(s_dig_gear, LV_ALIGN_BOTTOM_MID, 0, -48);
}

// ============================================================================
// CAR TILE 2: ANALOG TACH (No coolant, big 0..7 numerals, bold motorsport spear)
// ============================================================================
static void build_car_analog_tile(lv_obj_t *tile, const theme_t *th) {
  int max_k = rpm_scale_max() / 1000;

  lv_obj_t *sc = lv_scale_create(tile);
  style_clean(sc);
  lv_obj_set_size(sc, 434, 434);
  lv_obj_center(sc);
  lv_scale_set_mode(sc, LV_SCALE_MODE_ROUND_INNER);
  lv_scale_set_total_tick_count(sc, max_k * 5 + 1);
  lv_scale_set_major_tick_every(sc, 5);
  lv_scale_set_range(sc, 0, max_k);
  lv_scale_set_angle_range(sc, 270);
  lv_scale_set_rotation(sc, 135);
  lv_scale_set_label_show(sc, false);
  lv_obj_set_style_length(sc, 10, LV_PART_ITEMS);
  lv_obj_set_style_line_width(sc, 2, LV_PART_ITEMS);
  lv_obj_set_style_line_color(sc, C(th->muted), LV_PART_ITEMS);
  lv_obj_set_style_length(sc, 22, LV_PART_INDICATOR);
  lv_obj_set_style_line_width(sc, 4, LV_PART_INDICATOR);
  lv_obj_set_style_line_color(sc, C(th->ink), LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(sc, 4, LV_PART_MAIN);
  lv_obj_set_style_arc_color(sc, C(th->track), LV_PART_MAIN);

  for (int k = 0; k <= max_k; k++) {
    float deg = 135.0f + (270.0f * (float)k / (float)max_k);
    float rad = deg * (float)(M_PI / 180.0);
    int x = (int)(233.0f + cosf(rad) * 168.0f);
    int y = (int)(233.0f + sinf(rad) * 168.0f);
    char b[12];
    snprintf(b, sizeof(b), "%d", k);
    lv_obj_t *nl = make_label(tile, b, &font_ui_34, (k >= max_k - 1) ? th->accent : th->ink);
    lv_obj_set_pos(nl, x - 12, y - 18);
  }

  s_ana_spd = make_label(tile, "0", &font_mont_84, th->ink);
  lv_obj_align(s_ana_spd, LV_ALIGN_CENTER, 0, 92);

  s_ana_gear = make_label(tile, "G1 · KM/H", &font_ui_26, th->accent);
  lv_obj_align(s_ana_gear, LV_ALIGN_BOTTOM_MID, 0, -40);

  s_ana_needle = lv_line_create(tile);
  lv_obj_set_style_line_width(s_ana_needle, 8, 0);
  lv_obj_set_style_line_rounded(s_ana_needle, true, 0);
  lv_obj_set_style_line_color(s_ana_needle, C(th->accent), 0);

  lv_obj_t *hub = lv_obj_create(tile);
  style_clean(hub);
  lv_obj_set_size(hub, 26, 26);
  lv_obj_set_style_radius(hub, 13, 0);
  lv_obj_set_style_bg_color(hub, C(th->accent), 0);
  lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(hub, 4, 0);
  lv_obj_set_style_border_color(hub, C(th->bg), 0);
  lv_obj_center(hub);
}

// ============================================================================
// CAR TILE 3: DUAL-RING TACH (Outer 360° dynamic halo + inner 270° band + big RPM)
// ============================================================================
static void build_car_ring_tile(lv_obj_t *tile, const theme_t *th) {
  s_ring_outer = lv_arc_create(tile);
  lv_obj_set_size(s_ring_outer, 448, 448);
  lv_obj_center(s_ring_outer);
  lv_arc_set_bg_angles(s_ring_outer, 0, 360);
  lv_arc_set_value(s_ring_outer, 100);
  lv_obj_remove_style(s_ring_outer, NULL, LV_PART_KNOB);
  lv_obj_remove_flag(s_ring_outer, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(s_ring_outer, 10, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_ring_outer, 10, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(s_ring_outer, C(th->ink), LV_PART_MAIN);
  lv_obj_set_style_arc_color(s_ring_outer, C(th->ink), LV_PART_INDICATOR);

  s_ring_inner = lv_arc_create(tile);
  lv_obj_set_size(s_ring_inner, 404, 404);
  lv_obj_center(s_ring_inner);
  lv_arc_set_rotation(s_ring_inner, 135);
  lv_arc_set_bg_angles(s_ring_inner, 0, 270);
  lv_arc_set_range(s_ring_inner, 0, rpm_scale_max());
  lv_arc_set_value(s_ring_inner, 2400);
  lv_obj_remove_style(s_ring_inner, NULL, LV_PART_KNOB);
  lv_obj_remove_flag(s_ring_inner, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(s_ring_inner, 22, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_ring_inner, 22, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(s_ring_inner, C(th->track), LV_PART_MAIN);
  lv_obj_set_style_arc_color(s_ring_inner, C(th->accent), LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(s_ring_inner, true, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(s_ring_inner, true, LV_PART_INDICATOR);

  s_ring_rpm = make_label(tile, "820", &font_rubik_112, th->ink);
  lv_obj_align(s_ring_rpm, LV_ALIGN_CENTER, 0, -14);

  lv_obj_t *u = make_label(tile, "RPM", &font_ui_34, th->muted);
  lv_obj_align(u, LV_ALIGN_CENTER, 0, 72);

  s_ring_alert = make_label(tile, "红线超转", &font_ui_26, th->accent);
  lv_obj_align(s_ring_alert, LV_ALIGN_BOTTOM_MID, 0, -52);
  lv_obj_add_flag(s_ring_alert, LV_OBJ_FLAG_HIDDEN);
}

// ============================================================================
// CAR TILE 4: DRAG 0-120 (Exact 4-Step Flow: Safety OK -> Direct Mode Pills -> Run -> Result)
// ============================================================================
static void set_drag_step(drag_step_t st) {
  s_drag_step = st;
  for (int i = 0; i < 4; i++) {
    if (!s_drag_pane[i]) continue;
    if (i == (int)st) lv_obj_remove_flag(s_drag_pane[i], LV_OBJ_FLAG_HIDDEN);
    else              lv_obj_add_flag(s_drag_pane[i], LV_OBJ_FLAG_HIDDEN);
  }
}

static void start_drag_run(bool f1_mode) {
  s_drag_f1_mode = f1_mode;
  s_drag_f1_lights = 0;
  s_drag_f1_timer = 0.0f;
  s_drag_launched = !f1_mode;
  s_drag_elapsed = 0.0f;
  s_drag_t100 = 0.0f;
  s_drag_t120 = 0.0f;
  s_drag_rpm = f1_mode ? 2800.0f : 3200.0f;
  s_drag_spd = 0.0f;
  s_drag_gear = 1;
  s_drag_callout_until = 0;

  if (s_drag_callout_lbl) lv_label_set_text(s_drag_callout_lbl, "");
  if (s_drag_gantry) {
    if (f1_mode) lv_obj_remove_flag(s_drag_gantry, LV_OBJ_FLAG_HIDDEN);
    else         lv_obj_add_flag(s_drag_gantry, LV_OBJ_FLAG_HIDDEN);
  }
  theme_t th = get_theme();
  for (int i = 0; i < 5; i++) {
    if (s_drag_dot[i]) lv_obj_set_style_bg_color(s_drag_dot[i], C(th.track), 0);
  }
  set_drag_step(DRAG_RUN);
  audio_play(f1_mode ? SFX_F1_LIGHT : SFX_F1_GO);
}

static void drag_trigger_shift(void) {
  if (s_drag_step != DRAG_RUN || !s_drag_launched || s_drag_gear >= 5) return;
  theme_t th = get_theme();
  int max_r = rpm_scale_max();
  float ratio = s_drag_rpm / (float)max_r;
  if (ratio >= 0.78f && ratio <= 0.92f) {
    lv_label_set_text(s_drag_callout_lbl, "完美换挡");
    lv_obj_set_style_text_color(s_drag_callout_lbl, C(th.green), 0);
    audio_play(SFX_SHIFT_PERFECT);
  } else if (ratio < 0.78f) {
    lv_label_set_text(s_drag_callout_lbl, "换挡过早");
    lv_obj_set_style_text_color(s_drag_callout_lbl, C(th.amber), 0);
    audio_play(SFX_SHIFT_EARLY);
  } else {
    lv_label_set_text(s_drag_callout_lbl, "换挡过慢");
    lv_obj_set_style_text_color(s_drag_callout_lbl, C(th.accent), 0);
    audio_play(SFX_SHIFT_LATE);
  }
  s_drag_callout_until = esp_timer_get_time() / 1000 + 1350;
  s_drag_gear++;
  s_drag_rpm *= 0.66f;
}

static void on_drag_ok(lv_event_t *e)      { (void)e; audio_play(SFX_OK); set_drag_step(DRAG_MODE); }
static void on_drag_f1(lv_event_t *e)      { (void)e; start_drag_run(true); }
static void on_drag_auto(lv_event_t *e)    { (void)e; start_drag_run(false); }
static void on_drag_run_tap(lv_event_t *e) { (void)e; drag_trigger_shift(); }
static void on_drag_retry(lv_event_t *e)   { (void)e; audio_play(SFX_TAP); set_drag_step(DRAG_MODE); }

static void build_car_drag_tile(lv_obj_t *tile, const theme_t *th) {
  for (int i = 0; i < 4; i++) {
    s_drag_pane[i] = lv_obj_create(tile);
    style_clean(s_drag_pane[i]);
    lv_obj_set_size(s_drag_pane[i], LCD_H_RES, LCD_V_RES);
    lv_obj_remove_flag(s_drag_pane[i], LV_OBJ_FLAG_SCROLLABLE);
  }

  // Pane 0: Safety Prompt + large pill OK
  lv_obj_t *wdot = lv_obj_create(s_drag_pane[0]);
  style_clean(wdot);
  lv_obj_set_size(wdot, 16, 16);
  lv_obj_set_style_radius(wdot, 8, 0);
  lv_obj_set_style_bg_color(wdot, C(th->accent), 0);
  lv_obj_set_style_bg_opa(wdot, LV_OPA_COVER, 0);
  lv_obj_align(wdot, LV_ALIGN_TOP_MID, 0, 74);

  lv_obj_t *wt = make_label(s_drag_pane[0], "安全提示", &font_ui_34, th->ink);
  lv_obj_align(wt, LV_ALIGN_TOP_MID, 0, 108);

  lv_obj_t *wb = make_label(s_drag_pane[0], "请在封闭路段使用\n确认路况干燥无行人", &font_ui_26, th->muted);
  lv_obj_set_style_text_align(wb, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_line_space(wb, 12, 0);
  lv_obj_align(wb, LV_ALIGN_CENTER, 0, -4);

  lv_obj_t *okb = make_pill_btn(s_drag_pane[0], "OK", 196, 68, th->accent, 0xFFFFFF, 0, &font_ui_34, on_drag_ok, NULL);
  lv_obj_align(okb, LV_ALIGN_BOTTOM_MID, 0, -68);

  // Pane 1: Direct Mode Selection (NO 01/02, NO bottom Start button!)
  lv_obj_t *mt = make_label(s_drag_pane[1], "直线加速", &font_ui_34, th->muted);
  lv_obj_align(mt, LV_ALIGN_TOP_MID, 0, 82);

  lv_obj_t *b1 = make_pill_btn(s_drag_pane[1], "F1 五灯发车", 316, 78, th->accent, 0xFFFFFF, 0, &font_ui_34, on_drag_f1, NULL);
  lv_obj_align(b1, LV_ALIGN_CENTER, 0, -24);

  lv_obj_t *b2 = make_pill_btn(s_drag_pane[1], "油门自动起步", 316, 78, th->card, th->ink, th->hairline, &font_ui_34, on_drag_auto, NULL);
  lv_obj_align(b2, LV_ALIGN_CENTER, 0, 78);

  // Pane 2: Active Drag Run (F1 gantry vanishes once running; NO distance!)
  lv_obj_add_flag(s_drag_pane[2], LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(s_drag_pane[2], on_drag_run_tap, LV_EVENT_CLICKED, NULL);

  s_drag_gantry = lv_obj_create(s_drag_pane[2]);
  style_clean(s_drag_gantry);
  lv_obj_set_size(s_drag_gantry, 220, 34);
  lv_obj_align(s_drag_gantry, LV_ALIGN_TOP_MID, 0, 68);
  lv_obj_set_flex_flow(s_drag_gantry, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(s_drag_gantry, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  for (int i = 0; i < 5; i++) {
    s_drag_dot[i] = lv_obj_create(s_drag_gantry);
    style_clean(s_drag_dot[i]);
    lv_obj_set_size(s_drag_dot[i], 30, 30);
    lv_obj_set_style_radius(s_drag_dot[i], 15, 0);
    lv_obj_set_style_bg_color(s_drag_dot[i], C(th->track), 0);
    lv_obj_set_style_bg_opa(s_drag_dot[i], LV_OPA_COVER, 0);
  }

  s_drag_callout_lbl = make_label(s_drag_pane[2], "", &font_ui_34, th->green);
  lv_obj_align(s_drag_callout_lbl, LV_ALIGN_TOP_MID, 0, 114);

  s_drag_time_lbl = make_label(s_drag_pane[2], "0.00", &font_mont_84, th->ink);
  lv_obj_align(s_drag_time_lbl, LV_ALIGN_CENTER, 0, -14);

  s_drag_bar = lv_bar_create(s_drag_pane[2]);
  lv_obj_set_size(s_drag_bar, 290, 10);
  lv_bar_set_range(s_drag_bar, 0, 120);
  lv_bar_set_value(s_drag_bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_radius(s_drag_bar, 5, LV_PART_MAIN);
  lv_obj_set_style_radius(s_drag_bar, 5, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(s_drag_bar, C(th->track), LV_PART_MAIN);
  lv_obj_set_style_bg_color(s_drag_bar, C(th->accent), LV_PART_INDICATOR);
  lv_obj_align(s_drag_bar, LV_ALIGN_CENTER, 0, 56);

  s_drag_gear_lbl = make_label(s_drag_pane[2], "G1", &font_rubik_54, th->accent);
  lv_obj_align(s_drag_gear_lbl, LV_ALIGN_BOTTOM_MID, -74, -74);

  s_drag_spd_lbl = make_label(s_drag_pane[2], "0", &font_rubik_54, th->ink);
  lv_obj_align(s_drag_spd_lbl, LV_ALIGN_BOTTOM_MID, 66, -74);

  lv_obj_t *gl = make_label(s_drag_pane[2], "档位", &font_ui_20, th->muted);
  lv_obj_align(gl, LV_ALIGN_BOTTOM_MID, -74, -44);
  lv_obj_t *sl = make_label(s_drag_pane[2], "KM/H", &font_ui_20, th->muted);
  lv_obj_align(sl, LV_ALIGN_BOTTOM_MID, 66, -44);

  // Pane 3: Result (0-100 & 0-120)
  lv_obj_t *rt = make_label(s_drag_pane[3], "加速成绩", &font_ui_34, th->muted);
  lv_obj_align(rt, LV_ALIGN_TOP_MID, 0, 74);

  s_drag_res_100 = make_label(s_drag_pane[3], "6.82s", &font_mont_84, th->ink);
  lv_obj_align(s_drag_res_100, LV_ALIGN_CENTER, 0, -24);

  s_drag_res_sub = make_label(s_drag_pane[3], "0-120 9.10s · 最佳 6.82s", &font_ui_26, th->green);
  lv_obj_align(s_drag_res_sub, LV_ALIGN_CENTER, 0, 48);

  lv_obj_t *rb = make_pill_btn(s_drag_pane[3], "点此重测", 216, 66, th->accent, 0xFFFFFF, 0, &font_ui_34, on_drag_retry, NULL);
  lv_obj_align(rb, LV_ALIGN_BOTTOM_MID, 0, -64);

  set_drag_step(s_drag_step);
}

// ============================================================================
// SHARED STOPWATCH TILE (Thick 7px arc + exact overlapping 7px long-press reset arc!)
// ============================================================================
static void on_sw_event(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    s_sw_pressing = true;
    s_sw_did_reset = false;
    s_sw_press_start_ms = esp_timer_get_time() / 1000;
  } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    s_sw_pressing = false;
    if (s_sw_reset_arc) lv_arc_set_value(s_sw_reset_arc, 0);
  } else if (code == LV_EVENT_CLICKED) {
    if (s_sw_did_reset) { s_sw_did_reset = false; return; }
    if (s_sw_running) {
      s_sw_accum_ms += (uint32_t)((esp_timer_get_time() - s_sw_start_us) / 1000);
      s_sw_running = false;
      audio_play(SFX_BACK);
    } else {
      s_sw_start_us = esp_timer_get_time();
      s_sw_running = true;
      audio_play(SFX_OK);
    }
  }
}

static void build_stopwatch_tile(lv_obj_t *tile, const theme_t *th) {
  lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tile, on_sw_event, LV_EVENT_ALL, NULL);

  // Main 60s thick 7px red sweep arc
  s_sw_arc = lv_arc_create(tile);
  lv_obj_set_size(s_sw_arc, 442, 442);
  lv_obj_center(s_sw_arc);
  lv_arc_set_rotation(s_sw_arc, 270);
  lv_arc_set_bg_angles(s_sw_arc, 0, 360);
  lv_arc_set_range(s_sw_arc, 0, 600);
  lv_arc_set_value(s_sw_arc, 0);
  lv_obj_remove_style(s_sw_arc, NULL, LV_PART_KNOB);
  lv_obj_remove_flag(s_sw_arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(s_sw_arc, 7, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_sw_arc, 7, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(s_sw_arc, C(th->track), LV_PART_MAIN);
  lv_obj_set_style_arc_color(s_sw_arc, C(th->accent), LV_PART_INDICATOR);

  // Long-press reset arc on the EXACT SAME r=221, width=7px track (zero double-ring!)
  s_sw_reset_arc = lv_arc_create(tile);
  lv_obj_set_size(s_sw_reset_arc, 442, 442);
  lv_obj_center(s_sw_reset_arc);
  lv_arc_set_rotation(s_sw_reset_arc, 270);
  lv_arc_set_bg_angles(s_sw_reset_arc, 0, 360);
  lv_arc_set_range(s_sw_reset_arc, 0, 100);
  lv_arc_set_value(s_sw_reset_arc, 0);
  lv_obj_remove_style(s_sw_reset_arc, NULL, LV_PART_KNOB);
  lv_obj_remove_flag(s_sw_reset_arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_opa(s_sw_reset_arc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_sw_reset_arc, 7, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(s_sw_reset_arc, C(th->ink), LV_PART_INDICATOR);

  s_sw_sub = make_label(tile, "秒表 · 长按归零", &font_ui_26, th->muted);
  lv_obj_align(s_sw_sub, LV_ALIGN_TOP_MID, 0, 96);

  s_sw_time = make_label(tile, "00:00.0", &font_mont_84, th->ink);
  lv_obj_align(s_sw_time, LV_ALIGN_CENTER, 0, -14);

  lv_obj_t *sw_btn = lv_obj_create(tile);
  style_clean(sw_btn);
  lv_obj_set_size(sw_btn, 72, 72);
  lv_obj_set_style_radius(sw_btn, 36, 0);
  lv_obj_set_style_bg_color(sw_btn, C(th->card), 0);
  lv_obj_set_style_bg_opa(sw_btn, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(sw_btn, 2, 0);
  lv_obj_set_style_border_color(sw_btn, C(th->accent), 0);
  lv_obj_align(sw_btn, LV_ALIGN_BOTTOM_MID, 0, -68);
  lv_obj_remove_flag(sw_btn, LV_OBJ_FLAG_CLICKABLE);
  s_sw_btn_icon = lv_obj_create(sw_btn);
  style_clean(s_sw_btn_icon);
  lv_obj_set_size(s_sw_btn_icon, 26, 26);
  lv_obj_set_style_radius(s_sw_btn_icon, 13, 0);
  lv_obj_set_style_bg_color(s_sw_btn_icon, C(th->accent), 0);
  lv_obj_set_style_bg_opa(s_sw_btn_icon, LV_OPA_COVER, 0);
  lv_obj_center(s_sw_btn_icon);
}

// ============================================================================
// CAR TILE 6: G-METER (Bold concentric Sport Chrono radar + 2-col Cur / Peak)
// ============================================================================
static void on_g_tap(lv_event_t *e) {
  (void)e;
  hw_reset_peak_g();
  audio_play(SFX_TAP);
  show_toast("峰值 G 值已清零", 1200);
}

static void build_car_gmeter_tile(lv_obj_t *tile, const theme_t *th) {
  lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tile, on_g_tap, LV_EVENT_CLICKED, NULL);

  const int cx = 233, cy = 194;
  static const int kRadii[3] = { 126, 84, 42 };
  static const int kBw[3]    = { 4, 2, 2 };
  for (int i = 0; i < 3; i++) {
    lv_obj_t *c = lv_obj_create(tile);
    style_clean(c);
    lv_obj_set_size(c, kRadii[i] * 2, kRadii[i] * 2);
    lv_obj_set_style_radius(c, kRadii[i], 0);
    lv_obj_set_style_border_width(c, kBw[i], 0);
    lv_obj_set_style_border_color(c, C(i == 0 ? th->muted : th->hairline), 0);
    lv_obj_set_pos(c, cx - kRadii[i], cy - kRadii[i]);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
  }

  // Hairline crosshairs
  lv_obj_t *hx = lv_obj_create(tile);
  style_clean(hx);
  lv_obj_set_size(hx, 252, 2);
  lv_obj_set_style_bg_color(hx, C(th->hairline), 0);
  lv_obj_set_style_bg_opa(hx, LV_OPA_COVER, 0);
  lv_obj_set_pos(hx, cx - 126, cy - 1);

  lv_obj_t *hy = lv_obj_create(tile);
  style_clean(hy);
  lv_obj_set_size(hy, 2, 252);
  lv_obj_set_style_bg_color(hy, C(th->hairline), 0);
  lv_obj_set_style_bg_opa(hy, LV_OPA_COVER, 0);
  lv_obj_set_pos(hy, cx - 1, cy - 126);

  s_g_vec = lv_line_create(tile);
  lv_obj_set_style_line_width(s_g_vec, 5, 0);
  lv_obj_set_style_line_rounded(s_g_vec, true, 0);
  lv_obj_set_style_line_color(s_g_vec, C(th->accent), 0);

  s_g_dot = lv_obj_create(tile);
  style_clean(s_g_dot);
  lv_obj_set_size(s_g_dot, 22, 22);
  lv_obj_set_style_radius(s_g_dot, 11, 0);
  lv_obj_set_style_bg_color(s_g_dot, C(th->accent), 0);
  lv_obj_set_style_bg_opa(s_g_dot, LV_OPA_COVER, 0);
  lv_obj_set_pos(s_g_dot, cx - 11, cy - 11);

  s_g_cur = make_label(tile, "0.00", &font_rubik_54, th->ink);
  lv_obj_align(s_g_cur, LV_ALIGN_BOTTOM_MID, -78, -68);
  lv_obj_t *cl = make_label(tile, "实时 G 值", &font_ui_20, th->muted);
  lv_obj_align(cl, LV_ALIGN_BOTTOM_MID, -78, -40);

  s_g_peak = make_label(tile, "0.00", &font_rubik_54, th->accent);
  lv_obj_align(s_g_peak, LV_ALIGN_BOTTOM_MID, 78, -68);
  lv_obj_t *pl = make_label(tile, "峰值 G 值", &font_ui_20, th->muted);
  lv_obj_align(pl, LV_ALIGN_BOTTOM_MID, 78, -40);
}

// ============================================================================
// CAR TILE 7: DIAGNOSTICS (Scrollable 3-Row Unboxed Hairline List)
// ============================================================================
static void on_diag_clear_dtc(lv_event_t *e) {
  (void)e;
  ble_obd_clear_dtc();
  audio_play(SFX_OK);
  show_toast("已发送清码指令", 1400);
}

static void build_car_diag_tile(lv_obj_t *tile, const theme_t *th) {
  make_safe_top_pill(tile, "车辆诊断", th, 200);
  lv_obj_t *list = make_hairline_list(tile);

  static const char *kNames[DIAG_ROW_CNT] = {
    "水温", "机油温度", "进气温度", "电瓶电压",
    "发动机负荷", "节气门", "点火提前角", "空燃比",
    "空气流量", "瞬时油耗", "短期修正", "故障码"
  };
  for (int i = 0; i < DIAG_ROW_CNT; i++) {
    s_diag_val[i] = add_hairline_row(list, kNames[i], "--", th,
      (i == DIAG_ROW_CNT - 1) ? on_diag_clear_dtc : NULL, NULL);
  }
}

// ============================================================================
// HIKE TILE 0: REBUILT MASTER CLOCKS (MUJI 站台 / NITORI 日和 / IKEA 慢时钟)
// ============================================================================
static void sync_hike_clock_face(void) {
  for (int i = 0; i < 3; i++) {
    if (!s_hc_wrap[i]) continue;
    if (i == (g_cfg.hike_clock_face % 3)) lv_obj_remove_flag(s_hc_wrap[i], LV_OBJ_FLAG_HIDDEN);
    else                                  lv_obj_add_flag(s_hc_wrap[i], LV_OBJ_FLAG_HIDDEN);
  }
}

static void on_hike_clock_tap(lv_event_t *e) {
  (void)e;
  g_cfg.hike_clock_face = (uint8_t)((g_cfg.hike_clock_face + 1) % 3);
  cfg_save();
  audio_play(SFX_TAP);
  sync_hike_clock_face();
}

static void build_hike_clock_tile(lv_obj_t *tile, const theme_t *th) {
  lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tile, on_hike_clock_tap, LV_EVENT_CLICKED, NULL);

  // Face 0: MUJI 站台 (Bold 12/3/6/9 numerals, thick 4.5px terracotta second hand, clear date)
  s_hc_wrap[0] = lv_obj_create(tile);
  style_clean(s_hc_wrap[0]);
  lv_obj_set_size(s_hc_wrap[0], LCD_H_RES, LCD_V_RES);
  lv_obj_remove_flag(s_hc_wrap[0], LV_OBJ_FLAG_CLICKABLE);

  lv_obj_t *sc = lv_scale_create(s_hc_wrap[0]);
  style_clean(sc);
  lv_obj_set_size(sc, 434, 434);
  lv_obj_center(sc);
  lv_scale_set_mode(sc, LV_SCALE_MODE_ROUND_INNER);
  lv_scale_set_total_tick_count(sc, 61);
  lv_scale_set_major_tick_every(sc, 5);
  lv_scale_set_range(sc, 0, 60);
  lv_scale_set_angle_range(sc, 360);
  lv_scale_set_rotation(sc, 270);
  lv_scale_set_label_show(sc, false);
  lv_obj_set_style_length(sc, 10, LV_PART_ITEMS);
  lv_obj_set_style_line_width(sc, 2, LV_PART_ITEMS);
  lv_obj_set_style_line_color(sc, C(th->muted), LV_PART_ITEMS);
  lv_obj_set_style_length(sc, 20, LV_PART_INDICATOR);
  lv_obj_set_style_line_width(sc, 4, LV_PART_INDICATOR);
  lv_obj_set_style_line_color(sc, C(th->ink), LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(sc, LV_OPA_TRANSP, LV_PART_MAIN);

  // All 12 bold numerals matching MUJI Park Wall Clock in obd-prototype/index.html
  for (int h = 1; h <= 12; h++) {
    float rad = (h * 30.0f - 90.0f) * (float)(M_PI / 180.0);
    int x = (int)(233.0f + cosf(rad) * 162.0f);
    int y = (int)(233.0f + sinf(rad) * 162.0f);
    char hb[8];
    snprintf(hb, sizeof(hb), "%d", h);
    lv_obj_t *hl = make_label(s_hc_wrap[0], hb, &font_ui_34, th->ink);
    lv_obj_set_pos(hl, x - (h >= 10 ? 18 : 10), y - 20);
  }

  s_hc_muji_date = make_label(s_hc_wrap[0], "12月20日 周日", &font_ui_26, th->muted);
  lv_obj_align(s_hc_muji_date, LV_ALIGN_CENTER, 0, 74);

  s_hc_muji_h = lv_line_create(s_hc_wrap[0]);
  lv_obj_set_style_line_width(s_hc_muji_h, 9, 0);
  lv_obj_set_style_line_rounded(s_hc_muji_h, true, 0);
  lv_obj_set_style_line_color(s_hc_muji_h, C(th->ink), 0);

  s_hc_muji_m = lv_line_create(s_hc_wrap[0]);
  lv_obj_set_style_line_width(s_hc_muji_m, 6, 0);
  lv_obj_set_style_line_rounded(s_hc_muji_m, true, 0);
  lv_obj_set_style_line_color(s_hc_muji_m, C(th->ink), 0);

  s_hc_muji_s = lv_line_create(s_hc_wrap[0]);
  lv_obj_set_style_line_width(s_hc_muji_s, 5, 0); // Thickened per user feedback!
  lv_obj_set_style_line_rounded(s_hc_muji_s, true, 0);
  lv_obj_set_style_line_color(s_hc_muji_s, C(th->accent), 0);

  lv_obj_t *mhub = lv_obj_create(s_hc_wrap[0]);
  style_clean(mhub);
  lv_obj_set_size(mhub, 18, 18);
  lv_obj_set_style_radius(mhub, 9, 0);
  lv_obj_set_style_bg_color(mhub, C(th->accent), 0);
  lv_obj_set_style_bg_opa(mhub, LV_OPA_COVER, 0);
  lv_obj_center(mhub);

  // Face 1: NITORI 日和 (Vertically centered! Top single date, dead-center giant time, lowered sunrise/sunset pill)
  s_hc_wrap[1] = lv_obj_create(tile);
  style_clean(s_hc_wrap[1]);
  lv_obj_set_size(s_hc_wrap[1], LCD_H_RES, LCD_V_RES);
  lv_obj_remove_flag(s_hc_wrap[1], LV_OBJ_FLAG_CLICKABLE);

  // Warm paper-cut hillside silhouette at bottom
  lv_obj_t *hill1 = lv_obj_create(s_hc_wrap[1]);
  style_clean(hill1);
  lv_obj_set_size(hill1, 420, 220);
  lv_obj_set_style_radius(hill1, 180, 0);
  lv_obj_set_style_bg_color(hill1, C(th->card), 0);
  lv_obj_set_style_bg_opa(hill1, LV_OPA_COVER, 0);
  lv_obj_align(hill1, LV_ALIGN_BOTTOM_MID, -65, 118);

  lv_obj_t *hill2 = lv_obj_create(s_hc_wrap[1]);
  style_clean(hill2);
  lv_obj_set_size(hill2, 380, 200);
  lv_obj_set_style_radius(hill2, 160, 0);
  lv_obj_set_style_bg_color(hill2, C(th->track), 0);
  lv_obj_set_style_bg_opa(hill2, LV_OPA_COVER, 0);
  lv_obj_align(hill2, LV_ALIGN_BOTTOM_MID, 85, 126);

  s_hc_nit_date = make_label(s_hc_wrap[1], "12月20日 · 周日", &font_ui_26, th->muted);
  lv_obj_align(s_hc_nit_date, LV_ALIGN_TOP_MID, 0, 88);

  s_hc_nit_time = make_label(s_hc_wrap[1], "10:08", &font_mont_136, th->ink);
  lv_obj_align(s_hc_nit_time, LV_ALIGN_CENTER, 0, -10);

  lv_obj_t *sun_pill = lv_obj_create(s_hc_wrap[1]);
  style_clean(sun_pill);
  lv_obj_set_size(sun_pill, 268, 46);
  lv_obj_set_style_radius(sun_pill, 23, 0);
  lv_obj_set_style_bg_color(sun_pill, C(th->bg), 0);
  lv_obj_set_style_bg_opa(sun_pill, LV_OPA_90, 0);
  lv_obj_set_style_border_width(sun_pill, 1, 0);
  lv_obj_set_style_border_color(sun_pill, C(th->hairline), 0);
  lv_obj_align(sun_pill, LV_ALIGN_BOTTOM_MID, 0, -96);
  lv_obj_t *sp_l = make_label(sun_pill, "日出 06:10 · 日落 18:20", &font_ui_20, th->green);
  lv_obj_center(sp_l);

  // Face 2: IKEA 慢时钟 (Outer 24h daylight ring + orbiting sun + large 正午/子夜 + 日落时间 18:20)
  s_hc_wrap[2] = lv_obj_create(tile);
  style_clean(s_hc_wrap[2]);
  lv_obj_set_size(s_hc_wrap[2], LCD_H_RES, LCD_V_RES);
  lv_obj_remove_flag(s_hc_wrap[2], LV_OBJ_FLAG_CLICKABLE);

  s_hc_ikea_arc = lv_arc_create(s_hc_wrap[2]);
  lv_obj_set_size(s_hc_ikea_arc, 434, 434);
  lv_obj_center(s_hc_ikea_arc);
  lv_arc_set_rotation(s_hc_ikea_arc, 180);
  lv_arc_set_bg_angles(s_hc_ikea_arc, 0, 360);
  lv_arc_set_range(s_hc_ikea_arc, 0, 1440);
  lv_arc_set_value(s_hc_ikea_arc, 720);
  lv_obj_remove_style(s_hc_ikea_arc, NULL, LV_PART_KNOB);
  lv_obj_remove_flag(s_hc_ikea_arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_arc_width(s_hc_ikea_arc, 18, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_hc_ikea_arc, 18, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(s_hc_ikea_arc, C(th->track), LV_PART_MAIN);
  lv_obj_set_style_arc_color(s_hc_ikea_arc, C(th->amber), LV_PART_INDICATOR);

  s_hc_ikea_sun = lv_obj_create(s_hc_wrap[2]);
  style_clean(s_hc_ikea_sun);
  lv_obj_set_size(s_hc_ikea_sun, 22, 22);
  lv_obj_set_style_radius(s_hc_ikea_sun, 11, 0);
  lv_obj_set_style_bg_color(s_hc_ikea_sun, C(th->accent), 0);
  lv_obj_set_style_bg_opa(s_hc_ikea_sun, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_hc_ikea_sun, 3, 0);
  lv_obj_set_style_border_color(s_hc_ikea_sun, C(th->bg), 0);

  lv_obj_t *noon = make_label(s_hc_wrap[2], "正午", &font_ui_26, th->muted);
  lv_obj_align(noon, LV_ALIGN_TOP_MID, 0, 48);
  lv_obj_t *midn = make_label(s_hc_wrap[2], "子夜", &font_ui_26, th->muted);
  lv_obj_align(midn, LV_ALIGN_BOTTOM_MID, 0, -48);

  s_hc_ikea_date = make_label(s_hc_wrap[2], "12月20日 周日", &font_ui_26, th->muted);
  lv_obj_align(s_hc_ikea_date, LV_ALIGN_CENTER, 0, -76);

  s_hc_ikea_time = make_label(s_hc_wrap[2], "10:08", &font_mont_84, th->ink);
  lv_obj_align(s_hc_ikea_time, LV_ALIGN_CENTER, 0, 2);

  lv_obj_t *isun = make_label(s_hc_wrap[2], "日落时间 18:20", &font_ui_26, th->green);
  lv_obj_align(isun, LV_ALIGN_CENTER, 0, 78);

  sync_hike_clock_face();
}

// ============================================================================
// HIKE TILE 1: BREADCRUMB TRAIL NAV (Bold 10px trail + 2-line spacious bottom card)
// ============================================================================
static void build_hike_nav_tile(lv_obj_t *tile, const theme_t *th) {
  static const lv_point_precise_t kTrailPts[] = {
    { 118, 286 }, { 148, 240 }, { 196, 224 }, { 233, 186 }, { 286, 168 }, { 338, 128 }
  };

  lv_obj_t *trail = lv_line_create(tile);
  lv_line_set_points(trail, kTrailPts, 6);
  lv_obj_set_style_line_width(trail, 10, 0);
  lv_obj_set_style_line_rounded(trail, true, 0);
  lv_obj_set_style_line_color(trail, C(th->green), 0);

  // Traveler pin at current position (233, 186)
  lv_obj_t *me = lv_obj_create(tile);
  style_clean(me);
  lv_obj_set_size(me, 26, 26);
  lv_obj_set_style_radius(me, 13, 0);
  lv_obj_set_style_bg_color(me, C(th->accent), 0);
  lv_obj_set_style_bg_opa(me, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(me, 4, 0);
  lv_obj_set_style_border_color(me, C(th->bg), 0);
  lv_obj_set_pos(me, 233 - 13, 186 - 13);

  // Top safe pill
  s_hnav_top_lbl = make_safe_top_pill(tile, "300 m · 轨迹中", th, 220);

  // Compass badge Ø50
  lv_obj_t *comp = lv_obj_create(tile);
  style_clean(comp);
  lv_obj_set_size(comp, 50, 50);
  lv_obj_set_style_radius(comp, 25, 0);
  lv_obj_set_style_bg_color(comp, C(th->card), 0);
  lv_obj_set_style_bg_opa(comp, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(comp, 2, 0);
  lv_obj_set_style_border_color(comp, C(th->hairline), 0);
  lv_obj_set_pos(comp, 344, 108);
  lv_obj_t *nl = make_label(comp, "北", &font_ui_26, th->accent);
  lv_obj_center(nl);

  // Spacious folded-paper bottom card (ONLY 2 clean lines!)
  lv_obj_t *card = lv_obj_create(tile);
  style_clean(card);
  lv_obj_set_size(card, 286, 118);
  lv_obj_set_style_radius(card, 24, 0);
  lv_obj_set_style_bg_color(card, C(th->card), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_border_color(card, C(th->hairline), 0);
  lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, -56);

  s_hnav_next_title = make_label(card, "下一站 · 垭口", &font_ui_26, th->muted);
  lv_obj_align(s_hnav_next_title, LV_ALIGN_TOP_MID, 0, 14);

  s_hnav_next_dist = make_label(card, "320 m", &font_rubik_54, th->ink);
  lv_obj_align(s_hnav_next_dist, LV_ALIGN_BOTTOM_MID, 0, -14);
}

// ============================================================================
// HIKE TILE 2: ELEVATION & CLIMB (Sky sunset + giant ASL + paper-cut hills + 2-col footer)
// ============================================================================
static void build_hike_alt_tile(lv_obj_t *tile, const theme_t *th) {
  lv_obj_t *sun = make_label(tile, "日落时间 18:20", &font_ui_26, th->green);
  lv_obj_align(sun, LV_ALIGN_TOP_MID, 0, 60);

  lv_obj_t *al = make_label(tile, "当前海拔", &font_ui_20, th->muted);
  lv_obj_align(al, LV_ALIGN_TOP_MID, 0, 104);

  s_halt_val = make_label(tile, "1280m", &font_mont_84, th->ink);
  lv_obj_align(s_halt_val, LV_ALIGN_CENTER, 0, -34);

  // Layered Japanese paper-cut mountain ridges
  lv_obj_t *m1 = lv_obj_create(tile);
  style_clean(m1);
  lv_obj_set_size(m1, 360, 180);
  lv_obj_set_style_radius(m1, 140, 0);
  lv_obj_set_style_bg_color(m1, C(th->track), 0);
  lv_obj_set_style_bg_opa(m1, LV_OPA_COVER, 0);
  lv_obj_align(m1, LV_ALIGN_BOTTOM_MID, -90, 48);

  lv_obj_t *m2 = lv_obj_create(tile);
  style_clean(m2);
  lv_obj_set_size(m2, 420, 190);
  lv_obj_set_style_radius(m2, 160, 0);
  lv_obj_set_style_bg_color(m2, C(th->card), 0);
  lv_obj_set_style_bg_opa(m2, LV_OPA_COVER, 0);
  lv_obj_align(m2, LV_ALIGN_BOTTOM_MID, 60, 42);

  s_halt_gain = make_label(tile, "+420m", &font_ui_34, th->ink);
  lv_obj_align(s_halt_gain, LV_ALIGN_BOTTOM_MID, -68, -78);
  lv_obj_t *gl = make_label(tile, "爬升", &font_ui_20, th->muted);
  lv_obj_align(gl, LV_ALIGN_BOTTOM_MID, -68, -48);

  s_halt_dist = make_label(tile, "6.4km", &font_ui_34, th->ink);
  lv_obj_align(s_halt_dist, LV_ALIGN_BOTTOM_MID, 68, -78);
  lv_obj_t *dl = make_label(tile, "里程", &font_ui_20, th->muted);
  lv_obj_align(dl, LV_ALIGN_BOTTOM_MID, 68, -48);
}

// ============================================================================
// HIKE TILE 4: EMERGENCY SOS (Giant Ø148 button + full red Morse active state)
// ============================================================================
static void set_sos_active(bool on) {
  s_sos_active = on;
  s_sos_morse_idx = 0;
  s_sos_next_ms = 0;
  s_sos_light_on = false;
  if (!s_sos_tile) return;
  theme_t th = get_theme();
  if (on) {
    lv_obj_set_style_bg_color(s_sos_tile, C(0xB82A24), 0);
    lv_obj_add_flag(s_sos_std_pane, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_sos_act_pane, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_set_style_bg_color(s_sos_tile, C(th.bg), 0);
    lv_obj_remove_flag(s_sos_std_pane, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sos_act_pane, LV_OBJ_FLAG_HIDDEN);
  }
}

static void on_sos_start(lv_event_t *e) { (void)e; audio_play(SFX_WARN); set_sos_active(true); }
static void on_sos_stop(lv_event_t *e)  { (void)e; audio_play(SFX_BACK); set_sos_active(false); }

static void build_hike_sos_tile(lv_obj_t *tile, const theme_t *th) {
  s_sos_tile = tile;
  lv_obj_set_style_bg_color(tile, C(th->bg), 0);
  lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);

  // Standby pane
  s_sos_std_pane = lv_obj_create(tile);
  style_clean(s_sos_std_pane);
  lv_obj_set_size(s_sos_std_pane, LCD_H_RES, LCD_V_RES);

  s_sos_coord = make_label(s_sos_std_pane, "GPS 定位中", &font_ui_26, th->muted);
  lv_obj_align(s_sos_coord, LV_ALIGN_TOP_MID, 0, 74);

  lv_obj_t *btn = make_pill_btn(s_sos_std_pane, "SOS", 148, 148, th->accent, 0xFFFFFF, 0, &font_rubik_54, on_sos_start, NULL);
  lv_obj_align(btn, LV_ALIGN_CENTER, 0, 4);

  lv_obj_t *ht = make_label(s_sos_std_pane, "点击或长按 BOOT 10秒呼救", &font_ui_20, th->muted);
  lv_obj_align(ht, LV_ALIGN_BOTTOM_MID, 0, -64);

  // Active full-red Morse SOS pane
  s_sos_act_pane = lv_obj_create(tile);
  style_clean(s_sos_act_pane);
  lv_obj_set_size(s_sos_act_pane, LCD_H_RES, LCD_V_RES);

  s_sos_bar = lv_obj_create(s_sos_act_pane);
  style_clean(s_sos_bar);
  lv_obj_set_size(s_sos_bar, 180, 20);
  lv_obj_set_style_radius(s_sos_bar, 10, 0);
  lv_obj_set_style_bg_color(s_sos_bar, C(0xFFFFFF), 0);
  lv_obj_set_style_bg_opa(s_sos_bar, LV_OPA_COVER, 0);
  lv_obj_align(s_sos_bar, LV_ALIGN_TOP_MID, 0, 72);

  lv_obj_t *st = make_label(s_sos_act_pane, "正在发出求救信号", &font_ui_26, 0xF5EFE6);
  lv_obj_align(st, LV_ALIGN_TOP_MID, 0, 108);

  lv_obj_t *stop_btn = make_pill_btn(s_sos_act_pane, "停止", 148, 148, 0xF3EFE6, 0xB82A24, 0, &font_ui_34, on_sos_stop, NULL);
  lv_obj_align(stop_btn, LV_ALIGN_CENTER, 0, 44);

  set_sos_active(s_sos_active);
}

// ============================================================================
// SHARED SETTINGS TILE (Safe-Area Top Pill y=64 + Unboxed 3-Row Hairline List)
// ============================================================================
typedef enum {
  ACT_MODE = 1, ACT_BLE, ACT_CAR_SKIN, ACT_HIKE_THEME, ACT_DEMO,
  ACT_BRIGHT, ACT_VOL, ACT_RPM_MAX, ACT_GPX, ACT_OFF_ALERT,
  ACT_CLK_ADJ, ACT_HW_TEST, ACT_REBOOT, ACT_POWEROFF
} set_act_t;

static void refresh_settings_values(void) {
  static const char *kSkin[3]  = { "徕卡红", "博朗橙", "极简白" };
  static const char *kBrt[4]   = { "100%", "75%", "45%", "20%" };
  static const char *kVol[4]   = { "静音", "低", "中", "高" };
  static const char *kRpm[3]   = { "8000", "7000", "6000" };

  if (s_set_pill_lbl) {
    char pbuf[48];
    const char *tag = (g_cfg.app_mode == 0)
      ? (g_obd.live_obd ? "OBD" : "演示")
      : (g_cfg.hike_gpx_log ? "GPX" : "徒步");
    snprintf(pbuf, sizeof(pbuf), "%s · GPS%d · %s%d%%",
             tag, g_hw.gps_sats, g_hw.charging ? "+" : "", g_hw.bat_pct);
    lv_label_set_text(s_set_pill_lbl, pbuf);
  }

  if (g_cfg.app_mode == 0) {
    if (s_set_val[0]) lv_label_set_text(s_set_val[0], "车载 OBD");
    if (s_set_val[1]) lv_label_set_text(s_set_val[1], g_obd.live_obd ? ble_obd_get_peer_name() : "去配对");
    if (s_set_val[2]) lv_label_set_text(s_set_val[2], kSkin[g_cfg.car_skin % 3]);
    if (s_set_val[3]) lv_label_set_text(s_set_val[3], g_cfg.demo_mode ? "开启" : "关闭");
    if (s_set_val[4]) lv_label_set_text(s_set_val[4], kBrt[g_cfg.bright_idx & 3]);
    if (s_set_val[5]) lv_label_set_text(s_set_val[5], kVol[g_cfg.volume & 3]);
    if (s_set_val[6]) lv_label_set_text(s_set_val[6], kRpm[g_cfg.rpm_scale_idx % 3]);
  } else {
    if (s_set_val[0]) lv_label_set_text(s_set_val[0], "户外徒步");
    if (s_set_val[1]) lv_label_set_text(s_set_val[1], g_cfg.hike_theme == 0 ? "日光纸感" : "夜间柔炭");
    if (s_set_val[2]) lv_label_set_text(s_set_val[2], g_cfg.hike_gpx_log ? "开启" : "关闭");
    if (s_set_val[3]) lv_label_set_text(s_set_val[3], g_cfg.hike_off_alert ? "开启" : "关闭");
    if (s_set_val[4]) lv_label_set_text(s_set_val[4], kBrt[g_cfg.bright_idx & 3]);
    if (s_set_val[5]) lv_label_set_text(s_set_val[5], kVol[g_cfg.volume & 3]);
  }
}

static void on_setting_tap(lv_event_t *e) {
  set_act_t act = (set_act_t)(intptr_t)lv_event_get_user_data(e);
  audio_play(SFX_TAP);
  switch (act) {
    case ACT_MODE:
      g_cfg.app_mode = (uint8_t)(g_cfg.app_mode ? 0 : 1);
      cfg_save();
      rebuild_ui();
      return;
    case ACT_BLE:
      open_ble_modal();
      return;
    case ACT_CAR_SKIN:
      g_cfg.car_skin = (uint8_t)((g_cfg.car_skin + 1) % 3);
      cfg_save();
      rebuild_ui();
      return;
    case ACT_HIKE_THEME:
      g_cfg.hike_theme = (uint8_t)(g_cfg.hike_theme ? 0 : 1);
      cfg_save();
      rebuild_ui();
      return;
    case ACT_DEMO:
      g_cfg.demo_mode = !g_cfg.demo_mode;
      cfg_save();
      break;
    case ACT_BRIGHT:
      g_cfg.bright_idx = (uint8_t)((g_cfg.bright_idx + 1) & 3);
      display_set_brightness(hw_brightness_val());
      cfg_save();
      break;
    case ACT_VOL:
      g_cfg.volume = (uint8_t)((g_cfg.volume + 1) & 3);
      cfg_save();
      audio_play(SFX_OK);
      break;
    case ACT_RPM_MAX:
      g_cfg.rpm_scale_idx = (uint8_t)((g_cfg.rpm_scale_idx + 1) % 3);
      cfg_save();
      rebuild_ui();
      return;
    case ACT_GPX:
      g_cfg.hike_gpx_log = !g_cfg.hike_gpx_log;
      cfg_save();
      break;
    case ACT_OFF_ALERT:
      g_cfg.hike_off_alert = !g_cfg.hike_off_alert;
      cfg_save();
      break;
    case ACT_CLK_ADJ:
      hw_adjust_clock_minutes(5);
      show_toast("时间已 +5 分", 1000);
      break;
    case ACT_HW_TEST:
      open_hw_modal();
      return;
    case ACT_REBOOT:
      show_toast("正在重启...", 800);
      hw_restart();
      return;
    case ACT_POWEROFF:
      show_toast("正在关机...", 800);
      hw_power_off();
      return;
  }
  refresh_settings_values();
}

static void build_settings_tile(lv_obj_t *tile, const theme_t *th) {
  memset(s_set_val, 0, sizeof(s_set_val));
  // Safe-area top status pill: width 244px at y=52..90 -> chord at y=52 is 293px -> >=24px margin each side!
  s_set_pill_lbl = make_safe_top_pill(tile, "OBD · GPS0 · 100%", th, 244);
  lv_obj_t *list = make_hairline_list(tile);

  if (g_cfg.app_mode == 0) {
    s_set_val[0] = add_hairline_row(list, "模式切换", "车载 OBD", th, on_setting_tap, (void *)ACT_MODE);
    s_set_val[1] = add_hairline_row(list, "蓝牙",     "去配对",   th, on_setting_tap, (void *)ACT_BLE);
    s_set_val[2] = add_hairline_row(list, "配色皮肤", "徕卡红",   th, on_setting_tap, (void *)ACT_CAR_SKIN);
    s_set_val[3] = add_hairline_row(list, "模拟试驾", "开启",     th, on_setting_tap, (void *)ACT_DEMO);
    s_set_val[4] = add_hairline_row(list, "屏幕亮度", "100%",     th, on_setting_tap, (void *)ACT_BRIGHT);
    s_set_val[5] = add_hairline_row(list, "提示音效", "中",       th, on_setting_tap, (void *)ACT_VOL);
    s_set_val[6] = add_hairline_row(list, "转速量程", "7000",     th, on_setting_tap, (void *)ACT_RPM_MAX);
    s_set_val[7] = add_hairline_row(list, "手动校时", "+5分",     th, on_setting_tap, (void *)ACT_CLK_ADJ);
    s_set_val[8] = add_hairline_row(list, "硬件自检", "查看",     th, on_setting_tap, (void *)ACT_HW_TEST);
    s_set_val[9] = add_hairline_row(list, "重启设备", "执行",     th, on_setting_tap, (void *)ACT_REBOOT);
    s_set_val[10]= add_hairline_row(list, "安全关机", "执行",     th, on_setting_tap, (void *)ACT_POWEROFF);
  } else {
    s_set_val[0] = add_hairline_row(list, "模式切换", "户外徒步", th, on_setting_tap, (void *)ACT_MODE);
    s_set_val[1] = add_hairline_row(list, "画面配色", "日光纸感", th, on_setting_tap, (void *)ACT_HIKE_THEME);
    s_set_val[2] = add_hairline_row(list, "轨迹记录", "开启",     th, on_setting_tap, (void *)ACT_GPX);
    s_set_val[3] = add_hairline_row(list, "偏航提醒", "开启",     th, on_setting_tap, (void *)ACT_OFF_ALERT);
    s_set_val[4] = add_hairline_row(list, "屏幕亮度", "100%",     th, on_setting_tap, (void *)ACT_BRIGHT);
    s_set_val[5] = add_hairline_row(list, "提示音效", "中",       th, on_setting_tap, (void *)ACT_VOL);
    s_set_val[6] = add_hairline_row(list, "硬件自检", "查看",     th, on_setting_tap, (void *)ACT_HW_TEST);
    s_set_val[7] = add_hairline_row(list, "重启设备", "执行",     th, on_setting_tap, (void *)ACT_REBOOT);
    s_set_val[8] = add_hairline_row(list, "安全关机", "执行",     th, on_setting_tap, (void *)ACT_POWEROFF);
  }
  refresh_settings_values();
}

// ============================================================================
// REBUILD ENTIRE MODE TILEVIEW CLEANLY
// ============================================================================
static void clear_widget_ptrs(void) {
  memset(s_cc_wrap, 0, sizeof(s_cc_wrap));
  memset(s_hc_wrap, 0, sizeof(s_hc_wrap));
  memset(s_drag_pane, 0, sizeof(s_drag_pane));
  memset(s_drag_dot, 0, sizeof(s_drag_dot));
  memset(s_diag_val, 0, sizeof(s_diag_val));
  memset(s_set_val, 0, sizeof(s_set_val));
  s_dig_arc = s_dig_spd = s_dig_gear = NULL;
  s_ana_needle = s_ana_spd = s_ana_gear = NULL;
  s_ring_outer = s_ring_inner = s_ring_rpm = s_ring_alert = NULL;
  s_sw_arc = s_sw_reset_arc = s_sw_time = s_sw_sub = s_sw_btn_icon = NULL;
  s_g_vec = s_g_dot = s_g_cur = s_g_peak = NULL;
  s_set_pill_lbl = NULL;
  s_hnav_top_lbl = s_hnav_next_title = s_hnav_next_dist = NULL;
  s_halt_val = s_halt_gain = s_halt_dist = NULL;
  s_sos_tile = s_sos_std_pane = s_sos_act_pane = s_sos_coord = s_sos_bar = NULL;
}

static void rebuild_ui(void) {
  close_modal();
  clear_widget_ptrs();
  if (s_tv) {
    lv_obj_delete(s_tv);
    s_tv = NULL;
  }

  theme_t th = get_theme();
  lv_obj_set_style_bg_color(s_root, C(th.bg), 0);
  lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);

  s_tv = lv_tileview_create(s_root);
  style_clean(s_tv);
  lv_obj_set_size(s_tv, LCD_H_RES, LCD_V_RES);
  lv_obj_set_style_bg_color(s_tv, C(th.bg), 0);
  lv_obj_set_style_bg_opa(s_tv, LV_OPA_COVER, 0);

  if (g_cfg.app_mode == 0) {
    // 9 Car OBD Tiles
    build_car_clock_tile   (lv_tileview_add_tile(s_tv, 0, 0, LV_DIR_HOR), &th);
    build_car_digital_tile (lv_tileview_add_tile(s_tv, 1, 0, LV_DIR_HOR), &th);
    build_car_analog_tile  (lv_tileview_add_tile(s_tv, 2, 0, LV_DIR_HOR), &th);
    build_car_ring_tile    (lv_tileview_add_tile(s_tv, 3, 0, LV_DIR_HOR), &th);
    build_car_drag_tile    (lv_tileview_add_tile(s_tv, 4, 0, LV_DIR_HOR), &th);
    build_stopwatch_tile   (lv_tileview_add_tile(s_tv, 5, 0, LV_DIR_HOR), &th);
    build_car_gmeter_tile  (lv_tileview_add_tile(s_tv, 6, 0, LV_DIR_HOR), &th);
    build_car_diag_tile    (lv_tileview_add_tile(s_tv, 7, 0, LV_DIR_HOR), &th);
    build_settings_tile    (lv_tileview_add_tile(s_tv, 8, 0, LV_DIR_HOR), &th);
  } else {
    // 6 Outdoor Hike Tiles
    build_hike_clock_tile  (lv_tileview_add_tile(s_tv, 0, 0, LV_DIR_HOR), &th);
    build_hike_nav_tile    (lv_tileview_add_tile(s_tv, 1, 0, LV_DIR_HOR), &th);
    build_hike_alt_tile    (lv_tileview_add_tile(s_tv, 2, 0, LV_DIR_HOR), &th);
    build_stopwatch_tile   (lv_tileview_add_tile(s_tv, 3, 0, LV_DIR_HOR), &th);
    build_hike_sos_tile    (lv_tileview_add_tile(s_tv, 4, 0, LV_DIR_HOR), &th);
    build_settings_tile    (lv_tileview_add_tile(s_tv, 5, 0, LV_DIR_HOR), &th);
  }

  if (s_toast) lv_obj_move_foreground(s_toast);
}

// ============================================================================
// 30Hz REAL-TIME UI & TELEMETRY TICK (Runs safely inside LVGL Core 1 task!)
// ============================================================================
static void ui_tick_cb(lv_timer_t *timer) {
  (void)timer;
  static int64_t s_last_us = 0;
  int64_t now_us = esp_timer_get_time();
  int64_t now_ms = now_us / 1000;
  float dt = (s_last_us == 0) ? 0.033f : (float)(now_us - s_last_us) / 1e6f;
  if (dt > 0.12f) dt = 0.033f;
  s_last_us = now_us;

  // 1. Toast auto-hide
  if (s_toast && !lv_obj_has_flag(s_toast, LV_OBJ_FLAG_HIDDEN) && now_ms > s_toast_until_ms) {
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
  }

  // 2. PWR short press -> Screen sleep / wake
  if (hw_poll_pwr_short_press()) {
    s_screen_sleep = !s_screen_sleep;
    display_set_sleep(s_screen_sleep);
    if (!s_screen_sleep) audio_play(SFX_TAP);
  }

  // 3. BOOT physical button (short: waypoint / shift; 5s: trackback; 10s: SOS!)
  bool boot_down = (gpio_get_level(BOOT_BTN_IO) == 0);
  if (boot_down) {
    if (!s_boot_was_down) {
      s_boot_press_ms = (int)now_ms;
      s_boot_5s_fired = false;
      s_boot_10s_fired = false;
    } else {
      int held = (int)now_ms - s_boot_press_ms;
      if (held >= 5000 && !s_boot_5s_fired && g_cfg.app_mode == 1) {
        s_boot_5s_fired = true;
        s_hike_trackback = !s_hike_trackback;
        audio_play(SFX_WARN);
        show_toast(s_hike_trackback ? "已开启原路返回" : "已取消原路返回", 1800);
      }
      if (held >= 10000 && !s_boot_10s_fired) {
        s_boot_10s_fired = true;
        if (g_cfg.app_mode != 1) { g_cfg.app_mode = 1; rebuild_ui(); }
        lv_tileview_set_tile_by_index(s_tv, 4, 0, LV_ANIM_OFF);
        set_sos_active(true);
        audio_play(SFX_WARN);
      }
    }
  } else if (s_boot_was_down) {
    int held = (int)now_ms - s_boot_press_ms;
    if (held > 40 && held < 1200) {
      if (g_cfg.app_mode == 1) {
        s_hike_waypoints++;
        audio_play(SFX_OK);
        show_toast("已记下路点", 1400);
      } else if (s_drag_step == DRAG_RUN) {
        drag_trigger_shift();
      }
    }
  }
  s_boot_was_down = boot_down;
  if (s_screen_sleep) return;

  theme_t th = get_theme();

  // 4. Drag physics (0-120 km/h)
  bool drag_active = (g_cfg.app_mode == 0 && s_drag_step == DRAG_RUN);
  if (drag_active) {
    if (!s_drag_launched) {
      s_drag_f1_timer += dt;
      int want = (int)(s_drag_f1_timer / 0.85f) + 1; // F1 realistic light cadence
      if (want > s_drag_f1_lights && s_drag_f1_lights < 5) {
        s_drag_f1_lights = want;
        if (s_drag_dot[s_drag_f1_lights - 1]) {
          lv_obj_set_style_bg_color(s_drag_dot[s_drag_f1_lights - 1], C(th.accent), 0);
        }
        audio_play(SFX_F1_LIGHT);
      }
      if (s_drag_f1_timer >= 5.15f) {
        s_drag_launched = true;
        if (s_drag_gantry) lv_obj_add_flag(s_drag_gantry, LV_OBJ_FLAG_HIDDEN);
        audio_play(SFX_F1_GO);
      }
    } else {
      s_drag_elapsed += dt;
      if (g_obd.live_obd) {
        s_drag_spd = g_obd.speed;
        s_drag_rpm = g_obd.rpm;
        s_drag_gear = g_obd.gear;
      } else {
        float accel = (s_drag_gear == 1) ? 20.5f : (s_drag_gear == 2 ? 15.8f : 12.2f);
        s_drag_spd += accel * dt;
        static const float kR[6] = { 0, 128.0f, 82.0f, 58.0f, 44.0f, 34.0f };
        float target_r = 1600.0f + s_drag_spd * kR[s_drag_gear];
        s_drag_rpm += (target_r - s_drag_rpm) * fminf(1.0f, dt * 11.0f);
        int max_r = rpm_scale_max();
        if (s_drag_rpm > (float)max_r * 0.89f && s_drag_gear < 4) {
          drag_trigger_shift(); // Auto shift right in green zone during demo
        }
      }
      if (s_drag_t100 == 0.0f && s_drag_spd >= 100.0f) s_drag_t100 = s_drag_elapsed;
      if (s_drag_spd >= 120.0f) {
        s_drag_t120 = s_drag_elapsed;
        if (s_drag_t100 == 0.0f) s_drag_t100 = s_drag_elapsed * 0.78f;
        if (s_drag_t100 < g_cfg.pb100 || g_cfg.pb100 <= 0.1f) {
          g_cfg.pb100 = s_drag_t100;
          cfg_save();
        }
        char b1[24], b2[48];
        snprintf(b1, sizeof(b1), "%.2fs", s_drag_t100);
        snprintf(b2, sizeof(b2), "0-120 %.2fs · 最佳 %.2fs", s_drag_t120, g_cfg.pb100);
        if (s_drag_res_100) lv_label_set_text(s_drag_res_100, b1);
        if (s_drag_res_sub) lv_label_set_text(s_drag_res_sub, b2);
        audio_play(SFX_FINISH);
        set_drag_step(DRAG_DONE);
      }
    }
    if (s_drag_time_lbl) {
      char tb[16]; snprintf(tb, sizeof(tb), "%.2f", s_drag_elapsed);
      lv_label_set_text(s_drag_time_lbl, tb);
    }
    if (s_drag_gear_lbl) lv_label_set_text_fmt(s_drag_gear_lbl, "G%d", s_drag_gear);
    if (s_drag_spd_lbl)  lv_label_set_text_fmt(s_drag_spd_lbl, "%d", (int)(s_drag_spd + 0.5f));
    if (s_drag_bar)      lv_bar_set_value(s_drag_bar, (int)s_drag_spd, LV_ANIM_OFF);
    if (s_drag_callout_lbl && s_drag_callout_until > 0 && now_ms > s_drag_callout_until) {
      lv_label_set_text(s_drag_callout_lbl, "");
      s_drag_callout_until = 0;
    }
  }

  obd_demo_tick(dt, drag_active, s_drag_rpm, s_drag_spd, s_drag_gear);

  // 5. Local RTC Time
  int yr, mo, dy, wd, hr, mn, sc;
  hw_get_local_time(&yr, &mo, &dy, &wd, &hr, &mn, &sc);
  static const char *kWdayEn[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
  static const char *kMonEn[12] = { "JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC" };
  static const char *kWdayCn[7] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };

  // 6. Update Stopwatch (both modes)
  if (s_sw_time && s_sw_arc) {
    if (s_sw_pressing && !s_sw_did_reset) {
      int64_t held = now_ms - s_sw_press_start_ms;
      if (held > 220) {
        int pct = (int)((held - 220) * 100 / 980);
        if (pct >= 100) {
          s_sw_did_reset = true;
          s_sw_running = false;
          s_sw_accum_ms = 0;
          lv_arc_set_value(s_sw_reset_arc, 0);
          audio_play(SFX_BACK);
          show_toast("秒表已归零", 900);
        } else {
          lv_arc_set_value(s_sw_reset_arc, pct);
        }
      }
    }
    uint32_t tot_ms = s_sw_accum_ms + (s_sw_running ? (uint32_t)((now_us - s_sw_start_us) / 1000) : 0);
    uint32_t mm = (tot_ms / 60000) % 100;
    uint32_t ss = (tot_ms / 1000) % 60;
    uint32_t ds = (tot_ms / 100) % 10;
    char swb[16];
    snprintf(swb, sizeof(swb), "%02lu:%02lu.%lu", (unsigned long)mm, (unsigned long)ss, (unsigned long)ds);
    lv_label_set_text(s_sw_time, swb);
    lv_arc_set_value(s_sw_arc, (int)((tot_ms / 100) % 600));
    if (s_sw_btn_icon) {
      lv_obj_set_size(s_sw_btn_icon, s_sw_running ? 22 : 26, s_sw_running ? 22 : 26);
      lv_obj_set_style_radius(s_sw_btn_icon, s_sw_running ? 4 : 13, 0);
      lv_obj_set_style_bg_color(s_sw_btn_icon, C(s_sw_running ? th.ink : th.accent), 0);
      lv_obj_center(s_sw_btn_icon);
    }
  }

  // 7. Mode-specific live gauge updates
  if (g_cfg.app_mode == 0) {
    // Car Clocks
    if (s_cc_bold_h) {
      lv_label_set_text_fmt(s_cc_bold_h, "%02d", hr);
      lv_label_set_text_fmt(s_cc_bold_m, "%02d", mn);
      char db[24];
      snprintf(db, sizeof(db), "%s %02d %s", kWdayEn[wd % 7], dy, kMonEn[(mo - 1) % 12]);
      lv_label_set_text(s_cc_bold_date, db);
    }
    if (s_cc_braun_h) {
      lv_label_set_text_fmt(s_cc_braun_date, "%02d", dy);
      float h_deg = ((hr % 12) + mn / 60.0f) * 30.0f;
      float m_deg = (mn + sc / 60.0f) * 6.0f;
      float s_deg = sc * 6.0f;
      set_clock_hand(s_cc_braun_h, s_braun_h_pts, 233, 233, h_deg, 112, 22);
      set_clock_hand(s_cc_braun_m, s_braun_m_pts, 233, 233, m_deg, 162, 26);
      set_clock_hand(s_cc_braun_s, s_braun_s_pts, 233, 233, s_deg, 174, 34);
    }
    if (s_cc_vig_h) {
      lv_label_set_text_fmt(s_cc_vig_h, "%02d", hr);
      lv_label_set_text_fmt(s_cc_vig_m, "%02d", mn);
      char vb[28];
      snprintf(vb, sizeof(vb), "%s · %02d %s", kWdayEn[wd % 7], dy, kMonEn[(mo - 1) % 12]);
      lv_label_set_text(s_cc_vig_date, vb);
    }

    int max_r = rpm_scale_max();
    float rpm_frac = fminf(1.0f, fmaxf(0.0f, g_obd.rpm / (float)max_r));
    uint32_t dyn_col = (rpm_frac > 0.85f) ? th.accent : (rpm_frac > 0.55f ? th.green : th.ink);

    // Digital Dash
    if (s_dig_arc) {
      lv_arc_set_value(s_dig_arc, (int)g_obd.rpm);
      lv_obj_set_style_arc_color(s_dig_arc, C(dyn_col), LV_PART_INDICATOR);
      lv_label_set_text_fmt(s_dig_spd, "%d", (int)(g_obd.speed + 0.5f));
      if (g_obd.gear > 0) lv_label_set_text_fmt(s_dig_gear, "G%d", g_obd.gear);
      else                lv_label_set_text(s_dig_gear, "N");
    }

    // Analog Tach
    if (s_ana_needle) {
      float deg = 135.0f + 270.0f * rpm_frac;
      set_clock_hand(s_ana_needle, s_ana_pts, 233, 233, deg + 90.0f, 178, 30);
      lv_label_set_text_fmt(s_ana_spd, "%d", (int)(g_obd.speed + 0.5f));
      if (g_obd.gear > 0) lv_label_set_text_fmt(s_ana_gear, "G%d · KM/H", g_obd.gear);
      else                lv_label_set_text(s_ana_gear, "N · KM/H");
    }

    // Dual-Ring Tach
    if (s_ring_inner) {
      lv_arc_set_value(s_ring_inner, (int)g_obd.rpm);
      lv_obj_set_style_arc_color(s_ring_outer, C(dyn_col), LV_PART_MAIN);
      lv_obj_set_style_arc_color(s_ring_outer, C(dyn_col), LV_PART_INDICATOR);
      lv_obj_set_style_arc_color(s_ring_inner, C(rpm_frac > 0.85f ? th.accent : th.amber), LV_PART_INDICATOR);
      lv_label_set_text_fmt(s_ring_rpm, "%d", ((int)g_obd.rpm / 10) * 10);
      if (rpm_frac > 0.85f) lv_obj_remove_flag(s_ring_alert, LV_OBJ_FLAG_HIDDEN);
      else                  lv_obj_add_flag(s_ring_alert, LV_OBJ_FLAG_HIDDEN);
    }

    // G-Meter
    if (s_g_vec && s_g_dot) {
      float gx = fmaxf(-1.5f, fminf(1.5f, g_hw.lat_g));
      float gy = fmaxf(-1.5f, fminf(1.5f, g_hw.long_g));
      float px = 233.0f + (gx / 1.5f) * 116.0f;
      float py = 194.0f + (gy / 1.5f) * 116.0f;
      s_g_pts[0].x = 233.0f; s_g_pts[0].y = 194.0f;
      s_g_pts[1].x = px;     s_g_pts[1].y = py;
      lv_line_set_points(s_g_vec, s_g_pts, 2);
      lv_obj_set_pos(s_g_dot, (int)px - 11, (int)py - 11);
      float cur = sqrtf(g_hw.lat_g * g_hw.lat_g + g_hw.long_g * g_hw.long_g);
      char gb[16];
      snprintf(gb, sizeof(gb), "%.2f", cur); lv_label_set_text(s_g_cur, gb);
      snprintf(gb, sizeof(gb), "%.2f", g_hw.peak_g); lv_label_set_text(s_g_peak, gb);
    }

    // Diagnostics (1 Hz)
    static int64_t s_diag_ms = 0;
    if (s_diag_val[0] && now_ms - s_diag_ms >= 500) {
      s_diag_ms = now_ms;
      char b[24];
      snprintf(b, sizeof(b), "%.0f°C", g_obd.coolant);   lv_label_set_text(s_diag_val[0], b);
      snprintf(b, sizeof(b), "%.0f°C", g_obd.oil_temp);  lv_label_set_text(s_diag_val[1], b);
      snprintf(b, sizeof(b), "%.0f°C", g_obd.intake);    lv_label_set_text(s_diag_val[2], b);
      snprintf(b, sizeof(b), "%.1fV",  g_obd.voltage);   lv_label_set_text(s_diag_val[3], b);
      snprintf(b, sizeof(b), "%.0f%%", g_obd.load);      lv_label_set_text(s_diag_val[4], b);
      snprintf(b, sizeof(b), "%.0f%%", g_obd.throttle);  lv_label_set_text(s_diag_val[5], b);
      snprintf(b, sizeof(b), "%.1f°",  g_obd.timing);    lv_label_set_text(s_diag_val[6], b);
      snprintf(b, sizeof(b), "%.1f",   g_obd.afr);       lv_label_set_text(s_diag_val[7], b);
      snprintf(b, sizeof(b), "%.1fg/s",g_obd.maf);       lv_label_set_text(s_diag_val[8], b);
      snprintf(b, sizeof(b), "%.1fL",  g_obd.fuel_rate); lv_label_set_text(s_diag_val[9], b);
      snprintf(b, sizeof(b), "%+.1f%%",g_obd.fuel_st);   lv_label_set_text(s_diag_val[10], b);
      if (g_obd.dtc_count == 0) lv_label_set_text(s_diag_val[11], "无故障码");
      else { snprintf(b, sizeof(b), "%d 条·清码", g_obd.dtc_count); lv_label_set_text(s_diag_val[11], b); }
    }
  } else {
    // Outdoor Hike Clocks
    char dcn[32], tstr[12];
    snprintf(dcn, sizeof(dcn), "%d月%d日 · %s", mo, dy, kWdayCn[wd % 7]);
    snprintf(tstr, sizeof(tstr), "%02d:%02d", hr, mn);

    if (s_hc_muji_h) {
      lv_label_set_text(s_hc_muji_date, dcn);
      set_clock_hand(s_hc_muji_h, s_muji_h_pts, 233, 233, ((hr % 12) + mn / 60.0f) * 30.0f, 108, 20);
      set_clock_hand(s_hc_muji_m, s_muji_m_pts, 233, 233, (mn + sc / 60.0f) * 6.0f, 158, 24);
      set_clock_hand(s_hc_muji_s, s_muji_s_pts, 233, 233, sc * 6.0f, 174, 34);
    }
    if (s_hc_nit_time) {
      lv_label_set_text(s_hc_nit_date, dcn);
      lv_label_set_text(s_hc_nit_time, tstr);
    }
    if (s_hc_ikea_time) {
      lv_label_set_text(s_hc_ikea_date, dcn);
      lv_label_set_text(s_hc_ikea_time, tstr);
      int mins = hr * 60 + mn;
      lv_arc_set_value(s_hc_ikea_arc, mins);
      float ang = (180.0f + 360.0f * (float)mins / 1440.0f) * (float)(M_PI / 180.0);
      int sx = (int)(233.0f + cosf(ang) * 208.0f);
      int sy = (int)(233.0f + sinf(ang) * 208.0f);
      lv_obj_set_pos(s_hc_ikea_sun, sx - 11, sy - 11);
    }

    // Hike Nav & Alt
    if (s_hnav_top_lbl) {
      lv_label_set_text_fmt(s_hnav_top_lbl, "%s · %d路点", s_hike_trackback ? "原路返回" : "轨迹中", s_hike_waypoints);
      lv_label_set_text(s_hnav_next_title, s_hike_trackback ? "返航 · 停车点" : "下一站 · 垭口");
    }
    if (s_halt_val) {
      int alt = g_hw.gps_fix ? (int)g_hw.alt_m : 1280;
      lv_label_set_text_fmt(s_halt_val, "%dm", alt);
    }

    // Hike SOS Morse Engine (... --- ...)
    if (s_sos_coord) {
      if (g_hw.gps_fix) {
        char cb[40];
        snprintf(cb, sizeof(cb), "%.4f°N %.4f°E", g_hw.lat, g_hw.lon);
        lv_label_set_text(s_sos_coord, cb);
      } else {
        lv_label_set_text_fmt(s_sos_coord, "GPS 搜索中 (%d星)", g_hw.gps_sats);
      }
    }
    if (s_sos_active && now_ms >= s_sos_next_ms) {
      // 9 elements: 3 dots, 3 dashes, 3 dots + pause
      static const uint8_t kIsDash[9] = { 0,0,0, 1,1,1, 0,0,0 };
      if (!s_sos_light_on) {
        bool dash = kIsDash[s_sos_morse_idx] != 0;
        s_sos_light_on = true;
        if (s_sos_bar) lv_obj_set_style_bg_opa(s_sos_bar, LV_OPA_COVER, 0);
        audio_play(dash ? SFX_SOS_DASH : SFX_SOS_DOT);
        s_sos_next_ms = now_ms + (dash ? 420 : 180);
      } else {
        s_sos_light_on = false;
        if (s_sos_bar) lv_obj_set_style_bg_opa(s_sos_bar, LV_OPA_20, 0);
        s_sos_morse_idx++;
        if (s_sos_morse_idx >= 9) {
          s_sos_morse_idx = 0;
          s_sos_next_ms = now_ms + 900;
        } else {
          s_sos_next_ms = now_ms + 180;
        }
      }
    }
  }

  // 8. Refresh status pills & open modals (~1 Hz)
  static int64_t s_slow_ms = 0;
  if (now_ms - s_slow_ms >= 900) {
    s_slow_ms = now_ms;
    refresh_settings_values();
    if (s_hw_modal_open) update_hw_modal_text();
  }
  if (s_ble_modal_open && now_ms - s_ble_modal_refresh_ms >= 1000) {
    s_ble_modal_refresh_ms = now_ms;
    refresh_ble_modal_list();
  }
}

void ui_app_init(lv_display_t *disp) {
  (void)disp;
  s_root = lv_screen_active();
  style_clean(s_root);
  lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  // Floating safe-area toast banner
  s_toast = lv_obj_create(s_root);
  style_clean(s_toast);
  lv_obj_set_size(s_toast, 260, 48);
  lv_obj_set_style_radius(s_toast, 24, 0);
  lv_obj_set_style_bg_color(s_toast, C(0x1C1F26), 0);
  lv_obj_set_style_bg_opa(s_toast, LV_OPA_90, 0);
  lv_obj_set_style_border_width(s_toast, 1, 0);
  lv_obj_set_style_border_color(s_toast, C(0x454A58), 0);
  lv_obj_align(s_toast, LV_ALIGN_TOP_MID, 0, 54);
  lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
  s_toast_lbl = make_label(s_toast, "", &font_ui_26, 0xFFFFFF);
  lv_obj_center(s_toast_lbl);

  rebuild_ui();
  lv_timer_create(ui_tick_cb, 33, NULL); // Smooth ~30Hz telemetry + 60Hz LVGL swipe animations
}
