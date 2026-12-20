#include "hw_bsp.h"
#include "board_config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/sdmmc_host.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdmmc_cmd.h"

static const char *TAG = "hw_bsp";

sys_config_t g_cfg = {0};
hw_status_t  g_hw  = {0};

static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_dev_pmu = NULL;
static i2c_master_dev_handle_t s_dev_tca = NULL;
static i2c_master_dev_handle_t s_dev_rtc = NULL;
static i2c_master_dev_handle_t s_dev_imu = NULL;
static i2c_master_dev_handle_t s_dev_aud = NULL;
static i2c_master_dev_handle_t s_dev_gps_w = NULL;
static i2c_master_dev_handle_t s_dev_gps_r = NULL;
static SemaphoreHandle_t s_i2c_mux = NULL;

static i2s_chan_handle_t s_i2s_tx = NULL;
static QueueHandle_t s_audio_q = NULL;
static volatile bool s_pwr_short_flag = false;

bool hw_i2c_lock(uint32_t timeout_ms) {
  if (!s_i2c_mux) return true;
  return xSemaphoreTake(s_i2c_mux, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void hw_i2c_unlock(void) {
  if (s_i2c_mux) xSemaphoreGive(s_i2c_mux);
}

i2c_master_bus_handle_t hw_get_i2c_bus(void) { return s_i2c_bus; }

static esp_err_t i2c_w8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val) {
  uint8_t buf[2] = { reg, val };
  return i2c_master_transmit(dev, buf, 2, 30);
}

static esp_err_t i2c_r(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t len) {
  return i2c_master_transmit_receive(dev, &reg, 1, out, len, 30);
}

static void i2c_set_bit(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t mask) {
  uint8_t v = 0;
  if (i2c_r(dev, reg, &v, 1) == ESP_OK) i2c_w8(dev, reg, (uint8_t)(v | mask));
}

static void i2c_clr_bit(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t mask) {
  uint8_t v = 0;
  if (i2c_r(dev, reg, &v, 1) == ESP_OK) i2c_w8(dev, reg, (uint8_t)(v & ~mask));
}

// ============================================================================
// NVS CONFIGURATION
// ============================================================================
static void cfg_defaults(void) {
  memset(&g_cfg, 0, sizeof(g_cfg));
  g_cfg.app_mode = 0;
  g_cfg.car_skin = 0;
  g_cfg.hike_theme = 0;
  g_cfg.car_clock_face = 0;
  g_cfg.hike_clock_face = 0;
  g_cfg.rpm_scale_idx = 1; // 7000 RPM
  g_cfg.drive_mode = 0;    // AT
  g_cfg.bright_idx = 0;    // 100%
  g_cfg.volume = 2;        // Med
  g_cfg.tz_offset = 8;     // UTC+8
  g_cfg.auto_reconnect = true;
  g_cfg.hike_gpx_log = true;
  g_cfg.hike_off_alert = true;
  g_cfg.demo_mode = true;
  g_cfg.pb100 = 7.80f;
}

void cfg_load(void) {
  cfg_defaults();
  nvs_handle_t h;
  if (nvs_open("roundobd", NVS_READONLY, &h) == ESP_OK) {
    size_t sz = sizeof(g_cfg);
    if (nvs_get_blob(h, "cfg2", &g_cfg, &sz) != ESP_OK || sz != sizeof(g_cfg)) {
      cfg_defaults();
    }
    nvs_close(h);
  }
}

void cfg_save(void) {
  nvs_handle_t h;
  if (nvs_open("roundobd", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_blob(h, "cfg2", &g_cfg, sizeof(g_cfg));
    nvs_commit(h);
    nvs_close(h);
  }
}

uint8_t hw_brightness_val(void) {
  static const uint8_t kBrt[4] = { 255, 195, 120, 56 };
  return kBrt[g_cfg.bright_idx & 3];
}

// ============================================================================
// AXP2101 (0x34) & TCA9554 (0x20) — EARLY POWER & USB LIPO CHARGING INIT
// ============================================================================
static void pmu_init(void) {
  uint8_t chip_id = 0;
  if (i2c_r(s_dev_pmu, 0x03, &chip_id, 1) != ESP_OK) {
    ESP_LOGW(TAG, "AXP2101 not detected");
    return;
  }
  g_hw.pmu_ok = true;

  // 1. Power CO5300 AMOLED panel VDD via BLDO1 = 3300 mV (500 + 28 * 100)
  i2c_w8(s_dev_pmu, 0x96, 0x1C);
  i2c_set_bit(s_dev_pmu, 0x90, 0x10);

  // 2. Full 2-pin MX1.25 LiPo USB charging (disable TS NTC thermistor check!)
  i2c_clr_bit(s_dev_pmu, 0x30, 0x02); // Disable TS pin ADC
  i2c_set_bit(s_dev_pmu, 0x30, 0x0D); // Enable BAT + VBUS + SYS voltage ADC
  i2c_set_bit(s_dev_pmu, 0x68, 0x01); // Enable battery presence detection
  i2c_w8(s_dev_pmu, 0x61, 0x02);      // Precharge 50 mA
  i2c_w8(s_dev_pmu, 0x62, 0x09);      // Constant charge current 300 mA
  i2c_w8(s_dev_pmu, 0x63, 0x11);      // Termination current 25 mA + enable
  i2c_w8(s_dev_pmu, 0x64, 0x03);      // Charge target voltage 4.2 V
  i2c_set_bit(s_dev_pmu, 0x18, 0x02); // Enable cell battery charger
  i2c_w8(s_dev_pmu, 0x69, 0x05);      // Charging LED controlled by charger state

  // 3. PWR key IRQ (short press only, clear pending)
  i2c_w8(s_dev_pmu, 0x40, 0x00);
  i2c_w8(s_dev_pmu, 0x41, 0x08); // PKEY short IRQ enable
  i2c_w8(s_dev_pmu, 0x42, 0x00);
  i2c_w8(s_dev_pmu, 0x48, 0xFF);
  i2c_w8(s_dev_pmu, 0x49, 0xFF);
  i2c_w8(s_dev_pmu, 0x4A, 0xFF);

  ESP_LOGI(TAG, "AXP2101 ready (chip=0x%02X, BLDO1=3.3V, USB LiPo charge enabled)", chip_id);
}

static void tca_init(void) {
  // Pulse LC76G RESET_N (active low) so the module always starts from a clean state
  if (i2c_w8(s_dev_tca, 0x01, 0x00) == ESP_OK &&
      i2c_w8(s_dev_tca, 0x03, (uint8_t)(~(1u << EXIO_GPS_RST_BIT))) == ESP_OK) {
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  if (i2c_w8(s_dev_tca, 0x01, (uint8_t)(1u << EXIO_GPS_RST_BIT)) == ESP_OK &&
      i2c_w8(s_dev_tca, 0x03, (uint8_t)(~(1u << EXIO_GPS_RST_BIT))) == ESP_OK) {
    g_hw.tca_ok = true;
    ESP_LOGI(TAG, "TCA9554 ready (GPS_RST released)");
  }
}

static void add_i2c_dev(uint16_t addr, i2c_master_dev_handle_t *out) {
  i2c_device_config_t dc = {
    .dev_addr_length = I2C_ADDR_BIT_LEN_7,
    .device_address = addr,
    .scl_speed_hz = I2C_FREQ_HZ,
  };
  i2c_master_bus_add_device(s_i2c_bus, &dc, out);
}

void hw_early_init(void) {
  esp_err_t ret = nvs_flash_init();
  if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }
  cfg_load();

  gpio_config_t btn = {
    .pin_bit_mask = 1ULL << BOOT_BTN_IO,
    .mode = GPIO_MODE_INPUT,
    .pull_up_en = GPIO_PULLUP_ENABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  gpio_config(&btn);

  s_i2c_mux = xSemaphoreCreateMutex();
  i2c_master_bus_config_t bus_cfg = {
    .i2c_port = I2C_NUM_0,
    .sda_io_num = I2C_SDA_IO,
    .scl_io_num = I2C_SCL_IO,
    .clk_source = I2C_CLK_SRC_DEFAULT,
    .glitch_ignore_cnt = 7,
    .flags = { .enable_internal_pullup = true },
  };
  ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &s_i2c_bus));

  add_i2c_dev(I2C_ADDR_AXP2101,  &s_dev_pmu);
  add_i2c_dev(I2C_ADDR_TCA9554,  &s_dev_tca);
  add_i2c_dev(I2C_ADDR_PCF85063, &s_dev_rtc);
  add_i2c_dev(I2C_ADDR_QMI8658,  &s_dev_imu);
  add_i2c_dev(I2C_ADDR_ES8311,   &s_dev_aud);
  add_i2c_dev(I2C_ADDR_LC76G_W,  &s_dev_gps_w);
  add_i2c_dev(I2C_ADDR_LC76G_R,  &s_dev_gps_r);

  pmu_init();
  tca_init();
  vTaskDelay(pdMS_TO_TICKS(25));
}

// ============================================================================
// PCF85063 RTC (0x51) — DIRECT BCD DRIVER
// ============================================================================
static inline uint8_t bcd2dec(uint8_t b) { return (uint8_t)(((b >> 4) * 10) + (b & 0x0F)); }
static inline uint8_t dec2bcd(uint8_t d) { return (uint8_t)(((d / 10) << 4) | (d % 10)); }

static uint32_t civil_to_epoch(int y, int m, int d, int H, int M, int S) {
  int yr = y - (m <= 2);
  int era = (yr >= 0 ? yr : yr - 399) / 400;
  unsigned yoe = (unsigned)(yr - era * 400);
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
  return (uint32_t)(days * 86400LL + H * 3600LL + M * 60LL + S);
}

static uint32_t rtc_read_utc(void) {
  if (!g_hw.rtc_ok) return 0;
  uint8_t b[7] = {0};
  if (hw_i2c_lock(25)) {
    esp_err_t e = i2c_r(s_dev_rtc, 0x04, b, 7);
    hw_i2c_unlock();
    if (e != ESP_OK) return 0;
  } else {
    return 0;
  }
  int sec = bcd2dec(b[0] & 0x7F);
  int mn  = bcd2dec(b[1] & 0x7F);
  int hr  = bcd2dec(b[2] & 0x3F);
  int day = bcd2dec(b[3] & 0x3F);
  int mon = bcd2dec(b[5] & 0x1F);
  int yr  = 2000 + bcd2dec(b[6]);
  if (yr < 2024 || yr > 2099 || mon < 1 || mon > 12 || day < 1 || day > 31) return 0;
  return civil_to_epoch(yr, mon, day, hr, mn, sec);
}

static void rtc_write_utc(uint32_t utc) {
  if (!g_hw.rtc_ok || utc < 1700000000UL) return;
  time_t tt = (time_t)utc;
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  uint8_t buf[8] = {
    0x04,
    dec2bcd((uint8_t)tmv.tm_sec),
    dec2bcd((uint8_t)tmv.tm_min),
    dec2bcd((uint8_t)tmv.tm_hour),
    dec2bcd((uint8_t)tmv.tm_mday),
    (uint8_t)tmv.tm_wday,
    dec2bcd((uint8_t)(tmv.tm_mon + 1)),
    dec2bcd((uint8_t)((tmv.tm_year + 1900) - 2000)),
  };
  if (hw_i2c_lock(30)) {
    i2c_master_transmit(s_dev_rtc, buf, 8, 30);
    hw_i2c_unlock();
  }
}

void hw_get_local_time(int *year, int *mon, int *day, int *wday, int *hour, int *min, int *sec) {
  static uint32_t s_utc = 0;
  static int64_t  s_ms  = 0;
  int64_t now_ms = esp_timer_get_time() / 1000;
  if (s_utc == 0 || (now_ms - s_ms) > 15000) {
    uint32_t e = rtc_read_utc();
    if (e > 1700000000UL) { s_utc = e; s_ms = now_ms; }
    else if (s_utc == 0)  { s_utc = 1797739200UL; s_ms = now_ms; } // 2026-12-20 04:00 UTC (12:00 CST)
  }
  uint32_t utc_now = s_utc + (uint32_t)((now_ms - s_ms) / 1000);
  int64_t local_sec = (int64_t)utc_now + (int64_t)g_cfg.tz_offset * 3600LL;
  time_t tt = (time_t)local_sec;
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  *year = tmv.tm_year + 1900;
  *mon  = tmv.tm_mon + 1;
  *day  = tmv.tm_mday;
  *wday = tmv.tm_wday;
  *hour = tmv.tm_hour;
  *min  = tmv.tm_min;
  *sec  = tmv.tm_sec;
}

void hw_adjust_clock_minutes(int delta_min) {
  uint32_t e = rtc_read_utc();
  if (e < 1700000000UL) e = 1797739200UL;
  int64_t next = (int64_t)e + (int64_t)delta_min * 60LL;
  if (next > 1700000000LL) rtc_write_utc((uint32_t)next);
}

// ============================================================================
// ES8311 + NS4150B I2S AUDIO SYNTHESIS (CORE 0 — NFS9 SHIFTS + MORSE SOS)
// ============================================================================
static void audio_init(void) {
  gpio_config_t pa = {
    .pin_bit_mask = 1ULL << AUDIO_PA_IO,
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  gpio_config(&pa);
  gpio_set_level(AUDIO_PA_IO, 0);

  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan_cfg.dma_desc_num = 4;
  chan_cfg.dma_frame_num = 256;
  if (i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL) != ESP_OK) return;

  i2s_std_config_t std_cfg = {
    .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(16000),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = I2S_GPIO_UNUSED,
      .bclk = I2S_BCLK_IO,
      .ws   = I2S_WS_IO,
      .dout = I2S_DOUT_IO,
      .din  = I2S_GPIO_UNUSED,
    },
  };
  if (i2s_channel_init_std_mode(s_i2s_tx, &std_cfg) != ESP_OK) return;
  if (i2s_channel_enable(s_i2s_tx) != ESP_OK) return;

  // Proven BCLK-derived ES8311 register sequence for Waveshare 1.75
  static const uint8_t kInit[][2] = {
    {0x00, 0x1F}, {0x00, 0x80}, {0x01, 0xBF}, {0x02, 0x10}, {0x03, 0x10},
    {0x04, 0x10}, {0x05, 0x00}, {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xFF},
    {0x09, 0x0C}, {0x0A, 0x0C}, {0x0D, 0x01}, {0x0E, 0x02}, {0x12, 0x00},
    {0x13, 0x10}, {0x14, 0x1A}, {0x31, 0x00}, {0x32, 0xBF}, {0x37, 0x08}, {0x44, 0x58},
  };
  bool ok = true;
  if (hw_i2c_lock(50)) {
    for (size_t i = 0; i < sizeof(kInit) / sizeof(kInit[0]); i++) {
      if (i2c_w8(s_dev_aud, kInit[i][0], kInit[i][1]) != ESP_OK) { ok = false; break; }
      if (i == 0) vTaskDelay(pdMS_TO_TICKS(15));
    }
    hw_i2c_unlock();
  }
  g_hw.audio_ok = ok;
  ESP_LOGI(TAG, "ES8311 audio=%d", g_hw.audio_ok);
}

static void synth_write_tone(float f0, float f1, int ms, float amp, bool noise) {
  if (!s_i2s_tx || g_cfg.volume == 0) return;
  static const float kVol[4] = { 0.0f, 0.25f, 0.55f, 0.90f };
  float gain = amp * kVol[g_cfg.volume & 3] * 14000.0f;
  int total = (16000 * ms) / 1000;
  int16_t buf[256];
  float phase = 0.0f;
  uint32_t rng = 0x12345678u;
  int done = 0;
  while (done < total) {
    int n = (total - done > 128) ? 128 : (total - done);
    for (int i = 0; i < n; i++) {
      float t = (float)(done + i) / (float)total;
      float env = (t < 0.06f) ? (t / 0.06f) : (1.0f - t);
      float freq = f0 + (f1 - f0) * t;
      phase += 6.2831853f * freq / 16000.0f;
      float s = sinf(phase);
      if (noise) {
        rng = rng * 1664525u + 1013904223u;
        float nval = ((float)((int32_t)(rng >> 16) - 32768)) / 32768.0f;
        s = s * 0.45f + nval * 0.55f;
      }
      int16_t v = (int16_t)(s * env * gain);
      buf[i * 2] = v; buf[i * 2 + 1] = v;
    }
    size_t wr = 0;
    i2s_channel_write(s_i2s_tx, buf, (size_t)n * 4, &wr, pdMS_TO_TICKS(100));
    done += n;
  }
}

static void audio_task(void *arg) {
  (void)arg;
  int64_t pa_off_at = 0;
  bool pa_on = false;
  sfx_id_t id;
  while (1) {
    if (xQueueReceive(s_audio_q, &id, pdMS_TO_TICKS(120)) == pdTRUE) {
      if (g_hw.audio_ok && g_cfg.volume > 0) {
        if (!pa_on) { gpio_set_level(AUDIO_PA_IO, 1); pa_on = true; vTaskDelay(pdMS_TO_TICKS(8)); }
        switch (id) {
          case SFX_TAP:           synth_write_tone(760, 720, 26, 0.35f, false); break;
          case SFX_OK:            synth_write_tone(700, 1080, 70, 0.45f, false); break;
          case SFX_BACK:          synth_write_tone(640, 420, 55, 0.40f, false); break;
          case SFX_F1_LIGHT:      synth_write_tone(660, 660, 110, 0.55f, false); break;
          case SFX_F1_GO:         synth_write_tone(1320, 1320, 240, 0.70f, false); break;
          case SFX_FINISH:        synth_write_tone(880, 1320, 180, 0.65f, false); break;
          case SFX_WARN:          synth_write_tone(1100, 820, 160, 0.75f, false); break;
          case SFX_SOS_DOT:       synth_write_tone(2600, 2600, 130, 0.85f, false); break;
          case SFX_SOS_DASH:      synth_write_tone(2600, 2600, 360, 0.85f, false); break;
          case SFX_SHIFT_UP:
          case SFX_SHIFT_PERFECT:
            // NFS9 dog-box clunk + exhaust pop + 3-pulse turbo BOV flutter
            synth_write_tone(145, 72, 42, 0.85f, true);
            synth_write_tone(190, 95, 55, 0.75f, true);
            synth_write_tone(1650, 980, 48, 0.45f, true);
            synth_write_tone(1320, 780, 46, 0.35f, true);
            synth_write_tone(1020, 620, 44, 0.25f, true);
            break;
          case SFX_SHIFT_EARLY:
            synth_write_tone(260, 170, 90, 0.65f, true); break;
          case SFX_SHIFT_LATE:
            synth_write_tone(120, 90, 130, 0.85f, true); break;
          case SFX_SHIFT_DOWN:
            // NFS9 heavy clunk + heel-toe rev-match blip + overrun pops
            synth_write_tone(120, 68, 45, 0.85f, true);
            synth_write_tone(195, 420, 115, 0.80f, false);
            synth_write_tone(160, 85, 36, 0.55f, true);
            vTaskDelay(pdMS_TO_TICKS(28));
            synth_write_tone(135, 75, 34, 0.42f, true);
            break;
        }
        pa_off_at = esp_timer_get_time() + 3000000LL;
      }
    } else if (pa_on && esp_timer_get_time() > pa_off_at) {
      gpio_set_level(AUDIO_PA_IO, 0);
      pa_on = false;
    }
  }
}

void audio_play(sfx_id_t id) {
  if (s_audio_q) xQueueSend(s_audio_q, &id, 0);
}

// ============================================================================
// CORE 0 BACKGROUND SENSOR TASK (PMU, IMU, PWR IRQ, LC76G GNSS)
// Keeps Core 1 100% dedicated to LVGL 9 rendering & 80MHz QSPI DMA!
// ============================================================================
static double nmea_to_deg(const char *s) {
  if (!s || !*s) return 0.0;
  double v = atof(s);
  int deg = (int)(v / 100.0);
  return (double)deg + (v - deg * 100.0) / 60.0;
}

static void parse_nmea_line(char *line) {
  if (strncmp(line, "$GNGGA,", 7) == 0 || strncmp(line, "$GPGGA,", 7) == 0) {
    char *f[15] = {0}; int n = 0; char *p = line;
    while (p && n < 15) { f[n++] = p; p = strchr(p, ','); if (p) *p++ = '\0'; }
    if (n >= 10) {
      int fix = atoi(f[6]);
      g_hw.gps_sats = atoi(f[7]);
      g_hw.gps_fix = (fix > 0 && g_hw.gps_sats >= 3);
      if (g_hw.gps_fix && f[2][0] && f[4][0]) {
        double la = nmea_to_deg(f[2]); if (f[3][0] == 'S') la = -la;
        double lo = nmea_to_deg(f[4]); if (f[5][0] == 'W') lo = -lo;
        g_hw.lat = la; g_hw.lon = lo;
        g_hw.alt_m = (float)atof(f[9]);
      }
    }
  }
}

static void sensor_task(void *arg) {
  (void)arg;
  int64_t last_pmu_ms = 0;
  float step_filt = 1.0f;
  bool step_high = false;
  int64_t last_step_ms = 0;

  while (1) {
    int64_t now_ms = esp_timer_get_time() / 1000;

    // 1. Poll AXP2101 PWR short-press IRQ + every 1.2s read battery/charging/USB
    if (g_hw.pmu_ok && hw_i2c_lock(15)) {
      uint8_t irq2 = 0;
      if (i2c_r(s_dev_pmu, 0x49, &irq2, 1) == ESP_OK && (irq2 & 0x08)) {
        i2c_w8(s_dev_pmu, 0x49, 0xFF);
        s_pwr_short_flag = true;
      }
      if (now_ms - last_pmu_ms >= 1200) {
        last_pmu_ms = now_ms;
        uint8_t st1 = 0, st2 = 0, pct = 0, vbat[2] = {0};
        if (i2c_r(s_dev_pmu, 0x00, &st1, 1) == ESP_OK &&
            i2c_r(s_dev_pmu, 0x01, &st2, 1) == ESP_OK &&
            i2c_r(s_dev_pmu, 0x34, vbat, 2) == ESP_OK &&
            i2c_r(s_dev_pmu, 0xA4, &pct, 1) == ESP_OK) {
          g_hw.bat_mv      = (((int)(vbat[0] & 0x3F)) << 8) | vbat[1];
          g_hw.usb_present = ((st1 & 0x20) != 0);
          g_hw.bat_present = ((st1 & 0x08) != 0) || (g_hw.bat_mv > 2500);
          g_hw.charging    = ((st2 >> 5) == 0x01);
          g_hw.bat_pct     = g_hw.bat_present ? (pct > 100 ? 100 : (int)pct) : 100;
        }
      }
      hw_i2c_unlock();
    }

    // 2. Poll QMI8658 IMU at 25Hz
    if (g_hw.imu_ok && hw_i2c_lock(15)) {
      uint8_t raw[6];
      if (i2c_r(s_dev_imu, 0x35, raw, 6) == ESP_OK) {
        float ax = (int16_t)((raw[1] << 8) | raw[0]) / 8192.0f;
        float ay = (int16_t)((raw[3] << 8) | raw[2]) / 8192.0f;
        float az = (int16_t)((raw[5] << 8) | raw[4]) / 8192.0f;
        float dx = ax - g_cfg.imu_zero_x;
        float dy = ay - g_cfg.imu_zero_y;
        g_hw.lat_g  += (dx - g_hw.lat_g) * 0.35f;
        g_hw.long_g += (dy - g_hw.long_g) * 0.35f;
        float mag = sqrtf(g_hw.lat_g * g_hw.lat_g + g_hw.long_g * g_hw.long_g);
        if (mag > g_hw.peak_g) g_hw.peak_g = mag;

        float tot = sqrtf(ax * ax + ay * ay + az * az);
        step_filt += (tot - step_filt) * 0.25f;
        if (!step_high && step_filt > 1.18f && (now_ms - last_step_ms) > 320) {
          step_high = true; last_step_ms = now_ms; g_hw.steps++;
        } else if (step_high && step_filt < 1.03f) {
          step_high = false;
        }
      }
      hw_i2c_unlock();
    }

    vTaskDelay(pdMS_TO_TICKS(40));
  }
}

// Quectel LC76G I2C protocol: the module needs ~50 ms between the command write and
// the data read, so it runs in its own task and releases the shared bus while waiting.
static bool gps_cmd(const uint8_t cmd[8]) {
  bool ok = false;
  if (hw_i2c_lock(40)) {
    ok = (i2c_master_transmit(s_dev_gps_w, cmd, 8, 30) == ESP_OK);
    hw_i2c_unlock();
  }
  return ok;
}

static bool gps_read(uint8_t *buf, size_t n) {
  bool ok = false;
  if (hw_i2c_lock(40)) {
    ok = (i2c_master_receive(s_dev_gps_r, buf, n, 300) == ESP_OK);
    hw_i2c_unlock();
  }
  return ok;
}

static void feed_nmea(const uint8_t *d, size_t n, char *line, int *len) {
  for (size_t i = 0; i < n; i++) {
    char c = (char)d[i];
    if (c == '$') { *len = 0; line[(*len)++] = c; }
    else if (c == '\n' && *len > 6) { line[*len] = '\0'; parse_nmea_line(line); *len = 0; }
    else if (*len > 0 && *len < 126 && c >= 0x20) line[(*len)++] = c;
  }
}

// On the -G board the LC76G TX may be wired to GPIO18 (UART) in addition to I2C.
// UART streams NMEA continuously and avoids holding the shared I2C bus, so prefer it.
static bool gps_uart_probe(int baud) {
  uart_config_t uc = {
    .baud_rate = baud,
    .data_bits = UART_DATA_8_BITS,
    .parity = UART_PARITY_DISABLE,
    .stop_bits = UART_STOP_BITS_1,
    .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
    .source_clk = UART_SCLK_DEFAULT,
  };
  if (!uart_is_driver_installed(GPS_UART_NUM)) {
    if (uart_driver_install(GPS_UART_NUM, 2048, 0, 0, NULL, 0) != ESP_OK) return false;
    uart_set_pin(GPS_UART_NUM, GPS_UART_TX_IO, GPS_UART_RX_IO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
  }
  uart_param_config(GPS_UART_NUM, &uc);
  uart_flush_input(GPS_UART_NUM);
  uint8_t buf[128];
  int64_t until = esp_timer_get_time() + 2500000LL;
  while (esp_timer_get_time() < until) {
    int n = uart_read_bytes(GPS_UART_NUM, buf, sizeof(buf), pdMS_TO_TICKS(100));
    for (int i = 0; i < n; i++) if (buf[i] == '$') return true;
  }
  return false;
}

static void gps_task(void *arg) {
  (void)arg;
  static const uint8_t kLenCmd[8] = {0x08, 0x00, 0x51, 0xAA, 0x04, 0x00, 0x00, 0x00};
  char line[128];
  int len = 0;
  vTaskDelay(pdMS_TO_TICKS(600));

  if (gps_uart_probe(115200) || gps_uart_probe(9600)) {
    ESP_LOGI(TAG, "LC76G NMEA over UART (GPIO%d)", GPS_UART_RX_IO);
    g_hw.gps_ok = true;
    uint8_t buf[256];
    while (1) {
      int n = uart_read_bytes(GPS_UART_NUM, buf, sizeof(buf), pdMS_TO_TICKS(200));
      if (n > 0) feed_nmea(buf, (size_t)n, line, &len);
    }
  }
  uart_driver_delete(GPS_UART_NUM);
  ESP_LOGI(TAG, "LC76G UART silent, using I2C");

  int fails = 0;
  while (1) {
    if (!gps_cmd(kLenCmd)) { vTaskDelay(pdMS_TO_TICKS(2000)); continue; }
    vTaskDelay(pdMS_TO_TICKS(100));

    uint8_t lb[4] = {0};
    if (!gps_read(lb, 4)) {
      // Back off so a module that never answers does not keep flooding the bus
      if (++fails == 5) ESP_LOGW(TAG, "LC76G not answering on I2C read (0x54)");
      vTaskDelay(pdMS_TO_TICKS(fails > 5 ? 10000 : 1000));
      continue;
    }
    fails = 0;
    g_hw.gps_ok = true;
    uint32_t avail = lb[0] | ((uint32_t)lb[1] << 8) | ((uint32_t)lb[2] << 16) | ((uint32_t)lb[3] << 24);
    if (avail == 0 || avail > 2048) { vTaskDelay(pdMS_TO_TICKS(900)); continue; }

    uint8_t rd[8] = {0x00, 0x20, 0x51, 0xAA, lb[0], lb[1], lb[2], lb[3]};
    if (!gps_cmd(rd)) { vTaskDelay(pdMS_TO_TICKS(900)); continue; }
    vTaskDelay(pdMS_TO_TICKS(100));

    // The module streams the whole buffer in one read transaction.
    static uint8_t data[2048];
    if (gps_read(data, avail)) feed_nmea(data, avail, line, &len);
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

static void sd_init(void) {
  esp_vfs_fat_sdmmc_mount_config_t mnt = {
    .format_if_mount_failed = false,
    .max_files = 4,
    .allocation_unit_size = 16 * 1024,
  };
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.max_freq_khz = SDMMC_FREQ_DEFAULT;
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = 1;
  slot.clk = SDMMC_CLK_IO;
  slot.cmd = SDMMC_CMD_IO;
  slot.d0  = SDMMC_D0_IO;
  slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
  sdmmc_card_t *card = NULL;
  if (esp_vfs_fat_sdmmc_mount("/sdcard", &host, &slot, &mnt, &card) == ESP_OK && card) {
    g_hw.sd_ok = true;
    g_hw.sd_total_mb = (uint32_t)(((uint64_t)card->csd.capacity * card->csd.sector_size) / (1024ULL * 1024ULL));
    ESP_LOGI(TAG, "microSD mounted: %lu MB", (unsigned long)g_hw.sd_total_mb);
  }
}

void hw_late_init(void) {
  if (hw_i2c_lock(50)) {
    uint8_t dummy = 0, who = 0;
    g_hw.rtc_ok = (i2c_r(s_dev_rtc, 0x04, &dummy, 1) == ESP_OK);
    if (i2c_r(s_dev_imu, 0x00, &who, 1) == ESP_OK && who == 0x05) {
      i2c_w8(s_dev_imu, 0x02, 0x40);
      i2c_w8(s_dev_imu, 0x03, 0x15);
      i2c_w8(s_dev_imu, 0x06, 0x01);
      i2c_w8(s_dev_imu, 0x08, 0x01);
      g_hw.imu_ok = true;
    }
    hw_i2c_unlock();
  }
  sd_init();
  audio_init();

  s_audio_q = xQueueCreate(8, sizeof(sfx_id_t));
  xTaskCreatePinnedToCore(audio_task,  "audio",  4096, NULL, 3, NULL, 0);
  xTaskCreatePinnedToCore(sensor_task, "sensor", 4096, NULL, 2, NULL, 0);
  xTaskCreatePinnedToCore(gps_task,    "gps",    4096, NULL, 1, NULL, 0);
}

bool hw_poll_pwr_short_press(void) {
  if (s_pwr_short_flag) { s_pwr_short_flag = false; return true; }
  return false;
}

void hw_reset_peak_g(void) { g_hw.peak_g = 0.0f; }

void hw_power_off(void) {
  cfg_save();
  vTaskDelay(pdMS_TO_TICKS(80));
  if (g_hw.pmu_ok && hw_i2c_lock(50)) {
    i2c_set_bit(s_dev_pmu, 0x10, 0x01); // AXP2101 soft shutdown
    hw_i2c_unlock();
  }
}

void hw_restart(void) {
  cfg_save();
  vTaskDelay(pdMS_TO_TICKS(80));
  esp_restart();
}
