#include "VoiceInputModule.h"

#include <ArduinoJson.h>
#include <math.h>

void VoiceInputModule::begin(const VoiceInputConfig& config) {
  config_ = config;
  reset();
}

void VoiceInputModule::reset() {
  recording_ = false;
  waitingForHold_ = false;
  pressStartMs_ = 0;
  resetWaveform();
}

VoiceInputEvent VoiceInputModule::updateButton(
    bool pressed,
    bool canStart,
    const char* scene,
    const String& previousResponseId,
    WebSocketsClient& ws,
    uint32_t nowMs) {
  if (pressed && !recording_ && !waitingForHold_) {
    waitingForHold_ = true;
    pressStartMs_ = nowMs;
  }

  if (!pressed && waitingForHold_ && !recording_) {
    waitingForHold_ = false;
    pressStartMs_ = 0;
    return VoiceInputEvent::None;
  }

  if (waitingForHold_ && !recording_ && canStart &&
      static_cast<uint32_t>(nowMs - pressStartMs_) >= config_.holdToTalkMs) {
    waitingForHold_ = false;
    recording_ = true;
    resetWaveform();
    sendAudioStart(scene, previousResponseId, ws);
    return VoiceInputEvent::RecordingStarted;
  }

  if (!pressed && recording_) {
    recording_ = false;
    sendAudioEnd(ws);
    return VoiceInputEvent::RecordingStopped;
  }

  return VoiceInputEvent::None;
}

void VoiceInputModule::pumpAudio(WebSocketsClient& ws) {
  if (!recording_) {
    return;
  }

  const bool ok = M5.Mic.record(audioBuffer_, kSamplesPerChunk, config_.sampleRate);
  if (!ok) {
    return;
  }

  updateVolume(audioBuffer_, kSamplesPerChunk);
  ws.sendBIN(reinterpret_cast<uint8_t*>(audioBuffer_), sizeof(audioBuffer_));
}

void VoiceInputModule::drawWaveform(M5GFX& display, int16_t baseY, uint16_t color) const {
  for (size_t i = 0; i < kVolumeBars; ++i) {
    const size_t idx = (volumeIndex_ + 1 + i) % kVolumeBars;
    int16_t h = (static_cast<int16_t>(volumeHistory_[idx]) * kMaxBarHeight) / 255;
    if (h < 2) {
      h = 2;
    }
    const int16_t x = i * (kBarWidth + kBarGap) + 2;
    const int16_t y = baseY - h;
    display.fillRect(x, y, kBarWidth, h, color);
  }
}

void VoiceInputModule::refreshWaveform(M5GFX& display, int16_t baseY, uint16_t background) const {
  const int16_t y0 = baseY - kMaxBarHeight;
  display.fillRect(0, y0, display.width(), kMaxBarHeight + 4, background);
  drawWaveform(display, baseY);
}

void VoiceInputModule::sendAudioStart(
    const char* scene,
    const String& previousResponseId,
    WebSocketsClient& ws) {
  JsonDocument doc;
  doc["type"] = "audio_start";
  doc["sample_rate"] = config_.sampleRate;
  doc["format"] = "pcm_s16le";
  doc["scene"] = scene;
  if (previousResponseId.length() > 0) {
    doc["previous_response_id"] = previousResponseId;
  }

  String payload;
  serializeJson(doc, payload);
  ws.sendTXT(payload);
}

void VoiceInputModule::sendAudioEnd(WebSocketsClient& ws) {
  JsonDocument doc;
  doc["type"] = "audio_end";

  String payload;
  serializeJson(doc, payload);
  ws.sendTXT(payload);
}

void VoiceInputModule::updateVolume(const int16_t* samples, size_t count) {
  int32_t sum = 0;
  for (size_t i = 0; i < count; ++i) {
    sum += abs(samples[i]);
  }
  const uint32_t avg = sum / count;
  volumeIndex_ = (volumeIndex_ + 1) % kVolumeBars;
  volumeHistory_[volumeIndex_] = mapVolume(avg);
}

uint8_t VoiceInputModule::mapVolume(uint32_t avg) const {
  uint32_t scaled = sqrtf(static_cast<float>(avg)) * 3.0f;
  if (scaled > 255) {
    scaled = 255;
  }
  return static_cast<uint8_t>(scaled);
}

void VoiceInputModule::resetWaveform() {
  memset(volumeHistory_, 0, sizeof(volumeHistory_));
  volumeIndex_ = 0;
}
