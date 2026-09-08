#pragma once
/* An in-memory filesystem: the config write is a real code path with a real
   failure branch, and the dashboard upload has one too. Nothing here needs the
   bytes to survive the process. */
#include "Arduino.h"
#include <map>

#define FILE_WRITE  "w"
#define FILE_APPEND "a"

class File {
 public:
  File() {}
  File(std::string* b, bool append) : buf(b) { if (b && !append) b->clear(); }
  operator bool() const { return buf != 0; }
  size_t print(const char* s) { if (buf) *buf += s; return s ? strlen(s) : 0; }
  size_t write(uint8_t c) { if (buf) buf->push_back((char)c); return 1; }
  size_t write(const uint8_t* p, size_t n) { if (buf) buf->append((const char*)p, n); return n; }
  void   close() { buf = 0; }
  size_t size() const { return buf ? buf->size() : 0; }
 private:
  std::string* buf = 0;
};

class LittleFSClass {
 public:
  bool begin(bool = false) { return true; }
  bool mkdir(const char*) { return true; }
  File open(const String& path, const char* mode = "r") { return open(path.c_str(), mode); }
  File open(const char* path, const char* mode = "r") {
    if (failNextOpen) { failNextOpen = false; return File(); }
    return File(&files[path], mode && mode[0] == 'a');
  }
  bool exists(const char* path) { return files.count(path) != 0; }

  /* so a test can take the failure branch */
  bool failNextOpen = false;
  std::map<std::string, std::string> files;
};
extern LittleFSClass LittleFS;
