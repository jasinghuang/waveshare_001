#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint8_t app_mode;        // 0 = CAR, 1 = HIKE
  uint8_t car_skin;        // 0 = LEICA, 1 = BRAUN, 2 = MONO
  uint8_t hike_theme;      // 0 = PAPER, 1 = NIGHT
  uint8_t car_clock_face;  // 0 = BOLD, 1 = BRAUN, 2 = VIGNELLI
  uint8_t hike_clock_face; // 0 = MUJI, 1 = NITORI, 2 = IKEA
  uint8_t rpm_scale_idx;   // 0 = 8000, 1 = 7000, 2 = 6000
  uint8_t drive_mode;      // 0 = AT, 1 = MT, 2 = HEV
  uint8_t bright_idx;      // 0 = 100%, 1 = 75%, 2 = 45%, 3 = 20%
  uint8_t volume;          // 0 = Mute, 1 = Low, 2 = Med, 3 = High
  int8_t  tz_offset;       // +8 Beijing default
  bool    auto_reconnect;
  bool    hike_gpx_log;
  bool    hike_off_alert;
  bool    demo_mode;
  float   imu_zero_x;
  float   imu_zero_y;
  float   pb100;
  char    obd_mac[20];
  char    obd_name[24];
} sys_config_t;

typedef struct {
  bool pmu_ok;
  bool rtc_ok;
  bool imu_ok;
  bool touch_ok;
  bool audio_ok;
  bool gps_ok;
  bool sd_ok;
  bool tca_ok;

  int   bat_pct;
  int   bat_mv;
  bool  bat_present;
  bool  charging;
  bool  usb_present;

  uint32_t sd_total_mb;
  uint32_t gpx_points;

  float lat_g;
  float long_g;
  float peak_g;
  uint32_t steps;

  bool   gps_fix;
  int    gps_sats;
  double lat;
  double lon;
  float  alt_m;
  float  gps_speed_kmh;
  float  gps_course_deg;
} hw_status_t;

typedef enum {
  SFX_TAP = 0,
  SFX_OK,
  SFX_BACK,
  SFX_SHIFT_UP,
  SFX_SHIFT_PERFECT,
  SFX_SHIFT_EARLY,
  SFX_SHIFT_LATE,
  SFX_SHIFT_DOWN,
  SFX_F1_LIGHT,
  SFX_F1_GO,
  SFX_FINISH,
  SFX_WARN,
  SFX_SOS_DOT,
  SFX_SOS_DASH,
} sfx_id_t;

extern sys_config_t g_cfg;
extern hw_status_t  g_hw;

void cfg_load(void);
void cfg_save(void);

// Early init BEFORE display_init(): shared I2C bus + AXP2101 BLDO1(3.3V) & USB charging + TCA9554 GPS_RST
void hw_early_init(void);
i2c_master_bus_handle_t hw_get_i2c_bus(void);
bool hw_i2c_lock(uint32_t timeout_ms);
void hw_i2c_unlock(void);

// Late init AFTER display_init(): RTC, IMU, SDMMC, ES8311 Audio, LC76G GNSS + Core 0 sensor task
void hw_late_init(void);

bool    hw_poll_pwr_short_press(void);
uint8_t hw_brightness_val(void);
void    hw_power_off(void);
void    hw_restart(void);
void    hw_reset_peak_g(void);
void    hw_get_local_time(int *year, int *mon, int *day, int *wday, int *hour, int *min, int *sec);
void    hw_adjust_clock_minutes(int delta_min);
void    audio_play(sfx_id_t id);

#ifdef __cplusplus
}
#endif
