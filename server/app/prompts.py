from __future__ import annotations

from functools import lru_cache
from pathlib import Path

DEFAULT_SCENE = "default"
PROMPTS_DIR = Path(__file__).resolve().parents[1] / "prompts"


def get_prompts(scene: str | None) -> tuple[str, str, str | None]:
    normalized = normalize_scene(scene)
    system_prompt = read_prompt(normalized, "system")
    if system_prompt is not None:
        return normalized, system_prompt, read_prompt(normalized, "user")

    return (
        DEFAULT_SCENE,
        read_required_prompt(DEFAULT_SCENE, "system"),
        read_prompt(DEFAULT_SCENE, "user"),
    )


def normalize_scene(scene: str | None) -> str:
    value = (scene or DEFAULT_SCENE).strip() or DEFAULT_SCENE
    safe = "".join(char for char in value if char.isalnum() or char in ("-", "_"))
    return safe or DEFAULT_SCENE


def read_required_prompt(scene: str, name: str) -> str:
    prompt = read_prompt(scene, name)
    if prompt is None:
        raise RuntimeError(f"missing required prompt: prompts/{scene}/{name}.md")
    return prompt


@lru_cache(maxsize=128)
def read_prompt(scene: str, name: str) -> str | None:
    path = PROMPTS_DIR / scene / f"{name}.md"
    if not path.is_file():
        return None
    return path.read_text(encoding="utf-8").strip()
