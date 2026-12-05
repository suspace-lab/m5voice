#!/usr/bin/env python3
"""Extract Digimon LCD sprite frames from a transparent-grid sprite sheet."""

from __future__ import annotations

import argparse
import json
import shutil
from dataclasses import asdict, dataclass
from pathlib import Path

from PIL import Image, ImageDraw


DEFAULT_SHEET = "LCD Handhelds - Digimon Digital Monster Ver. 20th - Digimon - Digimon.png"
DEFAULT_OUTPUT_DIR = "extracted_all"
DEFAULT_FRAME_NAMES = ("walk_0", "walk_1", "attack", "tired")
WHITE_THRESHOLD = 250


@dataclass(frozen=True)
class Frame:
    name: str
    file: str
    x: int
    y: int
    width: int
    height: int


@dataclass(frozen=True)
class SpriteRow:
    index: int
    source_row: int
    source_group: int
    source_y: int
    y: int
    frames: list[Frame]


def find_runs(values: list[bool]) -> list[tuple[int, int]]:
    runs: list[tuple[int, int]] = []
    start: int | None = None
    for index, value in enumerate([*values, False]):
        if value and start is None:
            start = index
        elif not value and start is not None:
            runs.append((start, index - 1))
            start = None
    return runs


def detect_transparent_row_starts(image: Image.Image) -> list[int]:
    alpha = image.getchannel("A")
    width, height = image.size
    row_has_transparency = [
        any(alpha.getpixel((x, y)) == 0 for x in range(width)) for y in range(height)
    ]
    return [start for start, _end in find_runs(row_has_transparency)]


def detect_transparent_row_runs(image: Image.Image) -> list[tuple[int, int]]:
    alpha = image.getchannel("A")
    width, height = image.size
    row_has_transparency = [
        any(alpha.getpixel((x, y)) == 0 for x in range(width)) for y in range(height)
    ]
    return find_runs(row_has_transparency)


def detect_first_transparent_pixel(image: Image.Image) -> tuple[int, int]:
    alpha = image.getchannel("A")
    width, height = image.size
    for y in range(height):
        for x in range(width):
            if alpha.getpixel((x, y)) == 0:
                return x, y
    raise ValueError("No transparent pixels found in sprite sheet")


def paste_on_checkerboard(frame: Image.Image, scale: int) -> Image.Image:
    frame = frame.convert("RGBA")
    width, height = frame.size
    tile = max(2, scale * 2)
    background = Image.new("RGBA", (width, height), (255, 255, 255, 255))
    pixels = background.load()
    for y in range(height):
        for x in range(width):
            if ((x // tile) + (y // tile)) % 2:
                pixels[x, y] = (220, 220, 220, 255)
    background.alpha_composite(frame)
    return background.resize((width * scale, height * scale), Image.Resampling.NEAREST)


def count_sprite_pixels(frame: Image.Image) -> int:
    data = frame.convert("RGBA").tobytes()
    count = 0
    for index in range(0, len(data), 4):
        red, green, blue, alpha = data[index : index + 4]
        if alpha == 0:
            continue
        if red >= WHITE_THRESHOLD and green >= WHITE_THRESHOLD and blue >= WHITE_THRESHOLD:
            continue
        count += 1
    return count


def is_white_pixel(red: int, green: int, blue: int, alpha: int) -> bool:
    return (
        alpha == 255
        and red >= WHITE_THRESHOLD
        and green >= WHITE_THRESHOLD
        and blue >= WHITE_THRESHOLD
    )


def has_all_white_edge(frame: Image.Image) -> bool:
    frame = frame.convert("RGBA")
    width, height = frame.size
    pixels = frame.load()

    top = all(is_white_pixel(*pixels[x, 0]) for x in range(width))
    bottom = all(is_white_pixel(*pixels[x, height - 1]) for x in range(width))
    left = all(is_white_pixel(*pixels[0, y]) for y in range(height))
    right = all(is_white_pixel(*pixels[width - 1, y]) for y in range(height))
    return top or bottom or left or right


def group_has_all_white_edge(
    image: Image.Image,
    starts: list[int],
    y: int,
    frame_width: int,
    frame_height: int,
) -> bool:
    for x in starts:
        frame = image.crop((x, y, x + frame_width, y + frame_height))
        if has_all_white_edge(frame):
            return True
    return False


def adjust_group_y(
    image: Image.Image,
    starts: list[int],
    source_y: int,
    frame_width: int,
    frame_height: int,
    max_adjust: int,
) -> int:
    for offset in range(max_adjust + 1):
        y = source_y + offset
        if not group_has_all_white_edge(image, starts, y, frame_width, frame_height):
            return y
    return source_y


def is_interesting_pixel(red: int, green: int, blue: int, alpha: int) -> bool:
    if alpha == 0:
        return True
    return not (red >= WHITE_THRESHOLD and green >= WHITE_THRESHOLD and blue >= WHITE_THRESHOLD)


def detect_frame_starts(
    image: Image.Image,
    y: int,
    frame_height: int,
    min_x: int,
    min_run_width: int,
) -> list[int]:
    pixels = image.load()
    width, height = image.size
    column_has_frame = []
    for x in range(width):
        has_frame_pixel = False
        for yy in range(y, min(y + frame_height, height)):
            red, green, blue, alpha = pixels[x, yy]
            if is_interesting_pixel(red, green, blue, alpha):
                has_frame_pixel = True
                break
        column_has_frame.append(has_frame_pixel)

    starts: list[int] = []
    for start, end in find_runs(column_has_frame):
        run_width = end - start + 1
        if start < min_x:
            continue
        if start + min_run_width > width:
            continue
        if run_width >= min_run_width:
            starts.append(start)
    return starts


def split_frame_groups(starts: list[int], max_frame_gap: int, min_frames: int) -> list[list[int]]:
    groups: list[list[int]] = []
    current: list[int] = []
    for start in starts:
        if current and start - current[-1] > max_frame_gap:
            if len(current) >= min_frames:
                groups.append(current)
            current = []
        current.append(start)
    if len(current) >= min_frames:
        groups.append(current)
    return groups


def frame_name(index: int) -> str:
    if index < len(DEFAULT_FRAME_NAMES):
        return DEFAULT_FRAME_NAMES[index]
    return f"mono_{index - len(DEFAULT_FRAME_NAMES):02d}"


def build_contact_sheet(rows: list[SpriteRow], root: Path, output: Path, scale: int) -> None:
    if not rows:
        return

    sample = Image.open(root / rows[0].frames[0].file).convert("RGBA")
    frame_w, frame_h = sample.size
    label_w = 44
    gap = 6
    pad = 8
    max_frames = max(len(row.frames) for row in rows)
    sheet_w = label_w + pad + (frame_w * scale + gap) * max_frames + pad
    sheet_h = pad + (frame_h * scale + gap) * len(rows)
    sheet = Image.new("RGBA", (sheet_w, sheet_h), (255, 255, 255, 255))

    for row in rows:
        y = pad + row.index * (frame_h * scale + gap)
        label = f"{row.index}"
        ImageDraw.Draw(sheet).text((8, y + frame_h * scale // 2 - 5), label, fill=(0, 0, 0))
        for frame_index, frame in enumerate(row.frames):
            frame_image = Image.open(root / frame.file)
            preview = paste_on_checkerboard(frame_image, scale)
            x = label_w + pad + frame_index * (frame_w * scale + gap)
            sheet.alpha_composite(preview, (x, y))

    output.parent.mkdir(parents=True, exist_ok=True)
    sheet.convert("RGB").save(output)


def extract(args: argparse.Namespace) -> None:
    sheet_path = args.sheet
    output_dir = args.output
    if args.clean and output_dir.exists():
        shutil.rmtree(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)

    image = Image.open(sheet_path).convert("RGBA")
    first_x, first_y = detect_first_transparent_pixel(image)
    row_runs = detect_transparent_row_runs(image)
    if args.max_row_gap is not None:
        grouped_runs = [row_runs[0]]
        for start, end in row_runs[1:]:
            if start - grouped_runs[-1][0] > args.max_row_gap:
                break
            grouped_runs.append((start, end))
        row_runs = grouped_runs

    if args.max_rows is not None:
        row_runs = row_runs[: args.max_rows]

    rows: list[SpriteRow] = []

    for source_row, (y, _row_end) in enumerate(row_runs):
        starts = detect_frame_starts(
            image=image,
            y=y,
            frame_height=args.frame_height,
            min_x=args.min_x,
            min_run_width=args.min_run_width,
        )
        frame_groups = split_frame_groups(
            starts=starts,
            max_frame_gap=args.max_frame_gap,
            min_frames=args.min_frames,
        )

        for source_group, group_starts in enumerate(frame_groups):
            group_y = adjust_group_y(
                image=image,
                starts=group_starts,
                source_y=y,
                frame_width=args.frame_width,
                frame_height=args.frame_height,
                max_adjust=args.max_y_adjust,
            )
            row_index = len(rows)
            row_dir = output_dir / f"digimon_{row_index:03d}"
            row_dir.mkdir(parents=True, exist_ok=True)
            frames: list[Frame] = []
            sprite_pixels = 0

            for frame_index, x in enumerate(group_starts):
                name = frame_name(frame_index)
                crop_box = (x, group_y, x + args.frame_width, group_y + args.frame_height)
                frame = image.crop(crop_box)
                sprite_pixels += count_sprite_pixels(frame)
                frame_path = row_dir / f"{name}.png"
                frame.save(frame_path)
                frames.append(
                    Frame(
                        name=name,
                        file=frame_path.relative_to(output_dir).as_posix(),
                        x=x,
                        y=group_y,
                        width=args.frame_width,
                        height=args.frame_height,
                    )
                )

            if sprite_pixels == 0:
                shutil.rmtree(row_dir)
                continue

            rows.append(
                SpriteRow(
                    index=row_index,
                    source_row=source_row,
                    source_group=source_group,
                    source_y=y,
                    y=group_y,
                    frames=frames,
                )
            )

    manifest = {
        "source": sheet_path.name,
        "source_size": {"width": image.width, "height": image.height},
        "first_transparent_pixel": {"x": first_x, "y": first_y},
        "frame_size": {"width": args.frame_width, "height": args.frame_height},
        "min_x": args.min_x,
        "max_frame_gap": args.max_frame_gap,
        "min_frames": args.min_frames,
        "rows": [asdict(row) for row in rows],
    }
    (output_dir / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )

    build_contact_sheet(
        rows=rows,
        root=output_dir,
        output=output_dir / "contact_sheet.png",
        scale=args.preview_scale,
    )

    print(f"source: {sheet_path}")
    print(f"first transparent pixel: ({first_x}, {first_y})")
    print(f"digimon extracted: {len(rows)}")
    print(f"frames extracted: {sum(len(row.frames) for row in rows)}")
    print(f"output: {output_dir}")


def parse_args() -> argparse.Namespace:
    base_dir = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sheet", type=Path, default=base_dir / DEFAULT_SHEET)
    parser.add_argument("--output", type=Path, default=base_dir / DEFAULT_OUTPUT_DIR)
    parser.add_argument("--frame-width", type=int, default=16)
    parser.add_argument("--frame-height", type=int, default=16)
    parser.add_argument("--min-x", type=int, default=90)
    parser.add_argument("--min-run-width", type=int, default=15)
    parser.add_argument("--max-frame-gap", type=int, default=60)
    parser.add_argument("--min-frames", type=int, default=4)
    parser.add_argument("--max-rows", type=int, default=None)
    parser.add_argument("--max-row-gap", type=int, default=30)
    parser.add_argument("--max-y-adjust", type=int, default=4)
    parser.add_argument("--preview-scale", type=int, default=6)
    parser.add_argument("--clean", action=argparse.BooleanOptionalAction, default=True)
    return parser.parse_args()


if __name__ == "__main__":
    extract(parse_args())
