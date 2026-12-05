#pragma once

#include <Arduino.h>
#include <M5GFX.h>

namespace vpet {

enum class VPetPose : uint8_t {
  Walk0,
  Walk1,
  Attack,
  Tired,
};

struct VPetConfig {
  uint8_t scale = 2;
  uint16_t backgroundColor = TFT_BLACK;
  bool faceRight = false;

  uint32_t walkFrameMs = 450;
  uint32_t attackDurationMs = 900;
  uint32_t attackMinIntervalMs = 8000;
  uint32_t attackMaxIntervalMs = 18000;
  uint32_t tiredAfterIdleMs = 45000;
};

class VPet {
 public:
  void begin(uint32_t nowMs, const VPetConfig& config = VPetConfig{});
  void update(uint32_t nowMs, bool deviceMoved);
  void notifyMotion(uint32_t nowMs);
  void draw(M5GFX& display, int16_t x, int16_t y, bool clearBackground = true);
  void showPose(VPetPose pose, uint32_t nowMs, bool resetWalkFrameTimer = false);
  void setFacingRight(bool facingRight);
  void setPetIndex(uint8_t petIndex);

  bool dirty() const { return dirty_; }
  void markDirty() { dirty_ = true; }
  VPetPose pose() const { return pose_; }
  uint8_t petIndex() const { return petIndex_; }
  uint8_t petCount() const;
  uint8_t width() const;
  uint8_t height() const;
  uint8_t scale() const { return config_.scale; }

 private:
  void scheduleNextAttack(uint32_t nowMs);
  void setPose(VPetPose pose);
  uint8_t frameIndexForPose() const;
  void drawFrame(M5GFX& display, int16_t x, int16_t y, uint8_t frameIndex);

  VPetConfig config_;
  VPetPose pose_ = VPetPose::Walk0;
  uint8_t petIndex_ = 0;
  uint32_t lastMotionMs_ = 0;
  uint32_t lastWalkFrameMs_ = 0;
  uint32_t nextAttackMs_ = 0;
  uint32_t attackUntilMs_ = 0;
  bool attacking_ = false;
  bool dirty_ = true;
};

}  // namespace vpet
