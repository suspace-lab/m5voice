#include "HomePetController.h"

#include <math.h>

namespace {
constexpr uint32_t kUpdateIntervalMs = 80;
constexpr uint32_t kStepIntervalMs = 110;
constexpr uint32_t kMinWalkMs = 1800;
constexpr uint32_t kMaxWalkMs = 5200;
constexpr uint32_t kReactionMs = 650;
constexpr uint32_t kCuriousMs = 900;
constexpr uint32_t kMoodFrameMs = 320;
constexpr uint32_t kIdleReactionMinMs = 4500;
constexpr uint32_t kIdleReactionMaxMs = 9000;
constexpr float kMoveThreshold = 0.08f;
constexpr float kShakeThreshold = 0.42f;
constexpr float kTiltThreshold = 0.12f;
constexpr float kFastTiltThreshold = 0.22f;

int16_t clampInt16(int16_t value, int16_t low, int16_t high) {
  if (value < low) {
    return low;
  }
  if (value > high) {
    return high;
  }
  return value;
}
}  // namespace

void HomePetController::begin(uint32_t nowMs, const HomePetControllerConfig& config) {
  config_ = config;

  vpet::VPetConfig petConfig;
  petConfig.scale = config_.scale;
  petConfig.backgroundColor = config_.backgroundColor;
  petConfig.tiredAfterIdleMs = config_.tiredAfterIdleMs;
  pet_.begin(nowMs, petConfig);

  resetForHome(nowMs);
}

void HomePetController::resetForHome(uint32_t nowMs) {
  const uint8_t petCount = pet_.petCount();
  if (petCount > 0) {
    pet_.setPetIndex(static_cast<uint8_t>(random(petCount)));
  }

  const int16_t left = leftBound();
  const int16_t right = rightBound();
  posX_ = right > left ? random(left, right + 1) : left;
  mood_ = HomePetMood::Normal;
  reactionUntilMs_ = 0;
  pauseUntilMs_ = 0;
  nextIdleReactionMs_ = nowMs + random(kIdleReactionMinMs, kIdleReactionMaxMs + 1);
  lastMoodFrameMs_ = nowMs;
  lastStepMs_ = nowMs;
  tiltStep_ = 1;
  accelSet_ = false;
  scheduleDirection(nowMs);
  pet_.notifyMotion(nowMs);
  pet_.markDirty();
  resetDrawCache();
}

void HomePetController::setSystemMood(HomePetMood mood, uint32_t nowMs) {
  if (mood_ == mood) {
    return;
  }

  mood_ = mood;
  reactionUntilMs_ = 0;
  pauseUntilMs_ = 0;
  lastMoodFrameMs_ = 0;
  if (mood_ != HomePetMood::Normal) {
    pet_.notifyMotion(nowMs);
  }
  pet_.markDirty();
}

void HomePetController::notifyInteraction(uint32_t nowMs) {
  pet_.notifyMotion(nowMs);
  if (mood_ == HomePetMood::Normal) {
    reactionUntilMs_ = nowMs + kReactionMs;
    pauseUntilMs_ = reactionUntilMs_;
    nextIdleReactionMs_ = nowMs + random(kIdleReactionMinMs, kIdleReactionMaxMs + 1);
    setPose(vpet::VPetPose::Attack, nowMs);
  }
}

void HomePetController::forceRedraw() {
  pet_.markDirty();
  resetDrawCache();
}

void HomePetController::update(uint32_t nowMs, bool imuAvailable) {
  if (static_cast<uint32_t>(nowMs - lastUpdateMs_) < kUpdateIntervalMs) {
    return;
  }
  lastUpdateMs_ = nowMs;

  bool moved = false;
  bool shook = false;
  int8_t tiltDirection = 0;
  readMotion(imuAvailable, moved, shook, tiltDirection);

  switch (mood_) {
    case HomePetMood::Listening:
      updateListening(nowMs);
      break;
    case HomePetMood::Thinking:
      updateThinking(nowMs);
      break;
    case HomePetMood::Normal:
    default:
      updateNormal(nowMs, moved, shook, tiltDirection);
      break;
  }
}

void HomePetController::draw(M5GFX& display) {
  if (!pet_.dirty()) {
    return;
  }

  const int16_t drawX = posX_;
  const int16_t drawY = y();
  display.startWrite();
  clearPrevious(display, drawX, drawY);
  pet_.draw(display, drawX, drawY, false);
  display.endWrite();

  lastDrawX_ = drawX;
  lastDrawY_ = drawY;
}

int16_t HomePetController::leftBound() const {
  return static_cast<int16_t>(M5.Display.width() / 10);
}

int16_t HomePetController::rightBound() const {
  const int16_t rightEdge = static_cast<int16_t>((M5.Display.width() * 9) / 10);
  const int16_t right = rightEdge - width();
  return right > leftBound() ? right : leftBound();
}

int16_t HomePetController::centerX() const {
  return static_cast<int16_t>((M5.Display.width() - width()) / 2);
}

uint32_t HomePetController::randomWalkDuration() const {
  return kMinWalkMs + random(kMaxWalkMs - kMinWalkMs + 1);
}

void HomePetController::scheduleDirection(uint32_t nowMs) {
  direction_ = random(2) == 0 ? -1 : 1;
  nextDirectionChangeMs_ = nowMs + randomWalkDuration();
  pet_.setFacingRight(direction_ > 0);
}

bool HomePetController::readMotion(
    bool imuAvailable,
    bool& moved,
    bool& shook,
    int8_t& tiltDirection) {
  if (!imuAvailable) {
    return false;
  }

  float x, y, z;
  if (!M5.Imu.getAccel(&x, &y, &z)) {
    return false;
  }

  if (!accelSet_) {
    lastAccX_ = x;
    lastAccY_ = y;
    lastAccZ_ = z;
    accelSet_ = true;
    return true;
  }

  const float dx = x - lastAccX_;
  const float dy = y - lastAccY_;
  const float dz = z - lastAccZ_;
  lastAccX_ = x;
  lastAccY_ = y;
  lastAccZ_ = z;

  const float energy = fabsf(dx) + fabsf(dy) + fabsf(dz);
  moved = energy > kMoveThreshold;
  shook = energy > kShakeThreshold;
  tiltStep_ = 1;

  // StickS3 portrait rotation(0): horizontal pet movement follows the same
  // swapped axis correction used by the menu scroller.
  if (fabsf(dy) > kTiltThreshold) {
    tiltDirection = dy > 0 ? 1 : -1;
    tiltStep_ = fabsf(dy) > kFastTiltThreshold ? 3 : 2;
  }
  return true;
}

void HomePetController::updateNormal(
    uint32_t nowMs,
    bool moved,
    bool shook,
    int8_t tiltDirection) {
  if (moved) {
    pet_.notifyMotion(nowMs);
  }

  if (shook) {
    reactionUntilMs_ = nowMs + kReactionMs;
    pauseUntilMs_ = reactionUntilMs_;
    nextIdleReactionMs_ = nowMs + random(kIdleReactionMinMs, kIdleReactionMaxMs + 1);
    setPose(vpet::VPetPose::Attack, nowMs);
  }

  if (static_cast<int32_t>(nowMs - reactionUntilMs_) < 0) {
    return;
  }

  if (static_cast<int32_t>(nowMs - nextIdleReactionMs_) >= 0) {
    pauseUntilMs_ = nowMs + kCuriousMs;
    reactionUntilMs_ = nowMs + kReactionMs;
    nextIdleReactionMs_ = nowMs + random(kIdleReactionMinMs, kIdleReactionMaxMs + 1);
    setPose(vpet::VPetPose::Attack, nowMs);
    return;
  }

  pet_.update(nowMs, false);
  if (pet_.pose() == vpet::VPetPose::Tired) {
    return;
  }

  if (tiltDirection != 0) {
    direction_ = tiltDirection;
    nextDirectionChangeMs_ = nowMs + randomWalkDuration();
    pet_.setFacingRight(direction_ > 0);
  } else if (static_cast<int32_t>(nowMs - nextDirectionChangeMs_) >= 0) {
    scheduleDirection(nowMs);
  }

  if (static_cast<uint32_t>(nowMs - lastStepMs_) < kStepIntervalMs) {
    return;
  }
  lastStepMs_ = nowMs;

  if (static_cast<int32_t>(nowMs - pauseUntilMs_) < 0) {
    return;
  }

  const int16_t previousX = posX_;
  posX_ += direction_ * tiltStep_;
  const int16_t left = leftBound();
  const int16_t right = rightBound();
  if (posX_ <= left) {
    posX_ = left;
    direction_ = 1;
    nextDirectionChangeMs_ = nowMs + randomWalkDuration();
    pet_.setFacingRight(true);
  } else if (posX_ >= right) {
    posX_ = right;
    direction_ = -1;
    nextDirectionChangeMs_ = nowMs + randomWalkDuration();
    pet_.setFacingRight(false);
  }

  if (posX_ != previousX) {
    pet_.markDirty();
  }
}

void HomePetController::updateListening(uint32_t nowMs) {
  moveToward(centerX());
  if (static_cast<uint32_t>(nowMs - lastMoodFrameMs_) >= kMoodFrameMs) {
    lastMoodFrameMs_ = nowMs;
    const vpet::VPetPose next =
        pet_.pose() == vpet::VPetPose::Walk0 ? vpet::VPetPose::Walk1 : vpet::VPetPose::Walk0;
    setPose(next, nowMs);
  }
}

void HomePetController::updateThinking(uint32_t nowMs) {
  moveToward(centerX());
  if (static_cast<uint32_t>(nowMs - lastMoodFrameMs_) >= kMoodFrameMs) {
    lastMoodFrameMs_ = nowMs;
    const vpet::VPetPose next =
        pet_.pose() == vpet::VPetPose::Attack ? vpet::VPetPose::Walk0 : vpet::VPetPose::Attack;
    setPose(next, nowMs);
  }
}

void HomePetController::moveToward(int16_t targetX) {
  const int16_t clamped = clampInt16(targetX, leftBound(), rightBound());
  const int16_t previousX = posX_;
  if (posX_ < clamped) {
    ++posX_;
    pet_.setFacingRight(true);
  } else if (posX_ > clamped) {
    --posX_;
    pet_.setFacingRight(false);
  }
  if (posX_ != previousX) {
    pet_.markDirty();
  }
}

void HomePetController::setPose(vpet::VPetPose pose, uint32_t nowMs) {
  pet_.showPose(pose, nowMs, true);
}

void HomePetController::clearPrevious(M5GFX& display, int16_t currentX, int16_t currentY) {
  int16_t clearX = currentX;
  int16_t clearY = currentY;
  int16_t clearRight = currentX + width();
  int16_t clearBottom = currentY + height();

  if (lastDrawX_ != INT16_MIN && lastDrawY_ != INT16_MIN) {
    clearX = min(clearX, lastDrawX_);
    clearY = min(clearY, lastDrawY_);
    clearRight = max(clearRight, static_cast<int16_t>(lastDrawX_ + width()));
    clearBottom = max(clearBottom, static_cast<int16_t>(lastDrawY_ + height()));
  }

  display.fillRect(clearX, clearY, clearRight - clearX, clearBottom - clearY, config_.backgroundColor);
}

void HomePetController::resetDrawCache() {
  lastDrawX_ = INT16_MIN;
  lastDrawY_ = INT16_MIN;
}
