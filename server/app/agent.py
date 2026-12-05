from __future__ import annotations

import asyncio
import json
import os
import shutil
import traceback
from collections.abc import AsyncIterator
from dataclasses import dataclass

from openai import OpenAI


@dataclass(frozen=True)
class AgentIntent:
    action: str
    prompt: str = ""
    clarification: str = ""


def fallback_agent_message() -> str:
    return "Agent 调用失败，请稍后重试。"


async def stream_agent_response(
    asr_text: str,
    system_prompt: str,
    previous_response_id: str | None = None,
    agent_meta: dict[str, object] | None = None,
) -> AsyncIterator[str]:
    """Clarify a voice task, then run it through Kimi Code CLI when actionable."""
    try:
        intent = await clarify_intent(
            asr_text,
            system_prompt,
            previous_response_id=previous_response_id,
            response_meta=agent_meta,
        )
        if agent_meta is not None:
            agent_meta["action"] = intent.action
        if intent.action == "clarify":
            yield intent.clarification or "请再补充一下你想让我做什么。"
            return

        prompt = intent.prompt.strip()
        if not prompt:
            yield "我理解到的任务还不够明确，请再说一遍。"
            return

        yield "已整理任务，开始执行。"
        async for chunk in run_kimi_code(prompt):
            yield chunk
    except Exception:
        traceback.print_exc()
        yield fallback_agent_message()


async def clarify_intent(
    asr_text: str,
    system_prompt: str,
    previous_response_id: str | None = None,
    response_meta: dict[str, object] | None = None,
) -> AgentIntent:
    if not os.getenv("ARK_API_KEY"):
        return AgentIntent(action="execute", prompt=asr_text.strip())

    loop = asyncio.get_running_loop()
    return await loop.run_in_executor(
        None,
        clarify_intent_sync,
        asr_text,
        system_prompt,
        previous_response_id,
        response_meta,
    )


def clarify_intent_sync(
    asr_text: str,
    system_prompt: str,
    previous_response_id: str | None = None,
    response_meta: dict[str, object] | None = None,
) -> AgentIntent:
    client = OpenAI(
        base_url=os.getenv("ARK_BASE_URL", "https://ark.cn-beijing.volces.com/api/v3"),
        api_key=os.environ["ARK_API_KEY"],
    )
    kwargs: dict[str, object] = {
        "model": os.getenv("ARK_MODEL", "ep-20260524162148-866r6"),
        "input": [
            {
                "role": "system",
                "content": [{"type": "input_text", "text": system_prompt}],
            },
            {
                "role": "user",
                "content": [{"type": "input_text", "text": build_intent_user_message(asr_text)}],
            },
        ],
    }
    if previous_response_id:
        kwargs["previous_response_id"] = previous_response_id

    response = client.responses.create(**kwargs)
    if response_meta is not None:
        response_meta["id"] = getattr(response, "id", None)
    return parse_intent_response(extract_response_text(response))


def build_intent_user_message(asr_text: str) -> str:
    return (
        "请根据下面的语音 ASR 文本判断用户是否已经表达了可执行的代码/终端任务。\n"
        "如果足够清晰，请润色成可以直接交给 Kimi Code CLI 执行的 prompt。\n"
        "如果缺少关键目标、对象、路径或约束，请只提出一个最关键的澄清问题。\n\n"
        f"ASR 文本：{asr_text}"
    )


def extract_response_text(response: object) -> str:
    text = getattr(response, "output_text", None)
    if isinstance(text, str) and text.strip():
        return text

    output = getattr(response, "output", None) or []
    chunks: list[str] = []
    for item in output:
        for content in getattr(item, "content", []) or []:
            content_text = getattr(content, "text", None)
            if isinstance(content_text, str):
                chunks.append(content_text)
    return "".join(chunks)


def parse_intent_response(text: str) -> AgentIntent:
    try:
        data = json.loads(text)
    except json.JSONDecodeError:
        return AgentIntent(action="execute", prompt=text.strip())

    action = str(data.get("action") or "").strip().lower()
    if action == "clarify":
        return AgentIntent(action="clarify", clarification=str(data.get("question") or "").strip())
    return AgentIntent(action="execute", prompt=str(data.get("prompt") or "").strip())


async def run_kimi_code(prompt: str) -> AsyncIterator[str]:
    kimi_bin = resolve_kimi_bin()
    work_dir = os.getenv("KIMI_WORK_DIR", os.getcwd())
    timeout = float(os.getenv("KIMI_TIMEOUT_SECONDS", "300"))
    max_steps = os.getenv("KIMI_MAX_STEPS_PER_TURN")

    cmd = [
        kimi_bin,
        "--quiet",
        "--work-dir",
        work_dir,
        "-p",
        prompt,
    ]
    if max_steps:
        cmd[1:1] = ["--max-steps-per-turn", max_steps]

    try:
        process = await asyncio.create_subprocess_exec(
            *cmd,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
        )
    except FileNotFoundError:
        print(f"Kimi Code executable not found: {kimi_bin}", flush=True)
        yield "Kimi Code 未安装或服务端找不到命令。"
        return
    try:
        stdout, stderr = await asyncio.wait_for(process.communicate(), timeout=timeout)
    except TimeoutError:
        process.kill()
        await process.communicate()
        yield "Kimi Code 执行超时。"
        return

    stdout_text = stdout.decode("utf-8", errors="replace").strip()
    stderr_text = stderr.decode("utf-8", errors="replace").strip()
    if process.returncode != 0:
        print(
            f"Kimi Code failed: code={process.returncode}, stderr={stderr_text}",
            flush=True,
        )
        yield "Kimi Code 执行失败，请检查服务端配置。"
        return

    result = stdout_text or "Kimi Code 执行完成。"
    for char in result:
        yield char
        await asyncio.sleep(0.005)


def resolve_kimi_bin() -> str:
    configured = os.getenv("KIMI_CLI_BIN")
    if configured:
        return configured

    found = shutil.which("kimi")
    if found:
        return found

    for candidate in (
        "/home/exia/.local/bin/kimi",
        "/usr/local/bin/kimi",
        "/usr/bin/kimi",
    ):
        if os.path.exists(candidate):
            return candidate

    return "kimi"
