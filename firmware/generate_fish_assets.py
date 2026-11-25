#!/usr/bin/env python3
"""Generate crisp RGB565/ARGB8888 LVGL aquarium assets and a 240x240 preview.

Run: python3 firmware/generate_fish_assets.py
Requires Pillow. The generated header and PNG are committed with the firmware.
"""

from pathlib import Path

from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parent
ASSETS = ROOT / "assets"


def make_background():
    """Paint an isometric room with darker side walls and a lit gravel floor."""
    image = Image.new("RGB", (120, 92), "#061824")
    draw = ImageDraw.Draw(image)
    draw.rectangle((0, 0, 119, 91), fill="#071620")
    draw.polygon([(0, 0), (20, 8), (20, 63), (0, 82)], fill="#0b2935")
    draw.polygon([(119, 0), (99, 8), (99, 63), (119, 82)], fill="#0b2935")
    draw.rectangle((20, 8, 99, 62), fill="#0b3542")
    for y in range(9, 62, 8):
        draw.line((21, y, 98, y), fill="#10434c")
    for x in range(29, 99, 12):
        draw.line((x, 10, x, 60), fill="#0d3a46")
    draw.polygon([(0, 82), (20, 63), (99, 63), (119, 82), (119, 91), (0, 91)], fill="#28414a")
    for i in range(7):
        y = 64 + i * 4
        inset = max(0, 20 - i * 4)
        draw.line((inset, y, 119 - inset, y), fill="#34545a" if i % 2 else "#314b52")
    for x in range(10, 120, 14):
        draw.line((x, 64, max(0, x - 19), 91), fill="#3b5b5d")
    draw.line((0, 0, 20, 8, 99, 8, 119, 0), fill="#287082", width=2)
    draw.line((20, 8, 20, 63, 0, 82), fill="#205b6b", width=2)
    draw.line((99, 8, 99, 63, 119, 82), fill="#205b6b", width=2)
    draw.line((20, 63, 99, 63), fill="#4b8b90", width=2)
    draw.line((0, 81, 119, 81), fill="#74a69b")
    for x, y in [(32, 20), (70, 17), (85, 29), (44, 42), (92, 50), (14, 29)]:
        draw.rectangle((x, y, x + 1, y + 1), fill="#368896")
    for x, y in [(8, 86), (23, 79), (35, 88), (55, 73), (74, 84), (102, 77), (115, 89)]:
        draw.rectangle((x, y, x + 2, y + 1), fill="#77927b")
    draw.polygon([(46, 65), (49, 58), (54, 59), (58, 65)], fill="#193d4a")
    draw.polygon([(57, 66), (64, 61), (70, 64), (72, 67)], fill="#173945")
    return image


def make_fish(colors, tail_up):
    """Draw a shaded 26x16 fish; the tail pose alternates while swimming."""
    outline, dark, body, light = colors
    image = Image.new("RGBA", (26, 16), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    tail = [(2, 8), (0, 3 if tail_up else 5), (6, 6), (6, 10), (0, 13 if tail_up else 11)]
    draw.polygon(tail, fill=outline)
    draw.polygon([(2, 8), (1, 5 if tail_up else 6), (7, 8), (1, 11 if tail_up else 10)], fill=dark)
    draw.polygon([(4, 6), (9, 3), (17, 3), (23, 6), (25, 8), (22, 11), (16, 13), (9, 12), (4, 10)], fill=outline)
    draw.polygon([(6, 6), (10, 4), (17, 4), (22, 6), (23, 8), (21, 10), (16, 11), (9, 10), (6, 9)], fill=body)
    draw.polygon([(9, 5), (14, 3), (18, 4), (16, 6)], fill=dark)
    draw.line((8, 7, 18, 5), fill=light, width=2)
    draw.line((10, 10, 18, 10), fill=dark, width=2)
    draw.rectangle((20, 6, 21, 7), fill="#091b25")
    draw.point((20, 6), fill="#ffffff")
    return image


def make_plant():
    """Paint a foreground plant that occludes fish to reinforce depth."""
    image = Image.new("RGBA", (20, 42), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    for points, shade in [
        ([(10, 41), (7, 29), (3, 23), (2, 12), (5, 18), (7, 24), (11, 41)], "#125a59"),
        ([(10, 41), (10, 23), (14, 14), (16, 5), (17, 17), (13, 28), (12, 41)], "#207d68"),
        ([(10, 41), (6, 33), (1, 30), (0, 23), (5, 28), (11, 36)], "#269a72"),
        ([(12, 40), (14, 30), (18, 25), (19, 19), (16, 25), (11, 36)], "#37aa77"),
    ]:
        draw.polygon(points, fill=shade)
    draw.line((10, 40, 10, 19), fill="#74c28a", width=2)
    draw.rectangle((6, 39, 14, 41), fill="#476659")
    return image


def emit_image(name, image, lines):
    """Write a constant LVGL descriptor with native RGB565 or BGRA pixel bytes."""
    transparent = image.mode == "RGBA"
    data = bytearray()
    pixels = image.load()
    for y in range(image.height):
        for x in range(image.width):
            pixel = pixels[x, y]
            if transparent:
                red, green, blue, alpha = pixel
                data.extend((blue, green, red, alpha))
            else:
                red, green, blue = pixel
                rgb565 = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)
                data.extend((rgb565 & 255, rgb565 >> 8))
    lines.append(f"/* {name}: {image.width}x{image.height} {'ARGB8888' if transparent else 'RGB565'} pixel art. */")
    lines.append(f"static const uint8_t {name}_data[] = {{")
    for offset in range(0, len(data), 24):
        lines.append("    " + ", ".join(f"0x{value:02x}" for value in data[offset:offset + 24]) + ",")
    lines.append("};")
    lines.append(
        f"static const lv_image_dsc_t {name} = {{\n"
        f"    .header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_{'ARGB8888' if transparent else 'RGB565'}, "
        f".w = {image.width}, .h = {image.height}, .stride = {image.width * (4 if transparent else 2)}}},\n"
        f"    .data_size = sizeof({name}_data), .data = {name}_data,\n}};"
    )


def main():
    """Build reproducible firmware resources plus a visual reference PNG."""
    ASSETS.mkdir(exist_ok=True)
    backdrop = make_background()
    plant = make_plant()
    palettes = [
        ("#51251f", "#a34d30", "#ed9351", "#ffe1a0"),
        ("#1a3448", "#246884", "#5ac4c6", "#c2f4dd"),
        ("#412443", "#92548b", "#d997b7", "#ffd6df"),
    ]
    lines = ["/* Generated by firmware/generate_fish_assets.py. Run: python3 firmware/generate_fish_assets.py */",
             "#pragma once", "#include \"lvgl.h\""]
    emit_image("box0_tank_backdrop", backdrop, lines)
    emit_image("box0_tank_plant", plant, lines)
    fish = []
    for species, palette in enumerate(palettes):
        frames = []
        for frame in range(2):
            right = make_fish(palette, frame == 0)
            left = right.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
            emit_image(f"box0_fish_{species}_{frame}_right", right, lines)
            emit_image(f"box0_fish_{species}_{frame}_left", left, lines)
            frames.append(right)
        fish.append(frames[0])
    (ROOT / "main" / "box0_fish_assets.h").write_text("\n".join(lines) + "\n", encoding="utf-8")
    preview = Image.new("RGB", (240, 240), "#08404b")
    preview.paste(backdrop.resize((240, 184), Image.Resampling.NEAREST), (0, 28))
    for sprite, position, size in zip(fish, [(52, 90), (145, 114), (90, 145)], [(52, 32), (39, 24), (31, 20)]):
        enlarged = sprite.resize(size, Image.Resampling.NEAREST)
        preview.paste(enlarged, position, enlarged)
    enlarged_plant = plant.resize((40, 84), Image.Resampling.NEAREST)
    preview.paste(enlarged_plant, (14, 127), enlarged_plant)
    preview.paste(enlarged_plant, (190, 130), enlarged_plant)
    preview.save(ASSETS / "fish_tank_preview.png")


if __name__ == "__main__":
    main()
