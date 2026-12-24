#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <type_traits>
template<class A, class B> auto min(A a, B b) -> typename std::common_type<A,B>::type { return a < b ? a : b; }
template<class A, class B> auto max(A a, B b) -> typename std::common_type<A,B>::type { return a > b ? a : b; }
#define constrain(v, lo, hi) min(max((v),(lo)),(hi))
#define LOW 0
#define HIGH 1
extern uint32_t hostMs;
inline uint32_t millis() { return hostMs; }
inline void delay(int) {}
inline int hostBootLevel = HIGH;
inline int digitalRead(int pin) { return pin == 0 ? hostBootLevel : HIGH; }
inline uint32_t esp_random() { return 42; }

inline uint32_t micros() { return hostMs*1000; }
