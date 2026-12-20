#include "ble_obd.h"
#include "hw_bsp.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_obd";

obd_data_t g_obd = {
  .rpm = 820.0f, .speed = 0.0f, .gear = 1, .throttle = 14.0f,
  .coolant = 88.0f, .oil_temp = 94.0f, .intake = 31.0f, .load = 22.0f,
  .voltage = 14.1f, .fuel_st = 0.8f, .fuel_lt = -1.2f, .timing = 14.5f,
  .afr = 14.7f, .maf = 4.2f, .fuel_rate = 6.8f, .dtc_count = 0, .live_obd = false,
};

#define MAX_SCAN_DEVS 8

static volatile ble_state_t s_state = BLE_ST_IDLE;
static SemaphoreHandle_t s_ble_mux = NULL;
static ble_scan_dev_t s_devs[MAX_SCAN_DEVS];
static int s_dev_cnt = 0;

static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_tx_val_handle = 0;
static uint16_t s_rx_val_handle = 0;
static uint16_t s_rx_cccd_handle = 0;
static bool     s_nimble_synced = false;
static char     s_peer_name[24] = "未连接";

static char     s_rx_line[128];
static int      s_rx_pos = 0;
static volatile bool s_prompt_ready = false;
static volatile bool s_elm_inited = false;
static volatile bool s_clear_dtc_req = false;

static bool is_likely_obd_name(const char *n) {
  if (!n || !*n) return false;
  char up[32];
  size_t i = 0;
  for (; i < sizeof(up) - 1 && n[i]; i++) up[i] = (char)toupper((unsigned char)n[i]);
  up[i] = '\0';
  return strstr(up, "OBD") || strstr(up, "VGATE") || strstr(up, "ICAR") ||
         strstr(up, "ELM") || strstr(up, "VLINK") || strstr(up, "CARISTA") ||
         strstr(up, "IOS-VLINK") || strstr(up, "ANDROID-VLINK");
}

static void fmt_mac(const uint8_t val[6], char out[18]) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
           val[5], val[4], val[3], val[2], val[1], val[0]);
}

static void parse_elm_response(const char *resp) {
  // Strip spaces & parse Mode 01 replies (e.g. "41 0C 0B B8")
  char clean[96];
  int k = 0;
  for (int i = 0; resp[i] && k < 94; i++) {
    if (isxdigit((unsigned char)resp[i])) clean[k++] = (char)toupper((unsigned char)resp[i]);
  }
  clean[k] = '\0';
  char *p = strstr(clean, "41");
  if (!p || strlen(p) < 6) return;

  unsigned int pid = 0, a = 0, b = 0;
  if (sscanf(p + 2, "%2x%2x", &pid, &a) < 2) return;
  bool has_b = (strlen(p) >= 8 && sscanf(p + 6, "%2x", &b) == 1);

  switch (pid) {
    case 0x0C: if (has_b) g_obd.rpm = (float)((a * 256u + b) / 4.0f); break;
    case 0x0D: g_obd.speed = (float)a; break;
    case 0x05: g_obd.coolant = (float)((int)a - 40); break;
    case 0x0F: g_obd.intake = (float)((int)a - 40); break;
    case 0x11: g_obd.throttle = (float)a * 100.0f / 255.0f; break;
    case 0x04: g_obd.load = (float)a * 100.0f / 255.0f; break;
    case 0x06: g_obd.fuel_st = ((float)a - 128.0f) * 100.0f / 128.0f; break;
    case 0x07: g_obd.fuel_lt = ((float)a - 128.0f) * 100.0f / 128.0f; break;
    case 0x0E: g_obd.timing = (float)a / 2.0f - 64.0f; break;
    case 0x10: if (has_b) g_obd.maf = (float)(a * 256u + b) / 100.0f; break;
    case 0x42: if (has_b) g_obd.voltage = (float)(a * 256u + b) / 1000.0f; break;
    case 0x5C: g_obd.oil_temp = (float)((int)a - 40); break;
    default: break;
  }
  if (g_obd.speed > 1.0f && g_obd.rpm > 500.0f) {
    float r = g_obd.rpm / g_obd.speed;
    if      (r > 95.0f) g_obd.gear = 1;
    else if (r > 62.0f) g_obd.gear = 2;
    else if (r > 44.0f) g_obd.gear = 3;
    else if (r > 32.0f) g_obd.gear = 4;
    else if (r > 24.0f) g_obd.gear = 5;
    else                g_obd.gear = 6;
  } else {
    g_obd.gear = (g_obd.speed < 1.0f) ? 0 : 1;
  }
}

static int on_dsc_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                     uint16_t chr_val_handle, const struct ble_gatt_dsc *dsc, void *arg) {
  (void)conn_handle; (void)chr_val_handle; (void)arg;
  if (error->status == 0 && dsc && ble_uuid_u16(&dsc->uuid.u) == 0x2902) {
    s_rx_cccd_handle = dsc->handle;
  } else if (error->status == BLE_HS_EDONE) {
    if (s_rx_cccd_handle) {
      uint8_t val[2] = {0x01, 0x00};
      ble_gattc_write_flat(conn_handle, s_rx_cccd_handle, val, 2, NULL, NULL);
    }
    if (s_tx_val_handle) {
      s_state = BLE_ST_READY;
      g_obd.live_obd = true;
      s_elm_inited = false;
      s_prompt_ready = true;
      ESP_LOGI(TAG, "OBD GATT ready tx=0x%04x rx=0x%04x", s_tx_val_handle, s_rx_val_handle);
    }
  }
  return 0;
}

static int on_chr_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                     const struct ble_gatt_chr *chr, void *arg) {
  (void)arg;
  if (error->status == 0 && chr) {
    uint16_t u16 = ble_uuid_u16(&chr->uuid.u);
    bool is_obd_tx = (u16 == 0x2AF1 || u16 == 0xFFF2 || u16 == 0xFFE1);
    bool is_obd_rx = (u16 == 0x2AF0 || u16 == 0xFFF1 || u16 == 0xFFE1);
    if ((chr->properties & (BLE_GATT_CHR_PROP_WRITE | BLE_GATT_CHR_PROP_WRITE_NO_RSP)) &&
        (is_obd_tx || s_tx_val_handle == 0)) {
      s_tx_val_handle = chr->val_handle;
    }
    if ((chr->properties & BLE_GATT_CHR_PROP_NOTIFY) && (is_obd_rx || s_rx_val_handle == 0)) {
      s_rx_val_handle = chr->val_handle;
    }
  } else if (error->status == BLE_HS_EDONE) {
    if (s_rx_val_handle) {
      ble_gattc_disc_all_dscs(conn_handle, s_rx_val_handle, s_rx_val_handle + 4, on_dsc_cb, NULL);
    } else if (s_tx_val_handle) {
      s_state = BLE_ST_READY;
      g_obd.live_obd = true;
    }
  }
  return 0;
}

static int gap_event_cb(struct ble_gap_event *ev, void *arg) {
  (void)arg;
  switch (ev->type) {
    case BLE_GAP_EVENT_DISC: {
      struct ble_hs_adv_fields f;
      if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) != 0) return 0;
      char name[24] = {0};
      if (f.name && f.name_len > 0) {
        size_t n = f.name_len < 23 ? f.name_len : 23;
        memcpy(name, f.name, n);
        name[n] = '\0';
      } else {
        return 0; // Skip unnamed beacons to keep list readable on 1.75" screen
      }
      if (xSemaphoreTake(s_ble_mux, pdMS_TO_TICKS(10)) == pdTRUE) {
        bool exists = false;
        for (int i = 0; i < s_dev_cnt; i++) {
          if (memcmp(s_devs[i].addr_val, ev->disc.addr.val, 6) == 0) {
            s_devs[i].rssi = ev->disc.rssi;
            exists = true;
            break;
          }
        }
        if (!exists && s_dev_cnt < MAX_SCAN_DEVS) {
          ble_scan_dev_t *d = &s_devs[s_dev_cnt++];
          strncpy(d->name, name, sizeof(d->name) - 1);
          memcpy(d->addr_val, ev->disc.addr.val, 6);
          d->addr_type = ev->disc.addr.type;
          fmt_mac(d->addr_val, d->addr_str);
          d->rssi = ev->disc.rssi;
          d->likely_obd = is_likely_obd_name(name);
          // Bubble likely OBD devices to the top
          if (d->likely_obd && s_dev_cnt > 1) {
            ble_scan_dev_t tmp = *d;
            for (int k = s_dev_cnt - 1; k > 0; k--) s_devs[k] = s_devs[k - 1];
            s_devs[0] = tmp;
          }
        }
        xSemaphoreGive(s_ble_mux);
      }
      return 0;
    }

    case BLE_GAP_EVENT_DISC_COMPLETE:
      if (s_state == BLE_ST_SCANNING) s_state = BLE_ST_IDLE;
      return 0;

    case BLE_GAP_EVENT_CONNECT:
      if (ev->connect.status == 0) {
        s_conn_handle = ev->connect.conn_handle;
        s_tx_val_handle = 0;
        s_rx_val_handle = 0;
        s_rx_cccd_handle = 0;
        ble_gattc_disc_all_chrs(s_conn_handle, 1, 0xFFFF, on_chr_cb, NULL);
      } else {
        s_state = BLE_ST_IDLE;
        g_obd.live_obd = false;
      }
      return 0;

    case BLE_GAP_EVENT_DISCONNECT:
      s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
      s_tx_val_handle = 0;
      s_rx_val_handle = 0;
      s_state = BLE_ST_IDLE;
      g_obd.live_obd = false;
      snprintf(s_peer_name, sizeof(s_peer_name), "未连接");
      return 0;

    case BLE_GAP_EVENT_NOTIFY_RX: {
      uint16_t len = OS_MBUF_PKTLEN(ev->notify_rx.om);
      uint8_t buf[64];
      if (len > sizeof(buf)) len = sizeof(buf);
      os_mbuf_copydata(ev->notify_rx.om, 0, len, buf);
      for (uint16_t i = 0; i < len; i++) {
        char c = (char)buf[i];
        if (c == '>') {
          s_rx_line[s_rx_pos] = '\0';
          parse_elm_response(s_rx_line);
          s_rx_pos = 0;
          s_prompt_ready = true;
        } else if (c == '\r' || c == '\n') {
          if (s_rx_pos > 0) {
            s_rx_line[s_rx_pos] = '\0';
            parse_elm_response(s_rx_line);
            s_rx_pos = 0;
          }
        } else if (s_rx_pos < (int)sizeof(s_rx_line) - 1) {
          s_rx_line[s_rx_pos++] = c;
        }
      }
      return 0;
    }

    default:
      return 0;
  }
}

static void elm_send(const char *cmd) {
  if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE || !s_tx_val_handle) return;
  s_prompt_ready = false;
  ble_gattc_write_no_rsp_flat(s_conn_handle, s_tx_val_handle, cmd, strlen(cmd));
}

static void obd_poll_task(void *arg) {
  (void)arg;
  static const char *kInitCmds[] = { "ATZ\r", "ATE0\r", "ATL0\r", "ATS0\r", "ATSP0\r" };
  static const char *kPids[]     = { "010C\r", "010D\r", "0111\r", "0105\r", "0104\r", "010F\r", "0142\r", "010E\r" };
  int init_idx = 0;
  int pid_idx = 0;
  int64_t last_tx_ms = 0;

  while (1) {
    if (s_state == BLE_ST_READY && s_tx_val_handle != 0) {
      int64_t now_ms = esp_timer_get_time() / 1000;
      if (s_prompt_ready || (now_ms - last_tx_ms) > 650) {
        if (s_clear_dtc_req) {
          s_clear_dtc_req = false;
          elm_send("04\r");
          g_obd.dtc_count = 0;
        } else if (!s_elm_inited) {
          elm_send(kInitCmds[init_idx++]);
          if (init_idx >= (int)(sizeof(kInitCmds) / sizeof(kInitCmds[0]))) {
            s_elm_inited = true;
            init_idx = 0;
          }
        } else {
          elm_send(kPids[pid_idx]);
          pid_idx = (pid_idx + 1) % (int)(sizeof(kPids) / sizeof(kPids[0]));
        }
        last_tx_ms = now_ms;
      }
    } else {
      init_idx = 0;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

static void on_nimble_sync(void) {
  s_nimble_synced = true;
  ESP_LOGI(TAG, "NimBLE synced on Core 0");
}

static void nimble_host_task(void *param) {
  (void)param;
  nimble_port_run();
  nimble_port_freertos_deinit();
}

void ble_obd_init(void) {
  s_ble_mux = xSemaphoreCreateMutex();
  if (g_cfg.obd_name[0]) {
    snprintf(s_peer_name, sizeof(s_peer_name), "%s", g_cfg.obd_name);
  }
  esp_err_t ret = nimble_port_init();
  if (ret != ESP_OK) {
    ESP_LOGW(TAG, "nimble_port_init failed (%d)", ret);
    return;
  }
  ble_hs_cfg.sync_cb = on_nimble_sync;
  ble_svc_gap_device_name_set("RoundOBD");
  nimble_port_freertos_init(nimble_host_task);
  xTaskCreatePinnedToCore(obd_poll_task, "obd_poll", 3072, NULL, 2, NULL, 0);
}

ble_state_t ble_obd_get_state(void) { return s_state; }
const char *ble_obd_get_peer_name(void) { return s_peer_name; }

int ble_obd_get_scan_results(ble_scan_dev_t *out, int max_n) {
  if (!out || max_n <= 0 || !s_ble_mux) return 0;
  int n = 0;
  if (xSemaphoreTake(s_ble_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
    n = (s_dev_cnt < max_n) ? s_dev_cnt : max_n;
    memcpy(out, s_devs, (size_t)n * sizeof(ble_scan_dev_t));
    xSemaphoreGive(s_ble_mux);
  }
  return n;
}

void ble_obd_start_scan(void) {
  if (!s_nimble_synced) return;
  if (s_state == BLE_ST_SCANNING) return;
  if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
    ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
  }
  if (xSemaphoreTake(s_ble_mux, pdMS_TO_TICKS(30)) == pdTRUE) {
    s_dev_cnt = 0;
    xSemaphoreGive(s_ble_mux);
  }
  struct ble_gap_disc_params p = {
    .itvl = 0x0050,
    .window = 0x0030,
    .filter_policy = 0,
    .limited = 0,
    .passive = 0,
    .filter_duplicates = 1,
  };
  uint8_t own_addr_type = 0;
  ble_hs_id_infer_auto(0, &own_addr_type);
  if (ble_gap_disc(own_addr_type, 6000, &p, gap_event_cb, NULL) == 0) {
    s_state = BLE_ST_SCANNING;
  }
}

void ble_obd_connect_idx(int idx) {
  if (!s_nimble_synced || idx < 0) return;
  ble_scan_dev_t target;
  bool ok = false;
  if (xSemaphoreTake(s_ble_mux, pdMS_TO_TICKS(30)) == pdTRUE) {
    if (idx < s_dev_cnt) { target = s_devs[idx]; ok = true; }
    xSemaphoreGive(s_ble_mux);
  }
  if (!ok) return;

  ble_gap_disc_cancel();
  ble_addr_t addr = { .type = target.addr_type };
  memcpy(addr.val, target.addr_val, 6);

  uint8_t own_addr_type = 0;
  ble_hs_id_infer_auto(0, &own_addr_type);
  if (ble_gap_connect(own_addr_type, &addr, 8000, NULL, gap_event_cb, NULL) == 0) {
    s_state = BLE_ST_CONNECTING;
    snprintf(s_peer_name, sizeof(s_peer_name), "%s", target.name);
    snprintf(g_cfg.obd_name, sizeof(g_cfg.obd_name), "%s", target.name);
    snprintf(g_cfg.obd_mac, sizeof(g_cfg.obd_mac), "%s", target.addr_str);
    cfg_save();
  }
}

void ble_obd_disconnect(void) {
  if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
    ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
  }
  ble_gap_disc_cancel();
  s_state = BLE_ST_IDLE;
  g_obd.live_obd = false;
}

void ble_obd_clear_dtc(void) {
  if (s_state == BLE_ST_READY) s_clear_dtc_req = true;
  else g_obd.dtc_count = 0;
}

// ============================================================================
// SMOOTH DESK DEMO SIMULATOR (matches obd-prototype/index.html gear physics)
// ============================================================================
void obd_demo_tick(float dt_s, bool drag_override, float drag_rpm, float drag_spd, int drag_gear) {
  if (g_obd.live_obd) return;
  if (drag_override) {
    g_obd.rpm += (drag_rpm - g_obd.rpm) * 0.35f;
    g_obd.speed += (drag_spd - g_obd.speed) * 0.35f;
    g_obd.gear = drag_gear;
    g_obd.throttle = (drag_rpm > 1200.0f) ? 95.0f : 12.0f;
    g_obd.load = (drag_rpm > 1200.0f) ? 92.0f : 18.0f;
    return;
  }
  if (!g_cfg.demo_mode) {
    g_obd.rpm += (800.0f - g_obd.rpm) * 0.1f;
    g_obd.speed += (0.0f - g_obd.speed) * 0.1f;
    g_obd.gear = 0;
    return;
  }

  static float s_t = 0.0f;
  static float s_spd = 42.0f;
  static int   s_gear = 2;
  static float s_rpm_smooth = 2400.0f;
  static const float kRatios[7] = { 0.0f, 118.0f, 74.0f, 52.0f, 38.0f, 29.0f, 23.0f };

  s_t += dt_s;
  // Natural spirited road cycle 25..158 km/h
  float target_spd = 78.0f + 58.0f * sinf(s_t * 0.24f) + 22.0f * sinf(s_t * 0.57f);
  if (target_spd < 18.0f) target_spd = 18.0f;
  if (target_spd > 196.0f) target_spd = 196.0f;
  s_spd += (target_spd - s_spd) * fminf(1.0f, dt_s * 1.4f);

  float raw_rpm = s_spd * kRatios[s_gear];
  int max_r = (g_cfg.rpm_scale_idx == 0) ? 7400 : (g_cfg.rpm_scale_idx == 1 ? 6400 : 5500);
  if (raw_rpm > (float)max_r && s_gear < 6) {
    s_gear++;
    audio_play(SFX_SHIFT_UP);
    raw_rpm = s_spd * kRatios[s_gear];
  } else if (raw_rpm < 1750.0f && s_gear > 1) {
    s_gear--;
    audio_play(SFX_SHIFT_DOWN);
    raw_rpm = s_spd * kRatios[s_gear];
  }
  if (raw_rpm < 850.0f) raw_rpm = 850.0f;
  // Smooth RPM rev-drop damping (user explicitly requested non-abrupt rev transition!)
  s_rpm_smooth += (raw_rpm - s_rpm_smooth) * fminf(1.0f, dt_s * 9.5f);

  g_obd.rpm       = s_rpm_smooth;
  g_obd.speed     = s_spd;
  g_obd.gear      = s_gear;
  g_obd.throttle  = fminf(100.0f, fmaxf(8.0f, (target_spd - s_spd) * 2.2f + 26.0f));
  g_obd.load      = fminf(99.0f, 18.0f + g_obd.throttle * 0.72f);
  g_obd.coolant   = 89.0f + 1.5f * sinf(s_t * 0.08f);
  g_obd.oil_temp  = 96.0f + 2.0f * sinf(s_t * 0.06f);
  g_obd.intake    = 32.0f + 3.0f * sinf(s_t * 0.11f);
  g_obd.voltage   = 14.1f + 0.1f * sinf(s_t * 0.4f);
  g_obd.fuel_st   = 1.2f * sinf(s_t * 0.3f);
  g_obd.fuel_lt   = -0.8f;
  g_obd.timing    = 12.0f + (g_obd.rpm / 7000.0f) * 24.0f;
  g_obd.afr       = (g_obd.throttle > 70.0f) ? 12.8f : 14.7f;
  g_obd.maf       = 3.5f + (g_obd.rpm / 1000.0f) * 8.2f;
  g_obd.fuel_rate = 4.8f + (g_obd.throttle / 100.0f) * 9.5f;
}
