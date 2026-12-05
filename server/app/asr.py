from __future__ import annotations

import asyncio
import os
import uuid

import httpx

from .audio import pcm_s16le_to_wav
from .tos_store import upload_wav_and_sign

async def transcribe_pcm(audio: bytes, sample_rate: int) -> str:
    print(f"ASR: received {len(audio)} bytes pcm at {sample_rate}Hz", flush=True)
    wav = pcm_s16le_to_wav(audio, sample_rate)
    print(f"ASR: wrapped wav size={len(wav)} bytes", flush=True)
    audio_url = await asyncio.to_thread(upload_wav_and_sign, wav)
    print("ASR: uploaded wav to TOS and generated signed URL", flush=True)
    return await transcribe_url(audio_url, sample_rate)


async def transcribe_url(audio_url: str, sample_rate: int) -> str:
    task_id = str(uuid.uuid4())
    api_key = required_env("VOLC_ASR_API_KEY")
    resource_id = os.getenv("VOLC_ASR_RESOURCE_ID", "volc.seedasr.auc")

    base_headers = {
        "X-Api-Key": api_key,
        "X-Api-Resource-Id": resource_id,
        "X-Api-Request-Id": task_id,
    }

    submit_body = {
        "user": {"uid": os.getenv("VOLC_ASR_UID", "m5stick-s3")},
        "audio": {
            "format": "wav",
            "url": audio_url,
            "codec": "raw",
            "rate": sample_rate,
            "bits": 16,
            "channel": 1,
        },
        "request": {
            "model_name": "bigmodel",
            "enable_itn": True,
            "enable_punc": True,
            "enable_ddc": True,
        },
    }

    submit_headers = {**base_headers, "X-Api-Sequence": "-1"}
    timeout = httpx.Timeout(20.0, connect=10.0)
    async with httpx.AsyncClient(timeout=timeout) as client:
        print(f"ASR: submitting task {task_id}", flush=True)
        submit_resp = await client.post(
            "https://openspeech.bytedance.com/api/v3/auc/bigmodel/submit",
            headers=submit_headers,
            json=submit_body,
        )
        submit_status = submit_resp.headers.get("X-Api-Status-Code")
        print(
            "ASR: submit status="
            f"{submit_status}, message={submit_resp.headers.get('X-Api-Message')}, "
            f"logid={submit_resp.headers.get('X-Tt-Logid')}",
            flush=True,
        )
        if submit_status != "20000000":
            raise RuntimeError(format_asr_error("submit", submit_resp))

        max_attempts = int(os.getenv("VOLC_ASR_QUERY_ATTEMPTS", "30"))
        interval = float(os.getenv("VOLC_ASR_QUERY_INTERVAL_SECONDS", "1.0"))
        for _ in range(max_attempts):
            await asyncio.sleep(interval)
            query_resp = await client.post(
                "https://openspeech.bytedance.com/api/v3/auc/bigmodel/query",
                headers=base_headers,
                json={},
            )
            status = query_resp.headers.get("X-Api-Status-Code")
            print(
                "ASR: query status="
                f"{status}, message={query_resp.headers.get('X-Api-Message')}, "
                f"logid={query_resp.headers.get('X-Tt-Logid')}",
                flush=True,
            )
            if status == "20000000":
                data = query_resp.json()
                text = data.get("result", {}).get("text", "")
                if not text:
                    raise RuntimeError("ASR succeeded but returned empty text")
                print(f"ASR: text={text}", flush=True)
                return text
            if status in {"20000001", "20000002"}:
                continue
            if status == "20000003":
                return "没有检测到人声"
            raise RuntimeError(format_asr_error("query", query_resp))

    raise RuntimeError("ASR query timed out")


def format_asr_error(stage: str, response: httpx.Response) -> str:
    status = response.headers.get("X-Api-Status-Code", "unknown")
    message = response.headers.get("X-Api-Message", "unknown")
    logid = response.headers.get("X-Tt-Logid", "unknown")
    body = response.text[:500]
    return f"ASR {stage} failed: status={status}, message={message}, logid={logid}, body={body}"


def required_env(name: str) -> str:
    value = os.getenv(name)
    if not value:
        raise RuntimeError(f"missing environment variable: {name}")
    return value
