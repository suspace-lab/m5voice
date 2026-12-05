#pragma once

#include <Arduino.h>
#include <M5Unified.h>

struct MotionScrollResult {
  bool shortClick = false;
  bool active = false;
  int16_t deltaX = 0;
  int16_t deltaY = 0;
};

struct MotionScrollerConfig {
  uint32_t holdMs = 500;
  uint32_t sampleMs = 50;
  float deadZone = 0.05f;
  float acceleration = 42.0f;
  float friction = 0.82f;
  float maxSpeed = 18.0f;
  int8_t screenXSign = 1;
  int8_t screenYSign = -1;
  bool swapAxes = false;
};

class MotionScroller {
 public:
  void begin(const MotionScrollerConfig& config = MotionScrollerConfig{});
  void reset();
  MotionScrollResult update(bool pressed, bool imuAvailable, uint32_t nowMs);

  bool active() const { return active_; }

 private:
  bool readAccel(float& x, float& y, float& z);
  void captureReference();
  int16_t stepAxis(float force, float& velocity);

  MotionScrollerConfig config_;
  uint32_t pressStartMs_ = 0;
  uint32_t lastSampleMs_ = 0;
  bool pressed_ = false;
  bool active_ = false;
  bool referenceSet_ = false;
  float refX_ = 0;
  float refY_ = 0;
  float refZ_ = 0;
  float velocityX_ = 0;
  float velocityY_ = 0;
};
