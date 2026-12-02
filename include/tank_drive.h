#pragma once
#include <string.h>
#include "command_gate.h"

struct WheelDirections {
  int8_t left;
  int8_t right;
};

inline bool parseDriveDirection(const char* direction, WheelDirections& wheels) {
  if (strcmp(direction, "forward") == 0) wheels = {1, 1};
  else if (strcmp(direction, "backward") == 0) wheels = {-1, -1};
  else if (strcmp(direction, "left") == 0) wheels = {-1, 1};
  else if (strcmp(direction, "right") == 0) wheels = {1, -1};
  else return false;
  return true;
}

inline bool parseDrivePower(const char* text, uint8_t& power) {
  unsigned value = 0;
  for (; *text; ++text) {
    if (*text < '0' || *text > '9') return false;
    value = value * 10 + (*text - '0');
    if (value > 100) return false;
  }
  if (value == 0) return false;
  power = value;
  return true;
}

// Each accepted command grants a short, single-use window for the next one.
class DriveLease {
 public:
  explicit DriveLease(uint32_t boot) : gate_(boot) {}
  uint32_t boot() const { return gate_.boot(); }
  uint32_t version() const { return gate_.version(); }
  uint32_t sessionVersion() const { return sessionVersion_; }

  bool offer(uint32_t now) {
    if (state_ == State::Driving) return false;
    gate_.stop();
    sessionVersion_ = gate_.version();
    state_ = State::Offered;
    updatedAt_ = now;
    return true;
  }

  bool start(uint32_t now, uint32_t version) {
    return update(State::Offered, now, version);
  }

  bool renew(uint32_t now, uint32_t version) {
    return update(State::Driving, now, version);
  }

  bool expire(uint32_t now) {
    if (state_ == State::Idle || !timedOut(now)) return false;
    stop();
    return true;
  }

  bool stop(uint32_t sessionVersion) {
    if (state_ == State::Idle || sessionVersion != sessionVersion_) return false;
    stop();
    return true;
  }

  void stop() {
    gate_.stop();
    state_ = State::Idle;
  }

 private:
  enum class State { Idle, Offered, Driving };

  bool timedOut(uint32_t now) const { return now - updatedAt_ >= 1000; }

  bool update(State expected, uint32_t now, uint32_t version) {
    if (state_ != expected || timedOut(now) || !gate_.accept(gate_.boot(), version)) return false;
    state_ = State::Driving;
    updatedAt_ = now;
    return true;
  }

  CommandGate gate_;
  State state_ = State::Idle;
  uint32_t sessionVersion_ = 0;
  uint32_t updatedAt_ = 0;
};
