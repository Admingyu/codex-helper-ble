#!/usr/bin/env python3
"""Build the native firmware renderer and encode its complete 24-second scene preview.

Run from repo root: python3 tools/preview_aquarium.py
Requires cc, ffmpeg. Writes docs/previews/aquarium-v2.mp4 and aquarium-v2.gif.
No device access or flashing occurs. Frames come from firmware C, not a Python simulation.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'docs/previews'


def main():
    """Compile once, pipe exact RGB565 frames to ffmpeg, and extract review artifacts."""
    OUTPUT.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='box0-aquarium-preview-') as directory:
        executable = Path(directory) / 'preview'
        subprocess.run(['cc', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'firmware/main'),
                        str(ROOT / 'tools/preview_aquarium.c'), str(ROOT / 'firmware/main/box0_aquarium.c'),
                        str(ROOT / 'firmware/main/box0_fish_motion.c'), '-lm', '-o', str(executable)], check=True)
        producer = subprocess.Popen([str(executable)], stdout=subprocess.PIPE)
        try:
            subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 'rawvideo',
                            '-pixel_format', 'rgb565le', '-video_size', '240x184', '-framerate', '25', '-i', '-',
                            '-vf', 'scale=720:552:flags=neighbor', '-c:v', 'libx264', '-crf', '16',
                            '-pix_fmt', 'yuv420p', '-movflags', '+faststart', str(OUTPUT / 'aquarium-v2.mp4')],
                           stdin=producer.stdout, check=True)
        finally:
            producer.stdout.close()
            code = producer.wait()
        if code:
            raise RuntimeError(f'Firmware preview process exited with status {code}')
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-i', str(OUTPUT / 'aquarium-v2.mp4'),
                        '-filter_complex', '[0:v]scale=480:368:flags=neighbor,split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=none',
                        str(OUTPUT / 'aquarium-v2.gif')], check=True)
        for second in (0, 5, 10, 15, 20):
            subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-ss', str(second),
                            '-i', str(OUTPUT / 'aquarium-v2.mp4'), '-frames:v', '1',
                            str(OUTPUT / f'aquarium-v2-{second:02d}.png')], check=True)
    print(OUTPUT / 'aquarium-v2.mp4')
    print(OUTPUT / 'aquarium-v2.gif')


if __name__ == '__main__':
    main()
