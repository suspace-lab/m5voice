from __future__ import annotations

import os
import uuid

import tos


def upload_wav_and_sign(wav: bytes) -> str:
    """Upload WAV bytes to TOS and return a temporary signed GET URL."""
    access_key = required_env("TOS_ACCESS_KEY")
    secret_key = required_env("TOS_SECRET_KEY")
    endpoint = required_env("TOS_ENDPOINT")
    region = required_env("TOS_REGION")
    bucket = required_env("TOS_BUCKET")
    prefix = os.getenv("TOS_PREFIX", "m5voice/")

    key = f"{prefix.rstrip('/')}/{uuid.uuid4()}.wav"
    client = tos.TosClientV2(access_key, secret_key, endpoint, region)
    client.put_object(bucket, key, content=wav)

    signed = client.pre_signed_url(
        tos.HttpMethodType.Http_Method_Get,
        bucket=bucket,
        key=key,
        expires=int(os.getenv("TOS_SIGN_EXPIRES", "3600")),
    )
    return signed.signed_url


def required_env(name: str) -> str:
    value = os.getenv(name)
    if not value:
        raise RuntimeError(f"missing environment variable: {name}")
    return value
