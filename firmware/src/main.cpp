#include <Arduino.h>
#include <ArduinoJson.h>
#include <M5Unified.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_system.h>

#include "HomePetController.h"
#include "MotionScroller.h"
#include "VoiceInputModule.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#warning "Copy secrets.example.h to secrets.h and set Wi-Fi/server values before uploading."
#define WIFI_SSID "your-wifi-ssid"
#define WIFI_PASSWORD "your-wifi-password"
#define SERVER_HOST "192.168.1.100"
#define SERVER_PORT 8000
#define SERVER_PATH "/ws/voice"
#endif

namespace {
constexpr uint32_t kSampleRate = 16000;

struct Mode {
  const char* scene;
  const char* title;
};

constexpr Mode kModes[] = {
    {"chat", "对话"},
    {"voice_input", "语音输入"},
    {"agent", "Agent"},
};
constexpr size_t kModeCount = sizeof(kModes) / sizeof(kModes[0]);

enum class UiScreen {
  Menu,
  Session,
  Notification,
};

// ---------- Status bar ----------
constexpr int16_t kStatusBarHeight = 12;

// ---------- Spinner ----------
const char* kSpinnerChars = "-/|\\";
constexpr size_t kSpinnerLen = 4;
uint8_t spinnerIndex = 0;
uint32_t lastSpinnerUpdate = 0;
constexpr uint32_t kSpinnerIntervalMs = 150;
constexpr int16_t kMessagePadX = 5;
constexpr int16_t kMessagePadY = 3;
constexpr int16_t kMessageGap = 5;
constexpr int16_t kMessageLineHeight = 15;

// ---------- Voice input waveform ----------
uint32_t lastWaveformUpdate = 0;
constexpr uint32_t kWaveformIntervalMs = 40;
constexpr int16_t kWaveformBaseY = 124;

// ---------- Session text state ----------
bool showUserSpinner = false;
bool showAgentSpinner = false;
bool hasAgentOutput = false;

// ---------- Chat messages ----------
struct ChatMessage {
  bool isUser;
  String text;
};

constexpr size_t kMaxChatMessages = 8;
ChatMessage chatHistory[kMaxChatMessages];
size_t chatCount = 0;

// ---------- Scroll ----------
int scrollOffsetY = 0;
int lastContentBottom = 14;  // tracks total content height for scroll limit

// ---------- IMU ----------
bool imuAvailable = false;

// ---------- State ----------
String previousResponseId;
String notificationText;
WebSocketsClient ws;
bool wsConnected = false;
size_t currentMode = 0;
size_t selectedMode = 0;
UiScreen currentScreen = UiScreen::Menu;
HomePetController homePet;
VoiceInputModule voiceInput;
MotionScroller menuScroller;
MotionScroller sessionScroller;
int16_t menuSelectionAccumulator = 0;

struct SpinnerPos {
  int16_t x = 0;
  int16_t y = 0;
};
SpinnerPos userSpinnerPos;
SpinnerPos agentSpinnerPos;

uint32_t lastBatteryUpdate = 0;
constexpr uint32_t kBatteryIntervalMs = 30000;

// ---------- Menu VPet ----------
constexpr int16_t kMenuItemHeight = 14;

// ---------- Helpers ----------
void applyTextStyle(uint16_t color = TFT_WHITE) {
  M5.Display.setFont(&fonts::efontCN_12);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(color);
}

void trimString(String& s) {
  constexpr size_t kMaxBytes = 1024;
  if (s.length() <= kMaxBytes) {
    return;
  }
  size_t start = s.length() - kMaxBytes;
  while (start < s.length() &&
         (static_cast<uint8_t>(s[start]) & 0xC0) == 0x80) {
    ++start;
  }
  s = s.substring(start);
}

const char* wifiStatusName(wl_status_t status) {
  switch (status) {
    case WL_IDLE_STATUS:
      return "IDLE";
    case WL_NO_SSID_AVAIL:
      return "NO_SSID";
    case WL_SCAN_COMPLETED:
      return "SCAN_DONE";
    case WL_CONNECTED:
      return "CONNECTED";
    case WL_CONNECT_FAILED:
      return "CONNECT_FAILED";
    case WL_CONNECTION_LOST:
      return "CONNECTION_LOST";
    case WL_DISCONNECTED:
      return "DISCONNECTED";
    default:
      return "UNKNOWN";
  }
}

void drawStatusBar(bool showTitle = false) {
  M5.Display.fillRect(0, 0, M5.Display.width(), kStatusBarHeight, TFT_DARKGREY);

  int level = M5.Power.getBatteryLevel();
  if (level < 0 || level > 100) {
    uint16_t voltage = M5.Power.getBatteryVoltage();
    if (voltage > 0) {
      if (voltage >= 4200) level = 100;
      else if (voltage <= 3300) level = 0;
      else level = (voltage - 3300) * 100 / 900;
    }
  }

  M5.Display.setFont(&fonts::efontCN_12);
  M5.Display.setTextSize(1);

  // Left: battery
  M5.Display.setTextColor(level > 20 ? TFT_GREEN : TFT_RED);
  M5.Display.setCursor(2, 0);
  M5.Display.printf("%d%%", level);

  // Center: title (Session screen only)
  if (showTitle && currentScreen == UiScreen::Session) {
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.setTextDatum(MC_DATUM);
    M5.Display.drawString(kModes[currentMode].title, M5.Display.width() / 2,
                          kStatusBarHeight / 2);
    M5.Display.setTextDatum(TL_DATUM);
  }

  // Right: WiFi dot
  int16_t dotX = M5.Display.width() - 8;
  int16_t dotY = kStatusBarHeight / 2;
  M5.Display.fillCircle(dotX, dotY, 3, wsConnected ? TFT_GREEN : TFT_RED);
}

void drawStatus(const char* status) {
  M5.Display.fillScreen(TFT_BLACK);
  drawStatusBar();
  M5.Display.setCursor(0, 14);
  applyTextStyle(TFT_WHITE);
  M5.Display.println(status);
}

int16_t menuTitleY() {
  return homePet.bottom() + 14;
}

int16_t menuSubtitleY() {
  return menuTitleY() + 18;
}

int16_t menuDividerY() {
  return menuSubtitleY() + 10;
}

int16_t menuItemStartY() {
  return menuDividerY() + 6;
}

void drawMenuPet() {
  homePet.draw(M5.Display);
}

void updateMenuPet() {
  homePet.update(millis(), imuAvailable);
  if (currentScreen == UiScreen::Menu) {
    drawMenuPet();
  }
}

void randomizeMenuPet(uint32_t now) {
  homePet.resetForHome(now);
}

// ---------- Menu ----------
void drawMenu() {
  M5.Display.fillScreen(TFT_BLACK);
  drawStatusBar();
  homePet.forceRedraw();
  drawMenuPet();

  // Title "M5Voice" enlarged (2x)
  M5.Display.setFont(&fonts::efontCN_12);
  M5.Display.setTextSize(2);
  M5.Display.setTextColor(TFT_WHITE);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.drawString("M5Voice", M5.Display.width() / 2, menuTitleY());

  // Subtitle
  M5.Display.setTextSize(1);
  M5.Display.drawString("选择功能", M5.Display.width() / 2, menuSubtitleY());
  M5.Display.setTextDatum(TL_DATUM);

  // Full-width divider
  M5.Display.drawFastHLine(0, menuDividerY(), M5.Display.width(), TFT_DARKGREY);

  // Menu items
  for (size_t i = 0; i < kModeCount; ++i) {
    int16_t itemY = menuItemStartY() + i * kMenuItemHeight;
    if (i == selectedMode) {
      M5.Display.fillRect(0, itemY, M5.Display.width(), kMenuItemHeight, TFT_GREEN);
      M5.Display.setTextColor(TFT_BLACK);
    } else {
      M5.Display.setTextColor(TFT_WHITE);
    }
    M5.Display.setCursor(4, itemY);
    M5.Display.printf("  %s", kModes[i].title);
  }

  // Hints
  int16_t hintY = menuItemStartY() + kModeCount * kMenuItemHeight + 6;
  if (hintY + 24 <= M5.Display.height()) {
    M5.Display.setTextColor(TFT_LIGHTGREY);
    M5.Display.setCursor(4, hintY);
    M5.Display.println("B: 下一个");
    M5.Display.setCursor(4, M5.Display.getCursorY());
    M5.Display.print("A: 进入");
  }
}

void refreshWaveformOnly() {
  voiceInput.refreshWaveform(M5.Display, kWaveformBaseY);
}

uint16_t messageBackground(bool isUser) {
  return isUser ? M5.Display.color565(0, 48, 64) : M5.Display.color565(36, 36, 42);
}

size_t utf8CharLength(const String& text, size_t index) {
  const uint8_t lead = static_cast<uint8_t>(text[index]);
  if ((lead & 0x80) == 0) {
    return 1;
  }
  if ((lead & 0xE0) == 0xC0) {
    return 2;
  }
  if ((lead & 0xF0) == 0xE0) {
    return 3;
  }
  if ((lead & 0xF8) == 0xF0) {
    return 4;
  }
  return 1;
}

int16_t drawWrappedChatText(
    const ChatMessage& message,
    int16_t x,
    int16_t y,
    int16_t maxWidth,
    bool draw) {
  const String label = message.isUser ? "User: " : "Agent: ";
  String line = label;
  bool firstLine = true;
  int16_t lineY = y;

  auto flushLine = [&]() {
    if (draw) {
      if (firstLine) {
        M5.Display.setTextColor(TFT_CYAN);
        M5.Display.drawString(label, x, lineY);
        M5.Display.setTextColor(TFT_WHITE);
        M5.Display.drawString(line.substring(label.length()), x + M5.Display.textWidth(label), lineY);
      } else {
        M5.Display.setTextColor(TFT_WHITE);
        M5.Display.drawString(line, x, lineY);
      }
    }
    line = "";
    firstLine = false;
    lineY += kMessageLineHeight;
  };

  for (size_t i = 0; i < message.text.length();) {
    const size_t charLen = utf8CharLength(message.text, i);
    String nextChar = message.text.substring(i, i + charLen);
    i += charLen;

    if (nextChar == "\n") {
      flushLine();
      continue;
    }

    if (M5.Display.textWidth(line + nextChar) > maxWidth && line.length() > 0) {
      flushLine();
    }
    line += nextChar;
  }

  if (line.length() > 0 || firstLine) {
    flushLine();
  }

  return lineY - y;
}

int16_t drawWrappedPlainText(
    const String& text,
    int16_t x,
    int16_t y,
    int16_t maxWidth,
    uint16_t color) {
  String line;
  int16_t lineY = y;
  M5.Display.setTextColor(color);

  auto flushLine = [&]() {
    M5.Display.drawString(line, x, lineY);
    line = "";
    lineY += kMessageLineHeight;
  };

  for (size_t i = 0; i < text.length();) {
    const size_t charLen = utf8CharLength(text, i);
    String nextChar = text.substring(i, i + charLen);
    i += charLen;

    if (nextChar == "\n") {
      flushLine();
      continue;
    }

    if (M5.Display.textWidth(line + nextChar) > maxWidth && line.length() > 0) {
      flushLine();
    }
    line += nextChar;
  }

  if (line.length() > 0) {
    flushLine();
  }
  return lineY - y;
}

void drawChatMessage(const ChatMessage& message) {
  applyTextStyle(TFT_WHITE);
  const int16_t x = 2;
  const int16_t y = M5.Display.getCursorY();
  const int16_t width = M5.Display.width() - 4;
  const int16_t textX = x + kMessagePadX;
  const int16_t textY = y + kMessagePadY;
  const int16_t textWidth = width - kMessagePadX * 2;

  const int16_t measuredHeight = drawWrappedChatText(message, textX, textY, textWidth, false);
  const int16_t bubbleHeight = measuredHeight + kMessagePadY * 2;
  const int16_t height = bubbleHeight > 18 ? bubbleHeight : 18;

  M5.Display.fillRoundRect(x, y, width, height, 3, messageBackground(message.isUser));
  drawWrappedChatText(message, textX, textY, textWidth, true);
  M5.Display.setCursor(0, y + height + kMessageGap);
}

void wakeDisplay() {
  M5.Display.wakeup();
  M5.Display.setBrightness(128);
}

void playNotificationBeep() {
  M5.Speaker.tone(2200, 80);
  delay(110);
  M5.Speaker.tone(2800, 90);
}

void drawNotification() {
  M5.Display.fillScreen(TFT_BLACK);
  drawStatusBar(false);
  applyTextStyle(TFT_WHITE);

  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setTextColor(TFT_YELLOW);
  M5.Display.drawString("消息", M5.Display.width() / 2, kStatusBarHeight + 10);
  M5.Display.setTextDatum(TL_DATUM);

  const int16_t boxX = 4;
  const int16_t boxY = kStatusBarHeight + 22;
  const int16_t boxW = M5.Display.width() - 8;
  const int16_t boxH = M5.Display.height() - boxY - 6;
  M5.Display.fillRoundRect(boxX, boxY, boxW, boxH, 4, M5.Display.color565(36, 36, 42));
  drawWrappedPlainText(
      notificationText,
      boxX + kMessagePadX,
      boxY + kMessagePadY,
      boxW - kMessagePadX * 2,
      TFT_WHITE);
}

void showNotification(const char* text, bool beep) {
  wakeDisplay();
  notificationText = text && strlen(text) > 0 ? text : "收到新消息";
  trimString(notificationText);
  currentScreen = UiScreen::Notification;
  voiceInput.reset();
  showUserSpinner = false;
  showAgentSpinner = false;
  if (beep) {
    playNotificationBeep();
  }
  drawNotification();
}

// ---------- Chat ----------
void addUserMessage(const char* text) {
  if (chatCount >= kMaxChatMessages) {
    for (size_t i = 1; i < chatCount; ++i) {
      chatHistory[i - 1] = chatHistory[i];
    }
    --chatCount;
  }
  chatHistory[chatCount].isUser = true;
  chatHistory[chatCount].text = text;
  ++chatCount;
  scrollOffsetY = 0;
}

void appendAgentMessage(const char* text) {
  if (chatCount == 0 || chatHistory[chatCount - 1].isUser) {
    if (chatCount >= kMaxChatMessages) {
      for (size_t i = 1; i < chatCount; ++i) {
        chatHistory[i - 1] = chatHistory[i];
      }
      --chatCount;
    }
    chatHistory[chatCount].isUser = false;
    chatHistory[chatCount].text = text;
    ++chatCount;
  } else {
    chatHistory[chatCount - 1].text += text;
    trimString(chatHistory[chatCount - 1].text);
  }
  scrollOffsetY = 0;
}

// ---------- Session ----------
void drawSession() {
  M5.Display.fillScreen(TFT_BLACK);
  drawStatusBar(true);  // show mode title inside status bar

  // Clip content area (below status bar)
  M5.Display.setClipRect(0, kStatusBarHeight, M5.Display.width(),
                         M5.Display.height() - kStatusBarHeight);

  // Enforce scroll limit before drawing
  constexpr int16_t kContentStartY = kStatusBarHeight + 2;  // 14
  int visibleHeight = M5.Display.height() - kContentStartY;
  int contentHeight = lastContentBottom - kContentStartY;
  int maxScroll = max(0, contentHeight - (visibleHeight / 2));
  if (scrollOffsetY > maxScroll) scrollOffsetY = maxScroll;

  M5.Display.setCursor(0, kContentStartY - scrollOffsetY);

  // Draw messages
  for (size_t i = 0; i < chatCount; ++i) {
    drawChatMessage(chatHistory[i]);
  }

  // Spinners
  if (showUserSpinner) {
    if (M5.Display.getCursorY() <= M5.Display.height()) {
      M5.Display.setTextColor(TFT_CYAN);
      M5.Display.print("User: ");
      userSpinnerPos.x = M5.Display.getCursorX();
      userSpinnerPos.y = M5.Display.getCursorY();
      M5.Display.setTextColor(TFT_YELLOW);
      M5.Display.print(kSpinnerChars[spinnerIndex]);
      M5.Display.print(" 识别中...");
    }
  } else if (showAgentSpinner) {
    if (M5.Display.getCursorY() <= M5.Display.height()) {
      M5.Display.setTextColor(TFT_CYAN);
      M5.Display.print("Agent: ");
      agentSpinnerPos.x = M5.Display.getCursorX();
      agentSpinnerPos.y = M5.Display.getCursorY();
      M5.Display.setTextColor(TFT_YELLOW);
      M5.Display.print(kSpinnerChars[spinnerIndex]);
      M5.Display.print(" 思考中...");
    }
  }

  // Update content height for next scroll limit
  lastContentBottom = M5.Display.getCursorY() + scrollOffsetY;

  M5.Display.clearClipRect();

  if (voiceInput.recording()) {
    voiceInput.drawWaveform(M5.Display, kWaveformBaseY);
  }
}

void updateSpinnersOnly() {
  if (showUserSpinner) {
    M5.Display.fillRect(userSpinnerPos.x, userSpinnerPos.y, 12, 14, TFT_BLACK);
    M5.Display.setCursor(userSpinnerPos.x, userSpinnerPos.y);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_YELLOW);
    M5.Display.print(kSpinnerChars[spinnerIndex]);
  }
  if (showAgentSpinner) {
    M5.Display.fillRect(agentSpinnerPos.x, agentSpinnerPos.y, 12, 14, TFT_BLACK);
    M5.Display.setCursor(agentSpinnerPos.x, agentSpinnerPos.y);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_YELLOW);
    M5.Display.print(kSpinnerChars[spinnerIndex]);
  }
}

void enterSession(size_t mode) {
  currentMode = mode;
  currentScreen = UiScreen::Session;
  chatCount = 0;
  for (size_t i = 0; i < kMaxChatMessages; ++i) {
    chatHistory[i].text = "";
  }
  showUserSpinner = false;
  showAgentSpinner = false;
  hasAgentOutput = false;
  previousResponseId = "";
  scrollOffsetY = 0;
  voiceInput.reset();
  homePet.setSystemMood(HomePetMood::Normal, millis());
  menuScroller.reset();
  sessionScroller.reset();
  menuSelectionAccumulator = 0;
  drawSession();
}

void returnToMenu() {
  currentScreen = UiScreen::Menu;
  voiceInput.reset();
  chatCount = 0;
  for (size_t i = 0; i < kMaxChatMessages; ++i) {
    chatHistory[i].text = "";
  }
  showUserSpinner = false;
  showAgentSpinner = false;
  hasAgentOutput = false;
  previousResponseId = "";
  scrollOffsetY = 0;
  menuScroller.reset();
  sessionScroller.reset();
  menuSelectionAccumulator = 0;
  randomizeMenuPet(millis());
  drawMenu();
}

// ---------- WebSocket ----------
void handleWsText(uint8_t* payload, size_t length) {
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, payload, length);
  if (error) {
    return;
  }

  const char* type = doc["type"] | "";
  if (strcmp(type, "status") == 0) {
    const char* message = doc["message"] | "status";
    if (strcmp(message, "recording") == 0) {
      homePet.setSystemMood(HomePetMood::Listening, millis());
    } else if (strcmp(message, "transcribing") == 0) {
      showUserSpinner = true;
      showAgentSpinner = false;
      homePet.setSystemMood(HomePetMood::Thinking, millis());
    } else if (strcmp(message, "running_agent") == 0) {
      if (!hasAgentOutput) {
        showAgentSpinner = true;
      }
      homePet.setSystemMood(HomePetMood::Thinking, millis());
    }
    if (currentScreen == UiScreen::Session) {
      drawSession();
    }
  } else if (strcmp(type, "asr_text") == 0) {
    addUserMessage(doc["text"] | "");
    showUserSpinner = false;
    showAgentSpinner = true;
    hasAgentOutput = false;
    homePet.setSystemMood(HomePetMood::Thinking, millis());
    if (currentScreen == UiScreen::Session) {
      drawSession();
    }
  } else if (strcmp(type, "agent_delta") == 0) {
    if (!hasAgentOutput) {
      hasAgentOutput = true;
      showAgentSpinner = false;
    }
    appendAgentMessage(doc["text"] | "");
    if (currentScreen == UiScreen::Session) {
      drawSession();
    }
  } else if (strcmp(type, "agent_done") == 0) {
    const char* rid = doc["response_id"] | "";
    if (rid && strlen(rid) > 0) {
      previousResponseId = rid;
    }
    homePet.setSystemMood(HomePetMood::Normal, millis());
    if (currentScreen == UiScreen::Session) {
      drawSession();
    }
  } else if (strcmp(type, "notification") == 0) {
    const char* text = doc["text"] | "";
    if (!text || strlen(text) == 0) {
      text = doc["message"] | "";
    }
    const bool beep = doc["beep"] | false;
    showNotification(text, beep);
  } else if (strcmp(type, "error") == 0) {
    chatCount = 0;
    if (chatCount < kMaxChatMessages) {
      chatHistory[chatCount].isUser = false;
      chatHistory[chatCount].text = doc["message"] | "unknown";
      ++chatCount;
    }
    showUserSpinner = false;
    showAgentSpinner = false;
    homePet.setSystemMood(HomePetMood::Normal, millis());
    if (currentScreen == UiScreen::Session) {
      drawSession();
    }
  }
}

void webSocketEvent(WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      wsConnected = true;
      drawMenu();
      break;
    case WStype_DISCONNECTED:
      wsConnected = false;
      voiceInput.reset();
      drawStatus("WebSocket disconnected");
      break;
    case WStype_TEXT:
      handleWsText(payload, length);
      break;
    default:
      break;
  }
}

// ---------- WiFi ----------
void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect(true, true);
  delay(300);

  Serial.printf("Connecting WiFi SSID: %s\n", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  drawStatus("Connecting WiFi...");
  uint32_t startedAt = millis();
  uint32_t lastLogAt = 0;
  while (WiFi.status() != WL_CONNECTED && millis() - startedAt < 20000) {
    delay(250);
    M5.Display.print(".");

    if (millis() - lastLogAt > 2000) {
      lastLogAt = millis();
      wl_status_t status = WiFi.status();
      Serial.printf("WiFi status: %s (%d), RSSI: %d\n",
                    wifiStatusName(status),
                    static_cast<int>(status),
                    WiFi.RSSI());
    }
  }

  if (WiFi.status() != WL_CONNECTED) {
    wl_status_t status = WiFi.status();
    Serial.printf("WiFi connect timeout. Status: %s (%d)\n",
                  wifiStatusName(status),
                  static_cast<int>(status));
    drawStatus("WiFi failed\nCheck SSID/password\nUse 2.4GHz WiFi");
    delay(3000);
    ESP.restart();
  }

  M5.Display.println();
  M5.Display.print("IP: ");
  M5.Display.println(WiFi.localIP());
  Serial.print("WiFi connected. IP: ");
  Serial.println(WiFi.localIP());
}

// ---------- Hardware init ----------
void setupAudio() {
  auto micCfg = M5.Mic.config();
  micCfg.sample_rate = kSampleRate;
  M5.Mic.config(micCfg);

  if (!M5.Mic.begin()) {
    drawStatus("Mic init failed");
    delay(2000);
  }

  M5.Speaker.begin();
}

void setupImu() {
  imuAvailable = M5.Imu.begin();
  if (!imuAvailable) {
    Serial.println("IMU init failed or not available");
  }
}
}  // namespace

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(0);
  M5.Display.setTextScroll(false);
  M5.Display.setTextWrap(true);
  applyTextStyle();

  Serial.begin(115200);
  setupAudio();
  setupImu();
  VoiceInputConfig voiceConfig;
  voiceConfig.sampleRate = kSampleRate;
  voiceInput.begin(voiceConfig);
  MotionScrollerConfig motionConfig;
  // StickS3 portrait rotation(0): IMU X/Y are rotated relative to screen
  // coordinates. Swap axes so top/bottom tilt drives vertical scrolling.
  motionConfig.swapAxes = true;
  motionConfig.screenYSign = -1;
  menuScroller.begin(motionConfig);
  sessionScroller.begin(motionConfig);
  randomSeed(esp_random());
  HomePetControllerConfig petConfig;
  petConfig.statusBarHeight = kStatusBarHeight;
  petConfig.scale = 2;
  petConfig.backgroundColor = TFT_BLACK;
  petConfig.tiredAfterIdleMs = 45000;
  homePet.begin(millis(), petConfig);
  randomizeMenuPet(millis());
  connectWifi();

  ws.begin(SERVER_HOST, SERVER_PORT, SERVER_PATH);
  ws.onEvent(webSocketEvent);
  ws.setReconnectInterval(2000);
  drawStatus("Connecting WebSocket...");
}

void loop() {
  M5.update();
  ws.loop();

  // Session screen periodic refresh
  if (currentScreen == UiScreen::Session) {
    uint32_t now = millis();
    if (voiceInput.recording()) {
      if (now - lastWaveformUpdate >= kWaveformIntervalMs) {
        lastWaveformUpdate = now;
        refreshWaveformOnly();
      }
    } else if ((showUserSpinner || showAgentSpinner) &&
               (now - lastSpinnerUpdate >= kSpinnerIntervalMs)) {
      lastSpinnerUpdate = now;
      spinnerIndex = (spinnerIndex + 1) % kSpinnerLen;
      updateSpinnersOnly();
    }
  }

  // Status bar refresh
  if (millis() - lastBatteryUpdate >= kBatteryIntervalMs) {
    lastBatteryUpdate = millis();
    drawStatusBar(currentScreen == UiScreen::Session);
  }

  // ---------- Menu screen ----------
  if (currentScreen == UiScreen::Menu) {
    updateMenuPet();

    const MotionScrollResult menuMotion =
        menuScroller.update(M5.BtnB.isPressed(), imuAvailable, millis());
    bool menuSelectionChanged = false;

    if (menuMotion.shortClick) {
      homePet.notifyInteraction(millis());
      selectedMode = (selectedMode + 1) % kModeCount;
      menuSelectionChanged = true;
    } else if (menuMotion.deltaY != 0) {
      homePet.notifyInteraction(millis());
      menuSelectionAccumulator += menuMotion.deltaY;
      while (menuSelectionAccumulator >= kMenuItemHeight) {
        menuSelectionAccumulator -= kMenuItemHeight;
        selectedMode = (selectedMode + 1) % kModeCount;
        menuSelectionChanged = true;
      }
      while (menuSelectionAccumulator <= -kMenuItemHeight) {
        menuSelectionAccumulator += kMenuItemHeight;
        selectedMode = selectedMode == 0 ? kModeCount - 1 : selectedMode - 1;
        menuSelectionChanged = true;
      }
    }

    if (menuSelectionChanged) {
      drawMenu();
    }

    if (M5.BtnA.wasClicked() && wsConnected) {
      homePet.notifyInteraction(millis());
      menuScroller.reset();
      enterSession(selectedMode);
    }
    return;
  }

  // ---------- Notification screen ----------
  if (currentScreen == UiScreen::Notification) {
    if (M5.BtnA.wasClicked() || M5.BtnB.wasClicked()) {
      returnToMenu();
      return;
    }
  }

  // ---------- Session screen ----------
  if (currentScreen == UiScreen::Session) {
    const MotionScrollResult sessionMotion =
        sessionScroller.update(M5.BtnB.isPressed(), imuAvailable, millis());
    if (sessionMotion.shortClick) {
      returnToMenu();
      return;
    }
    if (sessionMotion.deltaY != 0) {
      scrollOffsetY += sessionMotion.deltaY;
      if (scrollOffsetY < 0) {
        scrollOffsetY = 0;
      }
      drawSession();
    }
  }

  // ---------- Voice input (Button A hold-to-talk) ----------
  if (currentScreen == UiScreen::Session) {
    const VoiceInputEvent voiceEvent = voiceInput.updateButton(
        M5.BtnA.isPressed(),
        wsConnected,
        kModes[currentMode].scene,
        previousResponseId,
        ws,
        millis());

    if (voiceEvent == VoiceInputEvent::RecordingStarted) {
      showUserSpinner = false;
      showAgentSpinner = false;
      hasAgentOutput = false;
      homePet.setSystemMood(HomePetMood::Listening, millis());
      drawSession();
    } else if (voiceEvent == VoiceInputEvent::RecordingStopped) {
      showUserSpinner = true;
      showAgentSpinner = false;
      homePet.setSystemMood(HomePetMood::Thinking, millis());
      drawSession();
    }

    if (wsConnected) {
      voiceInput.pumpAudio(ws);
    }
  }
}
