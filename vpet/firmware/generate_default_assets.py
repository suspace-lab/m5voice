#!/usr/bin/env python3
"""Generate the firmware asset header from extracted VPet PNG frames."""

from __future__ import annotations

from pathlib import Path

from PIL import Image


FRAME_NAMES = ("walk_0", "walk_1", "attack", "tired")
FRAME_ENUMS = ("kFrameWalk0", "kFrameWalk1", "kFrameAttack", "kFrameTired")


def rgb565(red: int, green: int, blue: int) -> int:
    return ((red & 0xF8) << 8) | ((green & 0xFC) << 3) | (blue >> 3)


def load_frame(path: Path) -> Image.Image:
    frame = Image.open(path).convert("RGBA")
    if frame.size != (16, 16):
        raise ValueError(f"{path} is {frame.size}, expected 16x16")
    return frame


def format_words(values: list[int]) -> str:
    lines = []
    for offset in range(0, len(values), 16):
        chunk = values[offset : offset + 16]
        lines.append("    " + ", ".join(f"0x{value:04X}" for value in chunk) + ",")
    return "\n".join(lines)


def main() -> None:
    base_dir = Path(__file__).resolve().parents[1]
    source_root = base_dir / "extracted_all"
    output = Path(__file__).resolve().parent / "VPetDefaultAssets.h"

    pet_dirs = sorted(path for path in source_root.glob("digimon_*") if path.is_dir())
    if not pet_dirs:
        raise ValueError(f"No digimon_* directories found under {source_root}")

    all_frames = []
    for pet_dir in pet_dirs:
        all_frames.append([load_frame(pet_dir / f"{name}.png") for name in FRAME_NAMES])

    width, height = all_frames[0][0].size
    alpha_bytes = (width * height + 7) // 8

    pixel_blocks = []
    alpha_blocks = []
    for pet_frames in all_frames:
        pet_pixels = []
        pet_alpha = []
        for frame in pet_frames:
            pixels = []
            alpha = []
            mask = 0
            bit = 0
            for y in range(height):
                for x in range(width):
                    red, green, blue, value = frame.getpixel((x, y))
                    pixels.append(rgb565(red, green, blue) if value else 0)
                    if value:
                        mask |= 1 << bit
                    bit += 1
                    if bit == 8:
                        alpha.append(mask)
                        mask = 0
                        bit = 0
            pet_pixels.append(pixels)
            pet_alpha.append(alpha)
        pixel_blocks.append(pet_pixels)
        alpha_blocks.append(pet_alpha)

    content = [
        "#pragma once",
        "",
        "#include <Arduino.h>",
        "#include <pgmspace.h>",
        "",
        "namespace vpet::assets {",
        "",
        f"static constexpr uint8_t kFrameWidth = {width};",
        f"static constexpr uint8_t kFrameHeight = {height};",
        f"static constexpr uint8_t kFrameCount = {len(FRAME_NAMES)};",
        f"static constexpr uint8_t kFrameAlphaBytes = {alpha_bytes};",
        f"static constexpr uint8_t kPetCount = {len(all_frames)};",
        "",
    ]
    for index, enum_name in enumerate(FRAME_ENUMS):
        content.append(f"static constexpr uint8_t {enum_name} = {index};")
    content.extend(
        [
            "",
            "static constexpr uint16_t kFramePixels[kPetCount][kFrameCount][kFrameWidth * kFrameHeight] PROGMEM = {",
        ]
    )
    for pet_pixels in pixel_blocks:
        content.append("  {")
        for pixels in pet_pixels:
            content.append("    {")
            content.append(format_words(pixels).replace("    ", "      ", 1))
            content.append("    },")
        content.append("  },")
    content.extend(
        [
            "};",
            "",
            "static constexpr uint8_t kFrameAlpha[kPetCount][kFrameCount][kFrameAlphaBytes] PROGMEM = {",
        ]
    )
    for pet_alpha in alpha_blocks:
        content.append("  {")
        for alpha in pet_alpha:
            content.append("    {" + ", ".join(f"0x{value:02X}" for value in alpha) + "},")
        content.append("  },")
    content.extend(["};", "", "}  // namespace vpet::assets", ""])

    output.write_text("\n".join(content), encoding="utf-8")
    print(output)


if __name__ == "__main__":
    main()
