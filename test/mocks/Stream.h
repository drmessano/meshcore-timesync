#pragma once

// Native stand-in for Arduino's Stream: MeshCore's Utils.h only needs the type for printHex().
class Stream {
public:
  virtual ~Stream() { }
  virtual size_t write(uint8_t c) { return 1; }
  size_t print(const char* s) { return 0; }
  size_t print(char c) { return 1; }
};
