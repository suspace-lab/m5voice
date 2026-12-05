from __future__ import annotations

import json
import re
import traceback
from dataclasses import dataclass, field

from dotenv import load_dotenv
from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.responses import JSONResponse

load_dotenv()

# Strip emoji and other characters that the device font cannot render.
_EMOJI_RE = re.compile(
    "["
    "\U0001F600-\U0001F64F"
    "\U0001F300-\U0001F5FF"
    "\U0001F680-\U0001F6FF"
    "\U0001F700-\U0001F77F"
    "\U0001F780-\U0001F7FF"
    "\U0001F800-\U0001F8FF"
    "\U0001F900-\U0001F9FF"
    "\U0001FA00-\U0001FA6F"
    "\U0001FA70-\U0001FAFF"
    "\U00002600-\U000026FF"
    "\U00002700-\U000027BF"
    "\U0000FE00-\U0000FE0F"
    "\U0001F1E0-\U0001F1FF"
    "]+"
)


def sanitize_for_device(text: str) -> str:
    return _EMOJI_RE.sub("", text)

from .agent import stream_agent_response
from .asr import transcribe_pcm
from .llm import stream_model_response
from .prompts import DEFAULT_SCENE, get_prompts


app = FastAPI(title="M5Voice Server")
connected_voice_clients: set[WebSocket] = set()


@dataclass
class SessionState:
    recording: bool = False
    sample_rate: int = 16_000
    scene: str = DEFAULT_SCENE
    audio: bytearray = field(default_factory=bytearray)
    previous_response_id: str | None = None


@app.get("/health")
async def health() -> JSONResponse:
    return JSONResponse({"ok": True})


@app.post("/notify")
async def notify(payload: dict[str, object]) -> JSONResponse:
    text = str(payload.get("text") or payload.get("message") or "").strip()
    if not text:
        return JSONResponse({"ok": False, "error": "missing text"}, status_code=400)

    delivered = await broadcast_notification(text, beep=bool(payload.get("beep", False)))
    return JSONResponse({"ok": True, "delivered": delivered})


@app.websocket("/ws/voice")
async def voice_ws(websocket: WebSocket) -> None:
    await websocket.accept()
    connected_voice_clients.add(websocket)
    state = SessionState()

    try:
        while True:
            message = await websocket.receive()

            if "bytes" in message and message["bytes"] is not None:
                if state.recording:
                    state.audio.extend(message["bytes"])
                continue

            text = message.get("text")
            if text is None:
                continue

            try:
                payload = json.loads(text)
            except json.JSONDecodeError:
                await send_error(websocket, "invalid json message")
                continue

            msg_type = payload.get("type")
            if msg_type == "audio_start":
                state.recording = True
                state.audio.clear()
                state.sample_rate = int(payload.get("sample_rate", 16_000))
                state.scene = str(payload.get("scene") or DEFAULT_SCENE)
                previous_response_id = payload.get("previous_response_id")
                if previous_response_id:
                    state.previous_response_id = str(previous_response_id)
                    print(
                        f"Voice: received previous_response_id={state.previous_response_id}",
                        flush=True,
                    )
                else:
                    print("Voice: no previous_response_id in audio_start", flush=True)
                await send_json(websocket, {"type": "status", "message": "recording"})
            elif msg_type == "audio_end":
                await handle_audio_end(websocket, state)
            else:
                await send_error(websocket, f"unknown message type: {msg_type}")
    except (WebSocketDisconnect, RuntimeError):
        return
    finally:
        connected_voice_clients.discard(websocket)


async def handle_audio_end(websocket: WebSocket, state: SessionState) -> None:
    state.recording = False
    audio = bytes(state.audio)
    state.audio.clear()

    if not audio:
        await send_error(websocket, "empty audio")
        return

    print(f"Voice: audio_end with {len(audio)} bytes", flush=True)
    await send_json(websocket, {"type": "status", "message": "transcribing"})
    try:
        asr_text = await transcribe_pcm(audio, state.sample_rate)
    except Exception as exc:
        traceback.print_exc()
        await send_error(websocket, str(exc))
        return
    print(f"Voice: sending asr_text={asr_text}", flush=True)
    await send_json(websocket, {"type": "asr_text", "text": asr_text})

    scene, system_prompt, user_prompt = get_prompts(state.scene)
    print(f"Voice: scene={state.scene}, resolved_scene={scene}", flush=True)
    await send_json(websocket, {"type": "status", "message": "running_agent"})

    if scene == "agent":
        agent_meta: dict[str, object] = {}
        agent_output: list[str] = []
        async for delta in stream_agent_response(
            asr_text,
            system_prompt,
            previous_response_id=state.previous_response_id,
            agent_meta=agent_meta,
        ):
            clean = sanitize_for_device(delta)
            if clean:
                agent_output.append(clean)
                await send_json(websocket, {"type": "agent_delta", "text": clean})
        response_id = agent_meta.get("id")
        if response_id:
            state.previous_response_id = str(response_id)
            print(f"Voice: agent response_id={state.previous_response_id}", flush=True)
        notification_text = "".join(agent_output).strip()
        if notification_text:
            delivered = await broadcast_notification(notification_text, beep=True)
            print(f"Voice: agent notification delivered={delivered}", flush=True)
    else:
        meta: dict[str, object] = {}
        async for delta in stream_model_response(
            asr_text,
            system_prompt,
            user_prompt,
            previous_response_id=state.previous_response_id,
            response_meta=meta,
        ):
            clean = sanitize_for_device(delta)
            if clean:
                await send_json(websocket, {"type": "agent_delta", "text": clean})

        response_id = meta.get("id")
        if response_id:
            state.previous_response_id = str(response_id)
            print(f"Voice: response_id={state.previous_response_id}", flush=True)

    await send_json(
        websocket,
        {"type": "agent_done", "response_id": state.previous_response_id},
    )


async def send_json(websocket: WebSocket, payload: dict[str, object]) -> None:
    await websocket.send_text(json.dumps(payload, ensure_ascii=False))


async def send_error(websocket: WebSocket, message: str) -> None:
    await send_json(websocket, {"type": "error", "message": message})


async def broadcast_notification(text: str, beep: bool = False) -> int:
    message = {
        "type": "notification",
        "text": sanitize_for_device(text),
        "beep": beep,
    }
    delivered = 0
    stale: list[WebSocket] = []
    for client in list(connected_voice_clients):
        try:
            await send_json(client, message)
            delivered += 1
        except RuntimeError:
            stale.append(client)

    for client in stale:
        connected_voice_clients.discard(client)

    return delivered
