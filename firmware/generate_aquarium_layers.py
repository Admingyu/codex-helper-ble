#!/usr/bin/env python3
"""Convert layered art to renderer textures. Run: python3 firmware/generate_aquarium_layers.py.

Requires Pillow. Source images are saved in assets/aquarium; no remote calls are made.
"""
from pathlib import Path
from PIL import Image, ImageOps

ROOT = Path(__file__).resolve().parent
ASSETS = ROOT / 'assets/aquarium'


def pack(name, image, bits, lines):
    """Emit a compact BGRA palette and I4/I8 indices, retaining a transparent entry."""
    rgba = image.convert('RGBA')
    rgb = Image.new('RGB', rgba.size)
    rgb.paste(rgba.convert('RGB'), mask=rgba.getchannel('A'))
    count = 1 << bits
    quantized = rgb.quantize(colors=count - 1, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    # Pillow omits unused palette entries; the on-device table always has 2**bits slots.
    colors = quantized.getpalette()
    colors += [0] * (count * 3 - len(colors))
    palette = [0, 0, 0, 0]
    for i in range(count - 1):
        red, green, blue = colors[i * 3:i * 3 + 3]
        palette.extend((blue, green, red, 255))
    indices = [index + 1 if a >= 60 else 0 for index, a in zip(quantized.tobytes(), rgba.getchannel('A').tobytes())]
    data = bytearray(palette)
    for y in range(image.height):
        row = indices[y * image.width:(y + 1) * image.width]
        if bits == 8:
            data.extend(row)
        else:
            data.extend((row[x] << 4) | (row[x + 1] if x + 1 < len(row) else 0) for x in range(0, len(row), 2))
    lines.append(f'/* {name}: {image.width}x{image.height}, {bits}-bit indexed texture. */')
    lines.append(f'static const uint8_t {name}_pixels[] = {{')
    for i in range(0, len(data), 24):
        lines.append('    ' + ','.join(f'0x{value:02x}' for value in data[i:i + 24]) + ',')
    lines.extend(['};', f'static const aquarium_texture_t {name} = '
                  f'{{{image.width}, {image.height}, {(image.width * bits + 7) // 8}, {bits}, {name}_pixels}};'])
    preview = Image.new('RGBA', image.size)
    preview.putdata([tuple(palette[index * 4 + j] for j in (2, 1, 0, 3)) for index in indices])
    preview.save(ASSETS / f'{name}.png')
    return len(data)


def main():
    """Build diffuse backdrop, separate plants and three stable views per fish species."""
    lines = ['/* Generated: python3 firmware/generate_aquarium_layers.py */', '#pragma once']
    total = pack('aquarium_floor', Image.open(ASSETS / 'diffuse-background-source.png').resize((240, 184), Image.Resampling.LANCZOS), 8, lines)
    plants = Image.open(ASSETS / 'plants-source.png').convert('RGBA')
    for i, size in enumerate(((64, 108), (60, 110))):
        cell = plants.crop((i * plants.width // 2, 0, (i + 1) * plants.width // 2, plants.height))
        bounds = cell.getchannel('A').point(lambda a: 255 if a >= 60 else 0).getbbox()
        if bounds is None:
            raise ValueError('Plant source cell is empty')
        image = ImageOps.contain(cell.crop(bounds), size, Image.Resampling.LANCZOS)
        total += pack(f'aquarium_plant_{i}', image, 4, lines)
    for species in range(3):
        for view, old_frame in enumerate((0, 8, 9)):
            image = Image.open(ASSETS / f'fish-{species}-{old_frame:02d}.png')
            total += pack(f'aquarium_fish_{species}_{view}', image, 4, lines)
    lines.append('/* Side, three-quarter and frontal views; opposite views reuse mirrored sampling. */')
    lines.append('static const aquarium_texture_t *const aquarium_fish_views[3][3] = {')
    for species in range(3):
        lines.append('    {' + ','.join(f'&aquarium_fish_{species}_{view}' for view in range(3)) + '},')
    lines.append('};')
    lines.append('static const aquarium_texture_t *const aquarium_plants[2] = {&aquarium_plant_0, &aquarium_plant_1};')
    (ROOT / 'main/box0_aquarium_assets.h').write_text('\n'.join(lines) + '\n')
    print(f'Layered texture payload: {total} bytes; 9 fish views and 2 independent plants')


if __name__ == '__main__':
    main()
