#pragma once
#include <stdint.h>

// RTC supplies the boot epoch; every displayed time component shares this monotonic timeline.
class ContinuousClock {
public:
  bool initialized = false;
  void setUtcSeconds(uint32_t utc, uint64_t monotonicMs) {
    utcMs_ = (uint64_t)utc * 1000;
    monotonicMs_ = monotonicMs;
    initialized = true;
  }
  uint64_t nowMs(uint64_t monotonicMs) const {
    return utcMs_ + monotonicMs - monotonicMs_;
  }
private:
  uint64_t utcMs_ = 0, monotonicMs_ = 0;
};
