#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// Initializes 80MHz QSPI CO5300 AMOLED + Internal DMA double-buffer LVGL 9 pipeline
// (Core 1, Priority 5, 16KB stack, RGB565_SWAPPED zero-copy) + CST9217 touch.
lv_display_t *display_init(void);
void display_set_brightness(uint8_t level);
void display_set_sleep(bool sleep);

#ifdef __cplusplus
}
#endif
