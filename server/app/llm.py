from __future__ import annotations

import asyncio
import os
import queue
import traceback
from collections.abc import AsyncIterator, Iterator

from openai import OpenAI


def fallback_message() -> str:
    return "模型调用失败，请稍后重试。"


async def stream_model_response(
    asr_text: str,
    system_prompt: str,
    user_prompt: str | None = None,
    previous_response_id: str | None = None,
    response_meta: dict[str, object] | None = None,
) -> AsyncIterator[str]:
    """Stream LLM text deltas as soon as Ark returns them."""
    if not os.getenv("ARK_API_KEY"):
        for char in fallback_message():
            yield char
            await asyncio.sleep(0.01)
        return

    output: queue.Queue[str | BaseException | None] = queue.Queue()
    loop = asyncio.get_running_loop()

    def worker() -> None:
        try:
            for delta in model_response_stream_sync(
                asr_text, system_prompt, user_prompt,
                previous_response_id=previous_response_id,
                response_meta=response_meta,
            ):
                output.put(delta)
        except BaseException as exc:
            output.put(exc)
        finally:
            output.put(None)

    worker_task = loop.run_in_executor(None, worker)
    chunks: list[str] = []
    try:
        while True:
            item = await asyncio.to_thread(output.get)
            if item is None:
                break
            if isinstance(item, BaseException):
                raise item
            chunks.append(item)
            yield item
    except Exception:
        traceback.print_exc()
        for char in fallback_message():
            yield char
            await asyncio.sleep(0.01)
    finally:
        await worker_task

    if chunks:
        print(f"LLM: streamed_response={''.join(chunks)}", flush=True)


def model_response_stream_sync(
    asr_text: str,
    system_prompt: str,
    user_prompt: str | None = None,
    previous_response_id: str | None = None,
    response_meta: dict[str, object] | None = None,
) -> Iterator[str]:
    client = OpenAI(
        base_url=os.getenv("ARK_BASE_URL", "https://ark.cn-beijing.volces.com/api/v3"),
        api_key=os.environ["ARK_API_KEY"],
    )
    input_payload = build_prompt_input(asr_text, system_prompt, user_prompt)

    kwargs: dict[str, object] = {
        "model": os.getenv("ARK_MODEL", "ep-20260524162148-866r6"),
        "input": input_payload,
        "stream": True,
    }
    if previous_response_id:
        kwargs["previous_response_id"] = previous_response_id

    response_stream = client.responses.create(**kwargs)
    for event in response_stream:
        event_type = getattr(event, "type", "")
        if event_type == "response.created" and response_meta is not None:
            resp = getattr(event, "response", None)
            if resp:
                response_meta["id"] = getattr(resp, "id", None)
            continue
        delta = extract_stream_delta(event)
        if delta:
            yield delta


def build_prompt_input(
    asr_text: str,
    system_prompt: str,
    user_prompt: str | None = None,
) -> list[dict[str, object]]:
    return [
        {
            "role": "system",
            "content": [{"type": "input_text", "text": system_prompt}],
        },
        {
            "role": "user",
            "content": [{"type": "input_text", "text": build_user_message(asr_text, user_prompt)}],
        },
    ]


def build_user_message(asr_text: str, user_prompt: str | None = None) -> str:
    if not user_prompt:
        return f"当前用户语音 ASR 文本：{asr_text}"
    return f"{user_prompt}\n\n当前用户语音 ASR 文本：{asr_text}"


def extract_stream_delta(event: object) -> str:
    event_type = getattr(event, "type", "")
    if event_type != "response.output_text.delta":
        return ""

    delta = getattr(event, "delta", None)
    if isinstance(delta, str):
        return delta
    if delta:
        return str(delta)

    return ""
