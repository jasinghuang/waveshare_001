# 1.1.0 device failure capture

A read-only USB serial capture (without requesting DTR/RTS reset) recorded two panics in about 55 seconds while the user reproduced settings interactions. Raw log: `settings-reboot-serial.log` in this directory.

- Exception: Core 1 `StoreProhibited`, EXCVADDR `0x00000000`.
- PC: `0x4037e3fb`; backtrace begins `0x4037e3f8 0x40376b49 0x4037c385`.
- Running ELF digest prefix: `2ca00c3ca`, matching the released 1.1.0 image.
- Symbolized with that build: `i2c_ll_read_rxfifo`, inlined by `i2c_isr_receive_handler`, inlined by `i2c_master_isr_handler_default`.
- Reset log: `rst:0xc (RTC_SW_CPU_RST)` follows panic, not a clean UI restart command.
- The device reported about 6–17fps and stable heap in this capture. The old performance log does not identify the page, so those numbers must not be assigned to a specific screen as a formal benchmark.

The IDF 5.5.4 ISR notified its waiter before copying RX FIFO. A waiter on the other core could replace transaction descriptors while the ISR still used them. Transaction/probe setup also did not reset stale read state and raw completion IRQs. The current upstream driver corrects these ordering/lifetime issues. RoundOBD 1.1.1 backports the corresponding changes to the pinned 5.5.4 source in `src/idf_i2c`, without modifying the global Arduino installation.

The build map and addr2line for 1.1.1 resolve the handler to the project's backported source. This confirms that the patch is linked; on-device stability must still be verified after flashing 1.1.1.

The separate seconds-hand fault came from combining the RTC-derived whole second with `millis()%1000`. These clocks had different phase boundaries. Displayed date, hour, minute, second and fractional second now derive from a shared UTC epoch advanced by the ESP monotonic timer; RTC is read at initialization and updated explicitly on GNSS/manual sync.
