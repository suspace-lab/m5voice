# M5Voice

Voice-control MVP for M5Stack StickS3:

- Hold Button A to record audio.
- Stream PCM audio chunks to a local FastAPI server over WebSocket.
- Let the server run ASR / prompt polishing / local agent.
- Stream response text back to the StickS3 screen.

The current implementation is an end-to-end scaffold. The server uses mock ASR and a mock streaming agent so the device UI and transport can be tested before integrating real models.

## Protocol

WebSocket endpoint:

```text
ws://<server-host>:8000/ws/voice
```

Client to server:

```json
{"type":"audio_start","sample_rate":16000,"format":"pcm_s16le"}
```

Binary messages after `audio_start` are raw PCM chunks.

```json
{"type":"audio_end"}
```

Server to client:

```json
{"type":"status","message":"recording"}
{"type":"asr_text","text":"..."}
{"type":"agent_delta","text":"..."}
{"type":"agent_done"}
{"type":"error","message":"..."}
```

## Server

```bash
cd server
python -m venv .venv
source .venv/bin/activate
pip install -e .
uvicorn app.main:app --host 0.0.0.0 --port 8000
```

Open `http://localhost:8000/health` to verify the server is running.

### Agent scene

When the firmware sends `scene:"agent"`, the server now runs a two-step flow:

1. Ark clarifies the ASR text into either a single follow-up question or an executable prompt.
2. Executable prompts are passed to Kimi Code CLI in print mode.

Kimi Code CLI settings:

```bash
KIMI_CLI_BIN=kimi
KIMI_WORK_DIR=/home/exia/m5voice
KIMI_TIMEOUT_SECONDS=300
KIMI_MAX_STEPS_PER_TURN=20
```

`KIMI_WORK_DIR` should point at the repository or workspace Kimi Code is allowed
to modify.

## Firmware

Edit Wi-Fi and server settings in `firmware/src/secrets.example.h`, then copy it:

```bash
cp firmware/src/secrets.example.h firmware/src/secrets.h
```

Build and upload with PlatformIO:

```bash
cd firmware
pio run
pio run -t upload
```

If your StickS3 is connected to the same network as the server, holding Button A should stream audio and display mock agent text as it returns.

## Next Integration Points

- Replace `server/app/asr.py` with `faster-whisper`, Whisper.cpp, or an external ASR API.
- Replace `server/app/llm.py` with the prompt polishing model call.
- Extend `server/app/agent.py` if the Agent scene needs richer Kimi Code session handling.
