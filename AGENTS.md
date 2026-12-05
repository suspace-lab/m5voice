# AGENTS.md

Guidance for agents working on this repository.

## Project Overview

M5Voice is a voice-interaction terminal for M5Stack StickS3.

Current end-to-end flow:

1. StickS3 records audio while Button A is held.
2. Firmware streams raw PCM chunks to the server over WebSocket.
3. Server wraps PCM as WAV, uploads it to Volcengine TOS, and submits the signed URL to Volcengine ASR.
4. Server sends ASR text back to StickS3.
5. Server selects a scene-specific prompt, calls Volcengine Ark using OpenAI-compatible `responses.create(..., stream=True)`, and streams final output deltas back to StickS3.
6. StickS3 renders UTF-8 Chinese text using M5GFX efont Chinese fonts.

## Repository Layout

```text
firmware/
  platformio.ini
  src/main.cpp               # single-file firmware: UI, audio, WebSocket client
  src/secrets.h              # local only, gitignored
  src/secrets.example.h

server/
  app/
    main.py                  # WebSocket protocol and request lifecycle
    asr.py                   # TOS URL -> Volcengine ASR submit/query
    audio.py                 # PCM s16le -> WAV
    llm.py                   # Ark streaming model call (Response API)
    prompts.py               # scene prompt loading
    tos_store.py             # TOS upload and signed URL
  prompts/
    default/system.md
    chat/system.md
    voice_input/system.md
    agent/system.md
  .env                       # local only, gitignored
  pyproject.toml

scripts/
  deploy_server.sh           # local check -> sync NAS -> restart remote service
```

## Firmware Notes

Use VS Code PlatformIO to build and upload. CLI `pio` may not exist in WSL.

Current device target:

```ini
[env:m5stack-sticks3]
platform = espressif32@6.12.0
board = esp32-s3-devkitc-1
framework = arduino
```

StickS3 endpoint is configured in `firmware/src/secrets.h`:

```cpp
#define SERVER_HOST "192.168.50.4"
#define SERVER_PORT 18080
#define SERVER_PATH "/ws/voice"
```

Do not commit `secrets.h`.

### UI Architecture (M5GFX, not LVGL)

The firmware UI is intentionally M5GFX, not LVGL. It implements an instant-messaging-like UX on a 128×128 screen.

**Screen layout:**

```
┌────────────────────────────┐
│ 85%    对话         ●      │  <- Status bar (12px, TFT_DARKGREY)
├────────────────────────────┤
│ User: 你好                 │  <- Content area (scrollable)
│ Agent: 回复内容...         │
│ User: 第二句...            │
│                            │
│ [green waveform bars]      │  <- only during recording
└────────────────────────────┘
```

**Status bar** (`drawStatusBar`):
- Background: `TFT_DARKGREY`
- Left: battery percentage (green >20%, red ≤20%)
- Center: current mode title (e.g. "对话") — shown only in Session screen
- Right: green/red dot for WiFi connection status
- Refreshes every 30 seconds

**Menu screen:**
- Title "M5Voice" enlarged with `setTextSize(2)` and centered
- Subtitle "选择功能" centered below
- Full-width divider via `drawFastHLine(0, 50, 128, TFT_DARKGREY)`
- Menu items: selected item gets full-width `TFT_GREEN` background + black text
- Hints in `TFT_LIGHTGREY`

**Session screen (chat):**
- Mode title moved into the status bar; no separate title line
- Content starts at `y = kStatusBarHeight + 2` (14px)
- Messages are stored in a `ChatMessage` ring buffer (`kMaxChatMessages = 8`)
- Only renders "User:" / "Agent:" labels when messages exist
- Uses `setClipRect` so scrolled content never overwrites the status bar

**Recording waveform:**
- 16 green bars at the bottom, updated every 40ms
- Gain `/8` (`avg >> 3`) for good sensitivity
- Only the waveform band is refreshed (no full-screen clear)

**Spinner animations:**
- Characters: `-/|\` cycling every 150ms
- Local repaint: only the 12×14px spinner area is cleared and redrawn
- No full-screen clear during spinner rotation

**Scroll interaction ("marble" model):**
- Long-press B (>500ms): enter scroll mode
- Short-press B (<500ms): return to menu
- While holding B, the accelerometer baseline is captured
- Tilting the device left/right (portrait orientation, deltaX) rolls the "marble"
- Scroll speed = `base + (abs(delta) - threshold) * 35`, capped at 18px/frame
- Scroll offset is clamped so you cannot scroll past the last line of content

**Chinese display uses:**

```cpp
M5.Display.setFont(&fonts::efontCN_12);
```

Important UTF-8 issue: do not trim `String` at arbitrary byte offsets without moving to a UTF-8 character boundary. Existing `trimString()` handles this.

**Font limitation:** `efontCN_12` does not support emoji or characters outside the BMP/CJK range. Emoji received from the model will render as empty boxes. The server filters them out (see `sanitize_for_device` in `server/app/main.py`).

## WebSocket Protocol

Endpoint:

```text
ws://<server-host>:<port>/ws/voice
```

Text control messages from client:

```json
{"type":"audio_start","sample_rate":16000,"format":"pcm_s16le","scene":"chat"}
{"type":"audio_start","sample_rate":16000,"format":"pcm_s16le","scene":"chat","previous_response_id":"resp_xxx..."}
{"type":"audio_end"}
```

- `previous_response_id` is optional. When provided, the server passes it to Ark's Response API to maintain conversation context across turns.
- Binary messages between `audio_start` and `audio_end` are raw PCM s16le mono audio chunks.

Server messages:

```json
{"type":"status","message":"recording"}
{"type":"status","message":"transcribing"}
{"type":"asr_text","text":"..."}
{"type":"status","message":"running_agent"}
{"type":"agent_delta","text":"..."}
{"type":"agent_done","response_id":"resp_xxx..."}
{"type":"error","message":"..."}
```

- `agent_done` carries `response_id` when the server successfully obtained one from Ark. The firmware saves it and sends it back as `previous_response_id` on the next turn.

## Prompt Structure

Prompts are file-based:

```text
server/prompts/{scene}/system.md
server/prompts/{scene}/user.md    # optional
```

`server/prompts/default/system.md` is required fallback.

Scene names are sanitized in `server/app/prompts.py`: only alphanumeric, `-`, and `_` are retained. This prevents path traversal.

To add a new scene:

1. Create `server/prompts/my_scene/system.md`.
2. Optionally create `server/prompts/my_scene/user.md`.
3. Make firmware send `"scene":"my_scene"` or add it to the mode list.

## Ark Streaming & Conversation Context

The server uses Ark's OpenAI-compatible **Response API** for stateful multi-turn conversations:

```python
client.responses.create(
    model=...,
    input=input_payload,
    stream=True,
    previous_response_id=previous_response_id,  # optional
)
```

Do not use:

```python
client.responses.stream(...)
```

Observed issue with Ark + OpenAI SDK helper: `responses.stream()` can fail when Ark emits reasoning items and the SDK tries to accumulate a snapshot with `response.output=None`:

```text
AttributeError: 'NoneType' object has no attribute 'append'
```

`responses.create(..., stream=True)` works. Only forward events where:

```text
event.type == "response.output_text.delta"
```

Do not forward reasoning summary events to the device.

**Context chain (Response API `previous_response_id`):**
- The server captures `response.id` from the `response.created` stream event.
- The ID is returned to the firmware in `agent_done.response_id`.
- The firmware stores it and sends it back as `previous_response_id` in the next `audio_start`.
- If `previous_response_id` is absent or invalid, Ark starts a fresh conversation.
- Server-side `messages[]` maintenance is **not** required; Ark keeps the history.

**Emoji filtering:**
- The server runs `sanitize_for_device()` on every `agent_delta` before sending to the firmware.
- This strips emoji and symbols outside the supported font range.

## TOS and ASR

ASR file-recognition API requires a URL accessible by Volcengine. The server uploads WAV to TOS and passes a signed GET URL to ASR.

TOS config is in `server/.env`:

```text
TOS_BUCKET=m5voice
TOS_REGION=cn-shanghai
TOS_ENDPOINT=tos-cn-shanghai.volces.com
```

ASR success/failure is indicated by response headers:

- `20000000`: success
- `20000001`: processing
- `20000002`: queued
- `20000003`: silence/no valid speech

ASR logs include status, message, and `X-Tt-Logid`. Keep those logs; they are useful for Volcengine debugging.

## Deployment

NAS alias:

```bash
ssh nas
```

Remote service:

```text
host: 192.168.50.4
port: 18080
path: /home/exia/m5voice
```

Use the deployment script after local changes:

```bash
scripts/deploy_server.sh
```

The script performs:

1. Local `python3 -m compileall -q server/app`.
2. Tar sync to `nas:/home/exia/m5voice`.
3. Remote compile check using `/home/exia/m5voice/server/.venv/bin/python`.
4. Restart uvicorn on port `18080`.
5. Health check `http://192.168.50.4:18080/health`.

Override defaults if needed:

```bash
REMOTE_HOST=nas REMOTE_DIR=/home/exia/m5voice REMOTE_PORT=18080 HEALTH_HOST=192.168.50.4 scripts/deploy_server.sh
```

Remote uvicorn log:

```bash
ssh nas 'tail -120 /home/exia/m5voice/server/uvicorn.log'
```

## Known Pitfalls

- ESP32-S3 only supports 2.4GHz Wi-Fi. Mixed 2.4/5GHz SSIDs can be flaky.
- Windows WSL portproxy was unreliable. The working setup runs the server directly on NAS/Linux.
- Windows console may display Chinese ASR logs as mojibake. Linux logs are preferred.
- StickS3 default fonts cannot render Chinese. Use M5GFX `efontCN_12`.
- `efontCN_12` cannot render emoji or most BMP symbols outside CJK/ASCII. The server filters them, but never assume the device font supports arbitrary Unicode.
- PlatformIO dependencies are independent of Arduino IDE libraries. Do not assume Arduino IDE-installed libs are reused.
- Do not leak `server/.env`, `firmware/src/secrets.h`, API keys, TOS AK/SK, or Wi-Fi passwords.
- IMU (`M5.Imu`) may fail to initialize on some StickS3 units; scrolling gracefully degrades to no-op if unavailable.

## Development Style

- Prefer small, testable changes.
- Keep server scene logic file-driven through `server/prompts`.
- Keep firmware protocol backward-compatible when possible.
- Preserve the simple WebSocket message contract unless there is a clear reason to version it.
- Run `scripts/deploy_server.sh` after server changes.
- For firmware changes, ask the user to build/upload with VS Code PlatformIO if `pio` is unavailable in the agent environment.
