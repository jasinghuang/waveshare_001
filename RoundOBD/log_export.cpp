#include <Arduino.h>
#include <SD_MMC.h>
#include <esp_crc.h>
#include <atomic>
#include "log_export.h"

namespace {
std::atomic<bool> busy{false};
char command[78];

bool sendFrame(const uint8_t *data, size_t size) {
  // A single CDC write keeps periodic serial diagnostics outside the data frame.
  uint32_t start = millis();
  while (Serial.availableForWrite() < int(size)) {
    if (millis()-start > 1500) return false;
    delay(1);
  }
  return Serial.write(data,size)==size;
}

void run(void *) {
  if (!strcmp(command,"list")) {
    File dir=SD_MMC.open("/roundobd");
    unsigned count=0;
    if (dir && dir.isDirectory()) {
      for (File file=dir.openNextFile();file;file=dir.openNextFile()) {
        if (file.isDirectory() || !String(file.name()).endsWith(".jsonl")) continue;
        char line[160];
        int n=snprintf(line,sizeof(line),"\n@FILE %s %u\n",file.name(),unsigned(file.size()));
        if (n>0 && n<int(sizeof(line))) {
          ++count;
          if (!sendFrame((const uint8_t*)line,n)) break;
        }
      }
      Serial.printf("\n@LIST %u\n",count);
    } else Serial.println("\n@ERROR directory");
  } else {
    char name[58]={}, extra;
    unsigned offset,limit;
    if (sscanf(command,"%57[a-zA-Z0-9_.] %u %u %c",name,&offset,&limit,&extra)==3 &&
        !strstr(name,"..") && String(name).endsWith(".jsonl")) {
      File file=SD_MMC.open(String("/roundobd/")+name);
      if (file && limit<=file.size() && offset<=limit && file.seek(offset)) {
        uint8_t frame[2100];
        while (offset<limit) {
          size_t n=min(2048U,limit-offset);
          if (file.read(frame+48,n)!=n) break;
          uint32_t crc=esp_crc32_le(0,frame+48,n);
          char header[48];
          int h=snprintf(header,sizeof(header),"\n@DATA %u %u %08lx\n",offset,unsigned(n),(unsigned long)crc);
          memcpy(frame+48-h,header,h);
          if (!sendFrame(frame+48-h,h+n)) break;
          offset+=n;
        }
        Serial.printf("\n@END %u\n",offset);
      } else Serial.println("\n@ERROR file");
    } else Serial.println("\n@ERROR request");
  }
  busy=false;
  vTaskDelete(nullptr);
}
}

void exportLogs(const char *request) {
  if (busy.exchange(true)) { Serial.println("\n@BUSY");return; }
  strlcpy(command,request,sizeof(command));
  if (xTaskCreatePinnedToCore(run,"tf_read",6144,nullptr,1,nullptr,0)!=pdPASS) {
    busy=false;Serial.println("\n@ERROR task");
  }
}
