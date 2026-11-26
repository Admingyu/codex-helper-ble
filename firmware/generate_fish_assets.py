#!/usr/bin/env python3
"""Pack approved ImageGen artwork as LVGL indexed images; no generation API needed.

Run: python3 firmware/generate_fish_assets.py
Input PNGs live in firmware/assets/aquarium. Requires Pillow.
"""
from pathlib import Path
from PIL import Image, ImageOps

ROOT = Path(__file__).resolve().parent
ASSETS = ROOT / 'assets' / 'aquarium'
SIZES = ((64, 48), (40, 30), (24, 18))


def emit(name, image, bits, lines):
    """Quantize one image to BGRA palette + packed I4/I8 bytes used by LVGL."""
    count = 1 << bits
    rgba = image.convert('RGBA')
    # Reserve index zero for transparency; avoid counting transparent RGB in the palette.
    visible = Image.new('RGB', rgba.size)
    visible.paste(rgba.convert('RGB'), mask=rgba.getchannel('A'))
    quantized = visible.quantize(colors=count - 1, method=Image.Quantize.MEDIANCUT,
                                 dither=Image.Dither.NONE)
    colors = quantized.getpalette()[:(count - 1) * 3]
    palette = bytearray((0, 0, 0, 0))
    for i in range(count - 1):
        red, green, blue = colors[i * 3:i * 3 + 3]
        palette.extend((blue, green, red, 255))
    data = bytearray(palette)
    indices = list(quantized.tobytes())
    alpha = rgba.getchannel('A').tobytes()
    indices = [index + 1 if a >= 50 else 0 for index, a in zip(indices, alpha)]
    for y in range(image.height):
        row = indices[y * image.width:(y + 1) * image.width]
        if bits == 8:
            data.extend(row)
        else:
            data.extend((row[x] << 4) | (row[x + 1] if x + 1 < len(row) else 0)
                        for x in range(0, len(row), 2))
    lines.append(f'/* {name}: {image.width}x{image.height}, indexed {bits}-bit palette. */')
    lines.append(f'static const uint8_t {name}_data[] = {{')
    for offset in range(0, len(data), 24):
        lines.append('    ' + ','.join(f'0x{x:02x}' for x in data[offset:offset + 24]) + ',')
    lines.extend(['};', f'static const lv_image_dsc_t {name} = {{',
                  f'    .header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I{bits}, '
                  f'.w = {image.width}, .h = {image.height}, .stride = {(image.width * bits + 7) // 8}}},',
                  f'    .data_size = sizeof({name}_data), .data = {name}_data,', '};'])
    # Reconstruct the exact quantized representation for preview/QA.
    output = Image.new('RGBA', image.size)
    output.putdata([tuple(palette[i * 4 + j] for j in (2, 1, 0, 3)) for i in indices])
    return output


def main():
    """Slice the 8x3 atlas, normalize poses without stretching, and pack resources."""
    background = Image.open(ASSETS / 'background-source.png').convert('RGB').resize((240, 184), Image.Resampling.LANCZOS)
    atlas = Image.open(ASSETS / 'fish-atlas-source.png').convert('RGBA')
    if atlas.size != (2048, 768) or atlas.getchannel('A').getextrema()[0] != 0:
        raise ValueError('Expected a transparent 2048x768 atlas with 8 columns and 3 rows')
    lines = ['/* Generated: python3 firmware/generate_fish_assets.py */', '#pragma once', '#include "lvgl.h"']
    backdrop = emit('box0_tank_backdrop', background, 8, lines)
    all_frames = []
    for species, (width, height) in enumerate(SIZES):
        cells = [atlas.crop((col * 256, species * 256, (col + 1) * 256, (species + 1) * 256)) for col in range(8)]
        # Use a single scale for every pose so turning foreshortens rather than expanding.
        bounds = [cell.getchannel('A').point(lambda a: 255 if a >= 50 else 0).getbbox() for cell in cells]
        if any(box is None for box in bounds):
            raise ValueError(f'Missing sprite in row {species}')
        scale = min((width - 2) / max(b[2] - b[0] for b in bounds),
                    (height - 2) / max(b[3] - b[1] for b in bounds))
        poses = []
        for cell, box in zip(cells, bounds):
            sprite = cell.crop(box)
            sprite = sprite.resize((max(1, round(sprite.width * scale)), max(1, round(sprite.height * scale))), Image.Resampling.LANCZOS)
            frame = Image.new('RGBA', (width, height))
            frame.alpha_composite(sprite, ((width - sprite.width) // 2, (height - sprite.height) // 2))
            poses.append(frame)
        # 0..3 right swim, 4..7 left swim, 8..11 genuine turn views.
        frames = poses[:4] + [ImageOps.mirror(pose) for pose in poses[:4]] + poses[4:]
        # Trim transparent margins before packing; keep a one-pixel transparent guard.
        # This saves Flash without reducing color precision or visible fish detail.
        packed = []
        for i, frame in enumerate(frames):
            box = frame.getchannel('A').point(lambda a: 255 if a >= 50 else 0).getbbox()
            frame = frame.crop((max(0, box[0] - 1), max(0, box[1] - 1),
                                min(width, box[2] + 1), min(height, box[3] + 1)))
            packed.append(emit(f'box0_fish_{species}_{i}', frame, 4, lines))
        all_frames.append(packed)
    lines.append('/* Per-species swim-right, swim-left and turning frame descriptors. */')
    lines.append('static const lv_image_dsc_t *const box0_fish_frames[3][12] = {')
    for species in range(3):
        lines.append('    {' + ','.join(f'&box0_fish_{species}_{i}' for i in range(12)) + '},')
    lines.append('};')
    (ROOT / 'main' / 'box0_fish_assets.h').write_text('\n'.join(lines) + '\n')
    backdrop.save(ASSETS / 'background.png')
    contact = Image.new('RGBA', (64 * 12, 56 * 3))
    for species, frames in enumerate(all_frames):
        for i, frame in enumerate(frames):
            frame.save(ASSETS / f'fish-{species}-{i:02d}.png')
            contact.alpha_composite(frame, (i * 64 + (64 - frame.width) // 2, species * 56))
    contact.save(ASSETS / 'animation-frames.png')
    preview = Image.new('RGBA', (240, 240), '#081018')
    preview.alpha_composite(backdrop, (0, 28))
    for species, xy in enumerate(((55, 100), (146, 76), (67, 62))):
        preview.alpha_composite(all_frames[species][0], xy)
    preview.convert('RGB').save(ROOT / 'assets' / 'fish_tank_preview.png')
    animation = []
    for index in range(32):
        canvas = backdrop.copy()
        # Show a slow crossing and a real reversal; firmware uses the motion model.
        frame_index = index % 4 if index < 12 else (8 + (index - 12) // 2 if index < 20 else 4 + index % 4)
        for species, frames in enumerate(all_frames):
            x = (38 + species * 44 + min(index, 32 - index) * 2)
            frame = frames[frame_index]
            canvas.alpha_composite(frame, (x - frame.width // 2, 64 + species * 32 - frame.height // 2))
        animation.append(canvas.convert('RGB'))
    animation[0].save(ASSETS / 'animation-preview.gif', save_all=True, append_images=animation[1:], duration=110, loop=0, disposal=2)


if __name__ == '__main__':
    main()
