# Arduino-ESP32 3.3.10 NimBLE client lifecycle

Source: https://github.com/espressif/arduino-esp32/blob/3.3.10/libraries/BLE/src/BLEClient.cpp
License: Apache-2.0; upstream notices and LICENSE retained.

`lifecycle.patch` records the changes from the pinned source. `build.sh` copies the SDK BLE library into `build/deps/BLE`, replaces this one source file, and selects the copied library explicitly. The global Arduino installation is unchanged. Do not compile this file directly inside sketch `src`: whole-archive linking would also pull the original library object.

The NimBLE branch installs its completion state before initiating GAP connection, uses the requested timeout, and completes an ordinary connection from GAP rather than requiring a later MTU-change event. MTU exchange remains optional; forced security still waits for its security result. Failure and disconnect paths terminate a live handle even before the public connected flag becomes true. Service caches are cleared for each attempt.

A Vgate iCar Pro2S / IOS-Vlink connected repeatedly on the target board in about 518–642ms, negotiated MTU256, completed the 18F0 notification/write profile and all six ELM initialization commands, then supplied fresh vehicle PID responses. This does not establish that every later connection attempt succeeds or that a peer which stops advertising can be reached.
