#pragma once
#include "../Arduino.h"
#include <deque>
#include <vector>
#include <string>
#include <functional>
#include <stdarg.h>

constexpr int pdTRUE=1, pdPASS=1;
using portMUX_TYPE=int;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) ((void)0)
#define portEXIT_CRITICAL(x) ((void)0)
inline int pdMS_TO_TICKS(int value) { return value; }
struct FakeQueue { size_t capacity,size;std::deque<std::vector<uint8_t>> items; };
using QueueHandle_t=FakeQueue*;
struct StaticQueue_t {};
inline void *queueMemory=nullptr;
inline QueueHandle_t xQueueCreateStatic(size_t capacity,size_t size,uint8_t *memory,StaticQueue_t*) {
  queueMemory=memory;return new FakeQueue{capacity,size,{}};
}
inline int xQueueSend(QueueHandle_t q,const void *item,int wait) {
  if(wait || q->items.size()>=q->capacity) return 0;
  const auto *bytes=(const uint8_t*)item;
  q->items.emplace_back(bytes,bytes+q->size);return 1;
}
inline std::function<void()> onReceive;
inline int xQueueReceive(QueueHandle_t q,void *item,int wait) {
  if(onReceive) onReceive();
  if(q->items.empty()) { hostMs+=wait;return 0; }
  memcpy(item,q->items.front().data(),q->size);q->items.pop_front();return 1;
}
inline unsigned uxQueueMessagesWaiting(QueueHandle_t q) { return q->items.size(); }
inline int xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,void*,int) { return 1; }
struct TaskEnded {};
inline void vTaskDelete(void*) { throw TaskEnded{}; }
inline void vTaskDelay(int ms) { hostMs+=ms; }
struct FakeSerial {
  std::string output;
  void print(const char *s) { output+=s; }
  void println(const char *s) { output+=s;output+='\n'; }
  void write(const uint8_t *s,size_t n) { output.append((const char*)s,n); }
  void printf(const char *format,...) { char text[4096];va_list args;va_start(args,format);vsnprintf(text,sizeof(text),format,args);va_end(args);output+=text; }
};
inline FakeSerial Serial;
