# ESP-IDF 5.5.4 I2C master backport

This directory builds the ESP-IDF 5.5.4 `i2c_master.c` and matching private header into the application. It replaces that object from the Arduino-ESP32 3.3.10 SDK archive; no global Arduino installation is modified. Build only with the pinned 3.3.10 SDK until the dependency is intentionally updated.

Source: https://github.com/espressif/esp-idf/tree/v5.5.4/components/esp_driver_i2c
License: Apache-2.0 (upstream notices retained).

The three lifecycle fixes match the corresponding logic in upstream master:
https://github.com/espressif/esp-idf/blob/master/components/esp_driver_i2c/i2c_master.c

- Reset `contains_read` and clear raw pending interrupts before enabling a transaction.
- Apply the same reset before an address-only probe, which has no receive buffer.
- Copy the RX FIFO before notifying the waiter. A waiter on the other core can otherwise overwrite the operation descriptors while the ISR still uses them.

`upstream-fixes.patch` contains the complete changes against v5.5.4. These fixes preserve error reporting and correct the lifetime/order of transaction state; they do not suppress exceptions or discard received data.

A device log captured `StoreProhibited`, `EXCVADDR=0`, in `i2c_isr_receive_handler` on Core 1. The exception PC mapped to a byte store through a null operation buffer. The firmware had frequent touch probes and a GNSS I2C caller on the other core, exposing the race. The build map must resolve `i2c_master_isr_handler_default` to this source, not the precompiled archive.

`gnss-status.patch` adds a project-only, read-only GNSS diagnostic: the last failed 0x54 transaction state is captured before the SDK collapses it into ESP_ERR_INVALID_STATE. `round_i2c_gnss_status()` exposes that state to USB diagnostics. It does not change transaction success/failure, ISR handling or recovery.
