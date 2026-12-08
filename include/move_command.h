#pragma once
#include <stdint.h>
#include <limits.h>

class StepCounter {
 public:
  void step(int8_t direction) {
    if (direction > 0 && steps_ < INT32_MAX) ++steps_;
    if (direction < 0 && steps_ > INT32_MIN) --steps_;
  }
  int32_t steps() const { return steps_; }

 private:
  int32_t steps_ = 0;
};

class MotorMove {
 public:
  bool start(uint32_t steps) {
    if (remaining_ || !steps) return false;
    remaining_ = steps;
    return true;
  }
  void stop() { remaining_ = 0; }
  bool busy() const { return remaining_ != 0; }
  void step() { if (remaining_) --remaining_; }

 private:
  uint32_t remaining_ = 0;
};

inline bool parseRevolutions(const char* input, uint32_t& steps) {
  if (!input || !*input) return false;
  uint32_t revolutions = 0;
  for (const char* p = input; *p; ++p) {
    if (*p < '0' || *p > '9') return false;
    revolutions = revolutions * 10 + static_cast<uint32_t>(*p - '0');
    if (revolutions > 1000) return false;
  }
  if (revolutions == 0) return false;
  steps = revolutions * 48;
  return true;
}

inline bool parseSpeed(const char* input, uint32_t& intervalUs) {
  if (!input || !*input) return false;
  uint32_t rpm = 0;
  for (const char* p = input; *p; ++p) {
    if (*p < '0' || *p > '9') return false;
    rpm = rpm * 10 + static_cast<uint32_t>(*p - '0');
    if (rpm > 250) return false;
  }
  if (rpm < 25) return false;
  intervalUs = 60000000UL / (rpm * 48UL);
  return true;
}
