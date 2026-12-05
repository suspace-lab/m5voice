#pragma once

#include <Arduino.h>
#include <M5Unified.h>
#include <WebSocketsClient.h>

enum class VoiceInputEvent : uint8_t {
  None,
  RecordingStarted,
  RecordingStopped,
};

struct VoiceInputConfig {
  uint32_t sampleRate = 16000;
  uint32_t holdToTalkMs = 250;
};

class VoiceInputModule {
 public:
  void begin(const VoiceInputConfig& config = VoiceInputConfig{});
  void reset();

  VoiceInputEvent updateButton(
      bool pressed,
      bool canStart,
      const char* scene,
      const String& previousResponseId,
      WebSocketsClient& ws,
      uint32_t nowMs);

  void pumpAudio(WebSocketsClient& ws);
  void drawWaveform(M5GFX& display, int16_t baseY, uint16_t color = TFT_GREEN) const;
  void refreshWaveform(M5GFX& display, int16_t baseY, uint16_t background = TFT_BLACK) const;

  bool recording() const { return recording_; }

 private:
  static constexpr size_t kSamplesPerChunk = 512;
  static constexpr size_t kVolumeBars = 16;
  static constexpr int16_t kBarWidth = 6;
  static constexpr int16_t kBarGap = 2;
  static constexpr int16_t kMaxBarHeight = 32;

  void sendAudioStart(const char* scene, const String& previousResponseId, WebSocketsClient& ws);
  void sendAudioEnd(WebSocketsClient& ws);
  void updateVolume(const int16_t* samples, size_t count);
  uint8_t mapVolume(uint32_t avg) const;
  void resetWaveform();

  VoiceInputConfig config_;
  int16_t audioBuffer_[kSamplesPerChunk] = {0};
  uint8_t volumeHistory_[kVolumeBars] = {0};
  size_t volumeIndex_ = 0;
  uint32_t pressStartMs_ = 0;
  bool recording_ = false;
  bool waitingForHold_ = false;
};
