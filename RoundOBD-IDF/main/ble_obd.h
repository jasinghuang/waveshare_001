#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  BLE_ST_IDLE = 0,
  BLE_ST_SCANNING,
  BLE_ST_CONNECTING,
  BLE_ST_READY,
} ble_state_t;

typedef struct {
  char     name[24];
  char     addr_str[18];
  uint8_t  addr_val[6];
  uint8_t  addr_type;
  int8_t   rssi;
  bool     likely_obd;
} ble_scan_dev_t;

typedef struct {
  float rpm;
  float speed;
  int   gear;
  float throttle;
  float coolant;
  float oil_temp;
  float intake;
  float load;
  float voltage;
  float fuel_st;
  float fuel_lt;
  float timing;
  float afr;
  float maf;
  float fuel_rate;
  int   dtc_count;
  bool  live_obd;
} obd_data_t;

extern obd_data_t g_obd;

void        ble_obd_init(void);
ble_state_t ble_obd_get_state(void);
const char *ble_obd_get_peer_name(void);
int         ble_obd_get_scan_results(ble_scan_dev_t *out, int max_n);
void        ble_obd_start_scan(void);
void        ble_obd_connect_idx(int idx);
void        ble_obd_disconnect(void);
void        ble_obd_clear_dtc(void);

// Advances Desk Demo physics when not connected to live BLE OBD (called at ~30Hz from UI timer)
void        obd_demo_tick(float dt_s, bool drag_override, float drag_rpm, float drag_spd, int drag_gear);

#ifdef __cplusplus
}
#endif
