# Aquarium artwork and animation

The display represents the front glass. The back and side glass seams remain visible; the rim and water surface stay outside the picture. Lighting is baked into the assets: clear dark water, overhead dappled highlights, sharp saturated fish and plants. The light pattern is static in this version.

The approved concept is `approved-concept.png`. The final fish lengths are approximately 62, 38 and 22 LCD pixels, about half the concept's proportions. Species unlock at the existing 0/6/15 feeding milestones. Pixel size stays fixed; progression unlocks residents.

## Resources

- `background-source.png`: ImageGen background with all fish removed.
- `fish-atlas-source.png`: transparent ImageGen atlas, 8 columns × 3 species.
- `background.png`: 240×184 I8 quantized artwork used below the status bar.
- `fish-{species}-{frame}.png`: exact quantized I4 frame assets, trimmed of transparent margins.
- `animation-frames.png`: all 36 packed frames, including mirrored swim cycles.
- `animation-preview.gif`: illustrative swim/turn cycle, not a recording of the device or the steering model.
- `lvgl-render-check.png`: host LVGL software framebuffer capture with the packed resources.

Frame indices 0–3 are rightward swim, 4–7 leftward swim, 8–11 right three-quarter/front/left three-quarter/left profile. A left-to-right turn uses 10,9,8,0. Fish centers remain stable when trimmed frame dimensions change. Transparency uses one palette entry and a binary coverage threshold to keep sharp silhouettes on the LCD. Background uses 255 visible colors; each sprite has 15 visible colors.

Regenerate locally, without an image-generation service:

```sh
python3 firmware/generate_fish_assets.py
```

This converts the saved sources using Pillow. It writes `firmware/main/box0_fish_assets.h`, individual PNGs and previews. The generated header contains LVGL descriptors and palette bytes; no runtime PNG decoder is needed. LVGL's existing `LV_BIN_DECODER_RAM_LOAD=0` decodes the indexed artwork by rows. Frames are generated at final pixel sizes because this configuration does not support their runtime transform path.

Four native LVGL bubbles (1–3 pixels) rise intermittently near the two sides, drift slightly sideways and fade near the top. They render behind the fish, use the existing 25 Hz timer, pause with the aquarium and require no bitmap assets.

The motion model lives in `firmware/main/box0_fish_motion.c`. It uses per-fish seeded waypoints, smoothstep approach speed, a first-order speed response, a 720 ms turn sequence and speed-dependent tail cadence. The UI advances it at 25 Hz only on the aquarium page; elapsed steps are capped at 100 ms after stalls. Feeding steers toward a sinking pellet and consumes it when a mouth reaches it; uneaten food disappears after eight visible seconds. NVS feeding persistence and reminder routing retain their existing responsibilities.

Verify the steering model:

```sh
cc -std=c11 -Ifirmware/main tools/test_fish_motion.c firmware/main/box0_fish_motion.c -lm -o /tmp/box0-fish-test
/tmp/box0-fish-test
```

## Image generation

Created with the built-in imagegen tool, using the approved concept as reference. The generation prompts are recorded in [PROMPTS.md](PROMPTS.md). The source atlas contains genuine alternate camera angles for turns. Opposite swim directions are losslessly mirrored during conversion.
