#include "board_config.h"
#include "hw_bsp.h"
#include "display.h"
#include "ble_obd.h"
#include "ui_app.h"

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "RoundOBD";

void app_main(void) {
  ESP_LOGI(TAG, "=== RoundOBD %s (%s) booting ===", FW_VERSION, BOARD_NAME);

  // 1. Early BSP: NVS, I2C bus, AXP2101 BLDO1=3.3V & USB LiPo charging, TCA9554 GPS_RST
  hw_early_init();

  // 2. Display & Touch: 80MHz QSPI CO5300 Async DMA Double-Buffer + LVGL 9 (Core 1) + CST9217
  lv_display_t *disp = display_init();

  // 3. Late BSP: RTC, QMI8658 IMU, 1-bit SDMMC, ES8311 Audio, Core 0 sensor/audio tasks
  hw_late_init();

  // 4. Native NimBLE Central OBD-II Client (Core 0)
  ble_obd_init();

  // 5. Build 1:1 Approved LVGL 9 UI (under LVGL port mutex)
  lvgl_port_lock(0);
  ui_app_init(disp);
  lvgl_port_unlock();

  // Periodic health & live charging telemetry log (once every 3s for 15s, then every 30s)
  for (int i = 0; ; i++) {
    vTaskDelay(pdMS_TO_TICKS(i < 5 ? 3000 : 30000));
    ESP_LOGI(TAG,
      "HW[PMU=%d TCA=%d TP=%d RTC=%d IMU=%d SD=%d(%luMB) AUD=%d GPS=%d(sats=%d)] "
      "BAT[%dmV %d%% chg=%d usb=%d] BLE=%d",
      g_hw.pmu_ok, g_hw.tca_ok, g_hw.touch_ok, g_hw.rtc_ok, g_hw.imu_ok,
      g_hw.sd_ok, (unsigned long)g_hw.sd_total_mb, g_hw.audio_ok,
      g_hw.gps_ok, g_hw.gps_sats,
      g_hw.bat_mv, g_hw.bat_pct, g_hw.charging, g_hw.usb_present,
      (int)ble_obd_get_state());
  }
}
