#include "MotionScroller.h"

#include <math.h>

void MotionScroller::begin(const MotionScrollerConfig& config) {
  config_ = config;
  reset();
}

void MotionScroller::reset() {
  pressStartMs_ = 0;
  lastSampleMs_ = 0;
  pressed_ = false;
  active_ = false;
  referenceSet_ = false;
  velocityX_ = 0;
  velocityY_ = 0;
}

MotionScrollResult MotionScroller::update(bool pressed, bool imuAvailable, uint32_t nowMs) {
  MotionScrollResult result;

  if (pressed && !pressed_) {
    pressed_ = true;
    active_ = false;
    pressStartMs_ = nowMs;
    lastSampleMs_ = nowMs;
    velocityX_ = 0;
    velocityY_ = 0;
    referenceSet_ = false;
    if (imuAvailable) {
      captureReference();
    }
  }

  if (!pressed && pressed_) {
    result.shortClick = !active_ && static_cast<uint32_t>(nowMs - pressStartMs_) < config_.holdMs;
    reset();
    return result;
  }

  if (!pressed_) {
    return result;
  }

  if (!active_ && static_cast<uint32_t>(nowMs - pressStartMs_) >= config_.holdMs) {
    active_ = true;
    if (imuAvailable && !referenceSet_) {
      captureReference();
    }
  }

  if (!active_ || !imuAvailable || !referenceSet_) {
    return result;
  }

  result.active = true;
  if (static_cast<uint32_t>(nowMs - lastSampleMs_) < config_.sampleMs) {
    return result;
  }
  lastSampleMs_ = nowMs;

  float x, y, z;
  if (!readAccel(x, y, z)) {
    return result;
  }

  const float norm = sqrtf(refX_ * refX_ + refY_ * refY_ + refZ_ * refZ_);
  if (norm <= 0.001f) {
    return result;
  }

  const float normalX = refX_ / norm;
  const float normalY = refY_ / norm;
  const float normalZ = refZ_ / norm;
  const float projection = x * normalX + y * normalY + z * normalZ;
  const float tangentX = x - projection * normalX;
  const float tangentY = y - projection * normalY;

  const float rawX = config_.swapAxes ? tangentY : tangentX;
  const float rawY = config_.swapAxes ? tangentX : tangentY;
  float forceX = rawX * config_.screenXSign;
  float forceY = rawY * config_.screenYSign;
  if (fabsf(forceX) < config_.deadZone) {
    forceX = 0;
  }
  if (fabsf(forceY) < config_.deadZone) {
    forceY = 0;
  }

  result.deltaX = stepAxis(forceX, velocityX_);
  result.deltaY = stepAxis(forceY, velocityY_);
  return result;
}

bool MotionScroller::readAccel(float& x, float& y, float& z) {
  return M5.Imu.getAccel(&x, &y, &z);
}

void MotionScroller::captureReference() {
  referenceSet_ = readAccel(refX_, refY_, refZ_);
}

int16_t MotionScroller::stepAxis(float force, float& velocity) {
  velocity = (velocity + force * config_.acceleration) * config_.friction;
  if (velocity > config_.maxSpeed) {
    velocity = config_.maxSpeed;
  } else if (velocity < -config_.maxSpeed) {
    velocity = -config_.maxSpeed;
  }

  if (fabsf(velocity) < 1.0f) {
    return 0;
  }
  return static_cast<int16_t>(velocity);
}
