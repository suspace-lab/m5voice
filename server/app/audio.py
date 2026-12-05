from __future__ import annotations

import io
import wave


def pcm_s16le_to_wav(pcm: bytes, sample_rate: int) -> bytes:
    """Wrap raw mono PCM s16le audio in a WAV container."""
    output = io.BytesIO()
    with wave.open(output, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(sample_rate)
        wav.writeframes(pcm)
    return output.getvalue()
