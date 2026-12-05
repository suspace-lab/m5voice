#pragma once

#include <Arduino.h>
#include <M5Unified.h>

#include "../../vpet/firmware/VPet.h"

enum class HomePetMood : uint8_t {
  Normal,
  Listening,
  Thinking,
};

struct HomePetControllerConfig {
  int16_t statusBarHeight = 12;
  uint8_t scale = 2;
  uint16_t backgroundColor = TFT_BLACK;
  uint32_t tiredAfterIdleMs = 45000;
};

class HomePetController {
 public:
  void begin(uint32_t nowMs, const HomePetControllerConfig& config = HomePetControllerConfig{});
  void resetForHome(uint32_t nowMs);
  void setSystemMood(HomePetMood mood, uint32_t nowMs);
  void notifyInteraction(uint32_t nowMs);
  void forceRedraw();
  void update(uint32_t nowMs, bool imuAvailable);
  void draw(M5GFX& display);

  int16_t x() const { return posX_; }
  int16_t y() const { return config_.statusBarHeight + 2; }
  int16_t width() const { return pet_.width(); }
  int16_t height() const { return pet_.height(); }
  int16_t bottom() const { return y() + height(); }

 private:
  int16_t leftBound() const;
  int16_t rightBound() const;
  int16_t centerX() const;
  uint32_t randomWalkDuration() const;
  void scheduleDirection(uint32_t nowMs);
  bool readMotion(bool imuAvailable, bool& moved, bool& shook, int8_t& tiltDirection);
  void updateNormal(uint32_t nowMs, bool moved, bool shook, int8_t tiltDirection);
  void updateListening(uint32_t nowMs);
  void updateThinking(uint32_t nowMs);
  void moveToward(int16_t targetX);
  void setPose(vpet::VPetPose pose, uint32_t nowMs);
  void clearPrevious(M5GFX& display, int16_t currentX, int16_t currentY);
  void resetDrawCache();

  HomePetControllerConfig config_;
  vpet::VPet pet_;
  HomePetMood mood_ = HomePetMood::Normal;
  uint32_t lastUpdateMs_ = 0;
  uint32_t lastStepMs_ = 0;
  uint32_t nextDirectionChangeMs_ = 0;
  uint32_t reactionUntilMs_ = 0;
  uint32_t pauseUntilMs_ = 0;
  uint32_t nextIdleReactionMs_ = 0;
  uint32_t lastMoodFrameMs_ = 0;
  int16_t posX_ = 0;
  int8_t direction_ = 1;
  int8_t tiltStep_ = 1;
  bool accelSet_ = false;
  float lastAccX_ = 0;
  float lastAccY_ = 0;
  float lastAccZ_ = 0;
  int16_t lastDrawX_ = INT16_MIN;
  int16_t lastDrawY_ = INT16_MIN;
};
