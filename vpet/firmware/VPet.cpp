#include "VPet.h"

#include <pgmspace.h>

#include "VPetDefaultAssets.h"

namespace vpet {
namespace {

uint32_t boundedRandomDelay(uint32_t minDelayMs, uint32_t maxDelayMs) {
  if (maxDelayMs <= minDelayMs) {
    return minDelayMs;
  }
  return minDelayMs + random(maxDelayMs - minDelayMs + 1);
}

bool elapsed(uint32_t nowMs, uint32_t sinceMs, uint32_t intervalMs) {
  return static_cast<uint32_t>(nowMs - sinceMs) >= intervalMs;
}

}  // namespace

void VPet::begin(uint32_t nowMs, const VPetConfig& config) {
  config_ = config;
  lastMotionMs_ = nowMs;
  lastWalkFrameMs_ = nowMs;
  attacking_ = false;
  attackUntilMs_ = 0;
  setPose(VPetPose::Walk0);
  scheduleNextAttack(nowMs);
  dirty_ = true;
}

void VPet::update(uint32_t nowMs, bool deviceMoved) {
  if (deviceMoved) {
    notifyMotion(nowMs);
  }

  const bool tired = elapsed(nowMs, lastMotionMs_, config_.tiredAfterIdleMs);
  if (tired) {
    attacking_ = false;
    setPose(VPetPose::Tired);
    return;
  }

  if (attacking_) {
    if (static_cast<int32_t>(nowMs - attackUntilMs_) < 0) {
      setPose(VPetPose::Attack);
      return;
    }
    attacking_ = false;
    scheduleNextAttack(nowMs);
    setPose(VPetPose::Walk0);
    lastWalkFrameMs_ = nowMs;
  }

  if (static_cast<int32_t>(nowMs - nextAttackMs_) >= 0) {
    attacking_ = true;
    attackUntilMs_ = nowMs + config_.attackDurationMs;
    setPose(VPetPose::Attack);
    return;
  }

  if (elapsed(nowMs, lastWalkFrameMs_, config_.walkFrameMs)) {
    lastWalkFrameMs_ = nowMs;
    setPose(pose_ == VPetPose::Walk0 ? VPetPose::Walk1 : VPetPose::Walk0);
  }
}

void VPet::notifyMotion(uint32_t nowMs) {
  lastMotionMs_ = nowMs;
  if (pose_ == VPetPose::Tired) {
    setPose(VPetPose::Walk0);
    lastWalkFrameMs_ = nowMs;
    scheduleNextAttack(nowMs);
  }
}

void VPet::draw(M5GFX& display, int16_t x, int16_t y, bool clearBackground) {
  if (clearBackground) {
    display.fillRect(x, y, width(), height(), config_.backgroundColor);
  }
  drawFrame(display, x, y, frameIndexForPose());
  dirty_ = false;
}

void VPet::showPose(VPetPose pose, uint32_t nowMs, bool resetWalkFrameTimer) {
  attacking_ = false;
  if (resetWalkFrameTimer) {
    lastWalkFrameMs_ = nowMs;
  }
  setPose(pose);
}

void VPet::setFacingRight(bool facingRight) {
  if (config_.faceRight == facingRight) {
    return;
  }
  config_.faceRight = facingRight;
  dirty_ = true;
}

void VPet::setPetIndex(uint8_t petIndex) {
  if (assets::kPetCount == 0) {
    return;
  }
  petIndex %= assets::kPetCount;
  if (petIndex_ == petIndex) {
    return;
  }
  petIndex_ = petIndex;
  dirty_ = true;
}

uint8_t VPet::petCount() const {
  return assets::kPetCount;
}

uint8_t VPet::width() const {
  return assets::kFrameWidth * config_.scale;
}

uint8_t VPet::height() const {
  return assets::kFrameHeight * config_.scale;
}

void VPet::scheduleNextAttack(uint32_t nowMs) {
  nextAttackMs_ =
      nowMs + boundedRandomDelay(config_.attackMinIntervalMs, config_.attackMaxIntervalMs);
}

void VPet::setPose(VPetPose pose) {
  if (pose_ == pose) {
    return;
  }
  pose_ = pose;
  dirty_ = true;
}

uint8_t VPet::frameIndexForPose() const {
  switch (pose_) {
    case VPetPose::Walk0:
      return assets::kFrameWalk0;
    case VPetPose::Walk1:
      return assets::kFrameWalk1;
    case VPetPose::Attack:
      return assets::kFrameAttack;
    case VPetPose::Tired:
      return assets::kFrameTired;
  }
  return assets::kFrameWalk0;
}

void VPet::drawFrame(M5GFX& display, int16_t x, int16_t y, uint8_t frameIndex) {
  for (uint8_t sy = 0; sy < assets::kFrameHeight; ++sy) {
    for (uint8_t sx = 0; sx < assets::kFrameWidth; ++sx) {
      const uint16_t pixelIndex = sy * assets::kFrameWidth + sx;
      const uint8_t alpha =
          pgm_read_byte(&assets::kFrameAlpha[petIndex_][frameIndex][pixelIndex / 8]);
      if ((alpha & (1 << (pixelIndex % 8))) == 0) {
        continue;
      }

      const uint8_t drawX = config_.faceRight ? (assets::kFrameWidth - 1 - sx) : sx;
      const uint16_t color =
          pgm_read_word(&assets::kFramePixels[petIndex_][frameIndex][pixelIndex]);
      display.fillRect(
          x + drawX * config_.scale,
          y + sy * config_.scale,
          config_.scale,
          config_.scale,
          color);
    }
  }
}

}  // namespace vpet
