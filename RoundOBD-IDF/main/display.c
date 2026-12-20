#include "display.h"
#include "board_config.h"
#include "hw_bsp.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_co5300.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_cst9217.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "display";

static esp_lcd_panel_io_handle_t s_io = NULL;
static esp_lcd_panel_handle_t    s_panel = NULL;
static SemaphoreHandle_t         s_te_sem = NULL;
static lv_display_flush_cb_t     s_orig_flush_cb = NULL;
static bool                      s_frame_te_synced = false;

static void IRAM_ATTR lcd_te_isr(void *arg) {
  (void)arg;
  BaseType_t woken = pdFALSE;
  if (s_te_sem) xSemaphoreGiveFromISR(s_te_sem, &woken);
  if (woken) portYIELD_FROM_ISR();
}

static void te_sync_init(void) {
  s_te_sem = xSemaphoreCreateBinary();
  gpio_config_t te_cfg = {
    .pin_bit_mask = 1ULL << LCD_TE,
    .mode = GPIO_MODE_INPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_POSEDGE,
  };
  gpio_config(&te_cfg);
  esp_err_t err = gpio_install_isr_service(0);
  if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
    gpio_isr_handler_add(LCD_TE, lcd_te_isr, NULL);
    ESP_LOGI(TAG, "Hardware TE VSync enabled on GPIO%d", LCD_TE);
  }
}

// Wait for CO5300 vertical blanking pulse once per LVGL frame so multi-strip
// QSPI DMA flushes stay ahead of panel scanout and never tear moving hands.
static void te_synced_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
  if (!s_frame_te_synced && s_te_sem) {
    xSemaphoreTake(s_te_sem, 0); // Drain any stale pulse from previous idle frame
    xSemaphoreTake(s_te_sem, pdMS_TO_TICKS(22));
    s_frame_te_synced = true;
  }
  s_orig_flush_cb(disp, area, px_map);
  if (lv_display_flush_is_last(disp)) {
    s_frame_te_synced = false;
  }
}

// Verified CO5300 QSPI init sequence with TE enabled (0x35) & 466x466 window
static const co5300_lcd_init_cmd_t kCo5300Init[] = {
  {0xFE, (uint8_t[]){0x20}, 1, 0},
  {0x19, (uint8_t[]){0x10}, 1, 0},
  {0x1C, (uint8_t[]){0xA0}, 1, 0},
  {0xFE, (uint8_t[]){0x00}, 1, 0},
  {0xC4, (uint8_t[]){0x80}, 1, 0},
  {0x3A, (uint8_t[]){0x55}, 1, 0}, // RGB565
  {0x35, (uint8_t[]){0x00}, 1, 0}, // Tearing Effect ON
  {0x53, (uint8_t[]){0x20}, 1, 0},
  {0x51, (uint8_t[]){0xFF}, 1, 0}, // Full brightness
  {0x63, (uint8_t[]){0xFF}, 1, 0},
  {0x2A, (uint8_t[]){0x00, 0x06, 0x01, 0xD7}, 4, 0},
  {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xD1}, 4, 0},
  {0x11, NULL, 0, 120},
  {0x29, NULL, 0, 0},
};

// CO5300 strictly requires even start (x1/y1) and odd end (x2/y2) window coordinates
static void co5300_rounder_cb(lv_event_t *e) {
  lv_area_t *a = (lv_area_t *)lv_event_get_param(e);
  a->x1 = (a->x1 >> 1) << 1;
  a->y1 = (a->y1 >> 1) << 1;
  a->x2 = ((a->x2 >> 1) << 1) + 1;
  a->y2 = ((a->y2 >> 1) << 1) + 1;
}

lv_display_t *display_init(void) {
  // 1. 80 MHz QSPI Bus
  spi_bus_config_t buscfg = {
    .data0_io_num = LCD_QSPI_D0,
    .data1_io_num = LCD_QSPI_D1,
    .sclk_io_num  = LCD_QSPI_PCLK,
    .data2_io_num = LCD_QSPI_D2,
    .data3_io_num = LCD_QSPI_D3,
    .max_transfer_sz = LCD_H_RES * 80 * sizeof(uint16_t),
    .flags = SPICOMMON_BUSFLAG_QUAD,
  };
  ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

  esp_lcd_panel_io_spi_config_t io_cfg = CO5300_PANEL_IO_QSPI_CONFIG(LCD_QSPI_CS, NULL, NULL);
  io_cfg.pclk_hz = LCD_QSPI_HZ;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &s_io));

  const co5300_vendor_config_t vendor_cfg = {
    .init_cmds      = kCo5300Init,
    .init_cmds_size = sizeof(kCo5300Init) / sizeof(kCo5300Init[0]),
    .flags = { .use_qspi_interface = 1 },
  };
  esp_lcd_panel_dev_config_t panel_cfg = {
    .reset_gpio_num = LCD_RST,
    .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
    .bits_per_pixel = 16,
    .vendor_config  = (void *)&vendor_cfg,
  };
  ESP_ERROR_CHECK(esp_lcd_new_panel_co5300(s_io, &panel_cfg, &s_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_set_gap(s_panel, LCD_GAP_X, 0));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));
  te_sync_init();

  // 2. LVGL 9 Port: Core 1, Priority 5, 16KB Stack + Internal DMA SRAM Double Buffers (2 x 60 lines)
  lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
  port_cfg.task_stack    = 16384;
  port_cfg.task_priority = 5;
  port_cfg.task_affinity = 1;
  ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));

  lvgl_port_display_cfg_t disp_cfg = {
    .io_handle     = s_io,
    .panel_handle  = s_panel,
    .buffer_size   = LCD_H_RES * 60, // 2 x 55KB in internal DMA RAM -> fewer strips, zero tear with TE sync
    .double_buffer = true,
    .hres          = LCD_H_RES,
    .vres          = LCD_V_RES,
    .monochrome    = false,
    .color_format  = LV_COLOR_FORMAT_RGB565_SWAPPED, // Native panel byte order, zero CPU swap loop!
    .rotation      = { .swap_xy = false, .mirror_x = false, .mirror_y = false },
    .flags = {
      .buff_dma     = true,
      .swap_bytes   = false,
      .full_refresh = false,
    },
  };
  lv_display_t *disp = lvgl_port_add_disp(&disp_cfg);
  assert(disp);

  lvgl_port_lock(0);
  s_orig_flush_cb = lv_display_get_flush_cb(disp);
  if (s_orig_flush_cb) lv_display_set_flush_cb(disp, te_synced_flush_cb);
  lv_display_add_event_cb(disp, co5300_rounder_cb, LV_EVENT_INVALIDATE_AREA, NULL);
  lvgl_port_unlock();

  // 3. CST9217 Capacitive Touch on shared I2C bus (native 180 deg inverted -> mirror_x & mirror_y)
  esp_lcd_panel_io_handle_t tp_io = NULL;
  esp_lcd_panel_io_i2c_config_t tp_io_cfg = ESP_LCD_TOUCH_IO_I2C_CST9217_CONFIG();
  tp_io_cfg.scl_speed_hz = I2C_FREQ_HZ;
  if (esp_lcd_new_panel_io_i2c(hw_get_i2c_bus(), &tp_io_cfg, &tp_io) == ESP_OK) {
    esp_lcd_touch_config_t tp_cfg = {
      .x_max = LCD_H_RES,
      .y_max = LCD_V_RES,
      .rst_gpio_num = TP_RST_IO,
      .int_gpio_num = TP_INT_IO,
      .levels = { .reset = 0, .interrupt = 0 },
      .flags  = { .swap_xy = 0, .mirror_x = 1, .mirror_y = 1 },
    };
    esp_lcd_touch_handle_t tp = NULL;
    if (esp_lcd_touch_new_i2c_cst9217(tp_io, &tp_cfg, &tp) == ESP_OK && tp) {
      lvgl_port_touch_cfg_t t_lv = { .disp = disp, .handle = tp };
      lvgl_port_add_touch(&t_lv);
      g_hw.touch_ok = true;
      ESP_LOGI(TAG, "CST9217 touch ready");
    }
  }

  display_set_brightness(hw_brightness_val());
  ESP_LOGI(TAG, "CO5300 80MHz QSPI DMA double-buffer display ready");
  return disp;
}

void display_set_brightness(uint8_t level) {
  if (!s_io) return;
  uint8_t v = level;
  esp_lcd_panel_io_tx_param(s_io, (0x02 << 24) | (0x51 << 8), &v, 1);
}

void display_set_sleep(bool sleep) {
  if (!s_panel) return;
  esp_lcd_panel_disp_on_off(s_panel, !sleep);
}
