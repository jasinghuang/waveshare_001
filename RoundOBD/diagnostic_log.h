#pragma once
#include <stdint.h>

#ifdef ARDUINO
void diagnosticInit();
void diagnosticStart(bool mounted);
bool diagnosticEnabled();
void diagnosticLog(const char *tag, const char *format, ...) __attribute__((format(printf,2,3)));
void diagnosticPrintf(const char *format, ...) __attribute__((format(printf,1,2)));
void diagnosticPrintln(const char *text);
void diagnosticStatus();
void diagnosticTail();
void diagnosticStop();
void diagnosticGpxPoint(double lat, double lon, float alt);
#else
inline bool diagnosticEnabled() { return false; }
inline void diagnosticLog(const char *, const char *, ...) {}
inline void diagnosticPrintf(const char *, ...) {}
inline void diagnosticPrintln(const char *) {}
#endif
