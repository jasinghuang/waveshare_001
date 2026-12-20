#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// Must be called with lvgl_port_lock(0) held
void ui_app_init(lv_display_t *disp);

#ifdef __cplusplus
}
#endif
