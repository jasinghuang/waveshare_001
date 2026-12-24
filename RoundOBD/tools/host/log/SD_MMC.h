#pragma once
#include "Arduino.h"
#include <map>
#include <memory>
#include <assert.h>
inline bool inStorageTask=false,shortWrite=false;
inline unsigned fileWrites=0,flushes=0;
constexpr const char *FILE_WRITE="w",*FILE_READ="r";
class File {
  std::shared_ptr<std::string> content;
  size_t offset=0;
public:
  File()=default;
  File(std::shared_ptr<std::string> data):content(data) {}
  explicit operator bool() const { return bool(content); }
  size_t write(const uint8_t *data,size_t n) {
    assert(inStorageTask);++fileWrites;
    if(shortWrite && n) --n;
    if(offset+n>content->size()) content->resize(offset+n);
    content->replace(offset,n,(const char*)data,n);offset+=n;return n;
  }
  size_t print(const char *s) { return write((const uint8_t*)s,strlen(s)); }
  void flush() { assert(inStorageTask);++flushes; }
  void close() { assert(inStorageTask);content.reset(); }
  size_t size() { return content->size(); }
  size_t position() { return offset; }
  bool seek(size_t next) { assert(inStorageTask);offset=next;return true; }
  bool available() { return offset<content->size(); }
  size_t read(uint8_t *out,size_t n) {
    assert(inStorageTask);n=min(n,content->size()-offset);memcpy(out,content->data()+offset,n);offset+=n;return n;
  }
};
struct FakeSD {
  std::map<std::string,std::shared_ptr<std::string>> files;
  uint64_t total=256ULL*1024*1024,used=1024*1024;
  bool openFails=false;
  bool mkdir(const char *) { assert(inStorageTask);return true; }
  bool exists(const char *path) { assert(inStorageTask);return files.count(path); }
  uint64_t totalBytes() { assert(inStorageTask);return total; }
  uint64_t usedBytes() { assert(inStorageTask);return used; }
  File open(const char *path,const char *mode) {
    assert(inStorageTask);
    if(openFails) return {};
    if(!strcmp(mode,FILE_READ)) return files.count(path)?File(files[path]):File{};
    auto data=std::make_shared<std::string>();files[path]=data;return File(data);
  }
} inline SD_MMC;
