#include "diagnostic_log.h"
#include "hw_sys.h"
#include "pin_config.h"
#include "build_info.h"
#include <Arduino.h>
#include <SD_MMC.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <atomic>
#include <stdarg.h>

namespace {
constexpr size_t QueueDepth = 128, TextSize = 640, BatchSize = 8192;
constexpr uint32_t SegmentBytes = 16 * 1024 * 1024, ReserveBytes = 32 * 1024 * 1024;
enum class State { Buffering, Recording, NoCard, Error, Full, Closed };
struct Record {
  uint64_t ms;
  uint32_t seq;
  bool gpx, truncated;
  char tag[16], text[TextSize];
};
QueueHandle_t queue = nullptr;
StaticQueue_t queueControl;
std::atomic<State> state{State::Buffering};
std::atomic<uint32_t> sequence{0}, dropped{0}, written{0}, bytesWritten{0}, syncs{0}, writeWorstUs{0};
std::atomic<bool> stopping{false}, tailRequested{false};
File logFile, gpxFile;
bool gpxFailed = false;
portMUX_TYPE pathMux = portMUX_INITIALIZER_UNLOCKED;
char session[56] = {}, path[96] = {}, gpxPath[96] = {};
uint32_t segment = 0, segmentSize = 0;
uint8_t batch[BatchSize];
size_t batchUsed = 0;

bool enqueue(Record &record) {
  if (!diagnosticEnabled()) return false;
  record.ms = esp_timer_get_time() / 1000;
  record.seq = ++sequence;
  if (xQueueSend(queue, &record, 0) == pdTRUE) return true;
  ++dropped;
  return false;
}

void stopWith(State reason) {
  state.store(reason);
  Serial.printf("[LOG] stopped state=%d path=%s\n", int(reason), path);
}

bool openSegment() {
  char nextPath[sizeof(path)];
  do {
    snprintf(nextPath, sizeof(nextPath), "/roundobd/%s_%03lu.jsonl", session, (unsigned long)segment);
    if (!SD_MMC.exists(nextPath)) break;
    ++segment;
  } while (true);
  portENTER_CRITICAL(&pathMux);memcpy(path, nextPath, sizeof(path));portEXIT_CRITICAL(&pathMux);
  logFile = SD_MMC.open(path, FILE_WRITE);
  segmentSize = 0;
  if (!logFile) { stopWith(State::Error); return false; }
  return true;
}

bool flushBatch() {
  if (!batchUsed) return true;
  uint32_t started = micros();
  size_t sent = logFile.write(batch, batchUsed);
  uint32_t elapsed = micros() - started;
  writeWorstUs.store(max(writeWorstUs.load(), elapsed));
  bytesWritten.fetch_add(sent);
  segmentSize += sent;
  bool complete = sent == batchUsed;
  batchUsed = 0;
  if (!complete) stopWith(State::Error);
  return complete;
}

// Escaping happens on the storage task, never in a BLE callback or the frame loop.
size_t encode(const Record &record, char *out, size_t capacity) {
  int header = snprintf(out, capacity, "{\"ms\":%llu,\"seq\":%lu,\"tag\":\"%s\",\"truncated\":%s,\"text\":\"",
                        (unsigned long long)record.ms, (unsigned long)record.seq,
                        record.tag, record.truncated ? "true" : "false");
  if (header < 0 || size_t(header) >= capacity) return 0;
  size_t used = header;
  const char hex[] = "0123456789abcdef";
  for (const unsigned char *p = (const unsigned char *)record.text; *p; ++p) {
    unsigned utf8 = *p >= 0xc2 && *p <= 0xdf ? 2 : *p >= 0xe0 && *p <= 0xef ? 3 : *p >= 0xf0 && *p <= 0xf4 ? 4 : 0;
    for (unsigned i=1; i<utf8; ++i) if ((p[i]&0xc0)!=0x80) { utf8=0;break; }
    if ((utf8==3 && ((*p==0xe0 && p[1]<0xa0) || (*p==0xed && p[1]>=0xa0))) ||
        (utf8==4 && ((*p==0xf0 && p[1]<0x90) || (*p==0xf4 && p[1]>=0x90)))) utf8=0;
    bool escape = *p < 32 || (*p >= 128 && !utf8);
    size_t needed = escape ? 6 : utf8 ? utf8 : (*p == '"' || *p == '\\') ? 2 : 1;
    if (used + needed + 4 > capacity) return 0;
    if (escape) {
      out[used++]='\\';out[used++]='u';out[used++]='0';out[used++]='0';
      out[used++]=hex[*p >> 4];out[used++]=hex[*p & 15];
    } else if (utf8) {
      memcpy(out+used,p,utf8);used+=utf8;p+=utf8-1;
    } else {
      if (*p == '"' || *p == '\\') out[used++]='\\';
      out[used++]=*p;
    }
  }
  memcpy(out + used, "\"}\n", 3);
  return used + 3;
}

void appendPoint(const Record &record) {
  if (gpxFailed) return;
  if (!gpxFile) {
    gpxFile = SD_MMC.open(gpxPath, FILE_WRITE);
    if (gpxFile) gpxFile.print("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"RoundOBD\" xmlns=\"http://www.topografix.com/GPX/1/1\"><trk><name>WarmTrail</name><trkseg>\n");
  }
  if (!gpxFile) { gpxFailed=true;diagnosticLog("GPX", "open failed");return; }
  size_t length = strlen(record.text);
  bool ok = gpxFile.write((const uint8_t *)record.text, length) == length;
  size_t tail = gpxFile.position();
  constexpr char closing[] = "</trkseg></trk></gpx>\n";
  ok = gpxFile.print(closing) == sizeof(closing)-1 && ok;
  gpxFile.flush();
  ok = gpxFile.seek(tail) && ok;
  if (ok) ++gHw.gpxPointsSaved;
  else { gpxFile.close();gpxFailed=true;diagnosticLog("GPX", "write failed"); }
}

bool enoughSpace() {
  uint64_t total = SD_MMC.totalBytes(), used = SD_MMC.usedBytes();
  if (total <= used || total - used < ReserveBytes) { stopWith(State::Full); return false; }
  return true;
}

void storageTask(void *) {
  if (!SD_MMC.mkdir("/roundobd") && !SD_MMC.exists("/roundobd")) stopWith(State::Error);
  if (state.load() == State::Buffering && enoughSpace() && openSegment()) state.store(State::Recording);
  snprintf(gpxPath, sizeof(gpxPath), "/gpx/hike_%s_%03lu.gpx", session, (unsigned long)segment);
  Serial.printf("[LOG] state=%d path=%s\n", int(state.load()), path);
  uint32_t lastSync = millis(), lastSpace = lastSync;
  Record record;
  char encoded[4096];
  while (state.load() == State::Recording) {
    if (xQueueReceive(queue, &record, pdMS_TO_TICKS(50)) == pdTRUE) {
      if (record.gpx) appendPoint(record);
      else {
        size_t size = encode(record, encoded, sizeof(encoded));
        if (!size) { ++dropped; continue; }
        if (segmentSize + batchUsed + size > SegmentBytes) {
          if (!flushBatch()) break;
          logFile.flush();logFile.close();++segment;
          if (!enoughSpace() || !openSegment()) break;
        }
        if (batchUsed + size > sizeof(batch) && !flushBatch()) break;
        memcpy(batch + batchUsed, encoded, size);batchUsed += size;++written;
      }
    }
    uint32_t now = millis();
    if (now - lastSync >= 2000 || tailRequested.load() || stopping.load()) {
      if (!flushBatch()) break;
      logFile.flush();++syncs;lastSync = now;
      if (!stopping.load()) diagnosticLog("LOGGER", "queued=%u dropped=%lu records=%lu bytes=%lu syncs=%lu write_worst_us=%lu",
        unsigned(uxQueueMessagesWaiting(queue)),(unsigned long)dropped.load(),(unsigned long)written.load(),
        (unsigned long)bytesWritten.load(),(unsigned long)syncs.load(),(unsigned long)writeWorstUs.load());
    }
    if (tailRequested.exchange(false)) {
      File input = SD_MMC.open(path, FILE_READ);
      Serial.println("[LOG TAIL BEGIN]");
      if (input) {
        size_t length = input.size();input.seek(length > 2048 ? length - 2048 : 0);
        uint8_t data[64];
        while (input.available()) {
          size_t n = input.read(data, sizeof(data));
          if (!n) break;
          Serial.write(data, n);vTaskDelay(pdMS_TO_TICKS(3));
        }
        input.close();
      }
      Serial.println("\n[LOG TAIL END]");
    }
    if (now - lastSpace >= 30000) { lastSpace=now;if (!enoughSpace()) break; }
    if (stopping.load() && !uxQueueMessagesWaiting(queue)) break;
  }
  if (logFile) { logFile.flush();logFile.close(); }
  if (gpxFile) gpxFile.close();
  if (state.load()==State::Recording) state.store(State::Closed);
  vTaskDelete(nullptr);
}
} // namespace

void diagnosticInit() {
  auto *memory = (uint8_t *)heap_caps_malloc(QueueDepth * sizeof(Record), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (memory) queue = xQueueCreateStatic(QueueDepth, sizeof(Record), memory, &queueControl);
  if (!queue) { if (memory) free(memory);state.store(State::Error);return; }
  diagnosticLog("BOOT", "fw=%s board=%s reset_reason=%d build_epoch=%lu schema=1 queue_depth=%u flush_ms=2000",
                FW_VERSION, BOARD_NAME, int(esp_reset_reason()), (unsigned long)FW_BUILD_EPOCH, unsigned(QueueDepth));
}

void diagnosticStart(bool mounted) {
  if (!mounted) { state.store(State::NoCard);return; }
  if (!queue) return;
  int y,m,d,wd,h,n,s;hwGetLocalTime(y,m,d,wd,h,n,s);
  snprintf(session, sizeof(session), "%04d%02d%02d_%02d%02d%02d_%08lx", y,m,d,h,n,s,(unsigned long)esp_random());
  if (xTaskCreatePinnedToCore(storageTask, "tf_log", 12288, nullptr, 1, nullptr, 0) != pdPASS) stopWith(State::Error);
}

bool diagnosticEnabled() {
  State value = state.load();
  return queue && !stopping.load() && (value == State::Buffering || value == State::Recording);
}

void diagnosticLog(const char *tag, const char *format, ...) {
  if (!diagnosticEnabled()) return;
  Record record{};snprintf(record.tag, sizeof(record.tag), "%s", tag);
  va_list args;va_start(args, format);
  int size = vsnprintf(record.text, sizeof(record.text), format, args);va_end(args);
  record.truncated = size < 0 || size >= int(sizeof(record.text));
  enqueue(record);
}

void diagnosticPrintf(const char *format, ...) {
  char text[TextSize];va_list args;va_start(args, format);
  int size = vsnprintf(text, sizeof(text), format, args);va_end(args);
  Serial.print(text);
  diagnosticLog("EVENT", "%s%s", text, size >= int(sizeof(text)) ? " [truncated]" : "");
}
void diagnosticPrintln(const char *text) { Serial.println(text);diagnosticLog("EVENT", "%s", text); }

void diagnosticGpxPoint(double lat, double lon, float alt) {
  if (!diagnosticEnabled()) return;
  Record record{};record.gpx=true;
  snprintf(record.text, sizeof(record.text), "<trkpt lat=\"%.6f\" lon=\"%.6f\"><ele>%.1f</ele></trkpt>\n", lat,lon,alt);
  enqueue(record);
}

void diagnosticStatus() {
  char currentPath[sizeof(path)];
  portENTER_CRITICAL(&pathMux);memcpy(currentPath,path,sizeof(path));portEXIT_CRITICAL(&pathMux);
  Serial.printf("[LOG] state=%d path=%s queued=%u records=%lu bytes=%lu dropped=%lu syncs=%lu write_worst_us=%lu\n",
                int(state.load()), currentPath, queue ? unsigned(uxQueueMessagesWaiting(queue)) : 0,
                (unsigned long)written.load(), (unsigned long)bytesWritten.load(), (unsigned long)dropped.load(),
                (unsigned long)syncs.load(), (unsigned long)writeWorstUs.load());
}
void diagnosticTail() { tailRequested.store(true); }
void diagnosticStop() {
  diagnosticLog("POWER", "shutdown requested");stopping.store(true);
  uint32_t started=millis();
  while (state.load() == State::Recording && millis()-started < 2000) delay(10);
}
