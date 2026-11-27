# Layered aquarium renderer

The screen represents the front glass; the back and side seams remain visible and the water surface is off-screen. The current renderer uses separate diffuse floor, plant and fish textures. Moving light is computed by C at runtime rather than being a prerecorded background animation.

## Current resources

- `diffuse-background-source.png`: ImageGen base scene without plants, fish, shafts or baked caustics.
- `plants-source.png`: ImageGen RGBA sheet with two independently rooted plants.
- `aquarium_floor.png`: packed I8 diffuse floor and glass.
- `aquarium_plant_0.png`, `aquarium_plant_1.png`: packed I4 transparent plants.
- `aquarium_fish_{species}_{view}.png`: nine retained anatomical views, profile/oblique/frontal.
- `firmware/main/box0_aquarium_assets.h`: generated indexed texture data, 56,278 bytes in total.

Original `approved-concept.png`, `background-source.png`, `fish-atlas-source.png` and `fish-{species}-{frame}.png` remain as art provenance. Their baked background / 36-frame playback is no longer used by the firmware. The fish view textures are converted from those saved source frames; no new fish illustration is needed.

Regenerate the current layer pack with Pillow:

```sh
python3 firmware/generate_aquarium_layers.py
```

The earlier `generate_fish_assets.py` is the source-atlas conversion workflow. It must not be used as the current scene renderer.

## Animation and lighting

`firmware/main/box0_aquarium.c` is shared unchanged between the ESP32 build and the native preview. Its small interface initializes a scene, starts feeding and renders into a caller-owned RGB565 buffer. Steering remains in `box0_fish_motion.c`.

Fish sampling uses head/body/tail and fin weights over a shared texture, so anatomical regions deform independently without duplicated textures or gaps at cut boundaries. Head anchors do not follow changing tail bounds. Fractional world coordinates are preserved by premultiplied bilinear sampling. Oblique and frontal views blend during a continuous yaw projection; opposite directions use mirrored sampling. Tail cadence continues through turns and follows speed. The existing 0/6/15 resident unlock milestones and feeding persistence are retained.

Four plants are drawn from two source textures at two depths. Their roots are fixed, bending grows towards the tips, and local flutter has a different phase. Foreground plants occlude passing fish. Four sparse bubbles rise behind the residents.

Lighting uses a 31x24 interfering-wave field computed every frame. The renderer interpolates the signed field before extracting narrow bright ridges, then applies this caustic gain to floor, rocks, fish and plants. Clear water is excluded from surface caustics; a faint moving shaft approximates light scattering. This is a procedural 2D lighting approximation, not ray tracing or a simulation of cast shadows. Source fish textures retain their original material shading.

LVGL receives one mutable 240x184 RGB565 image below the existing status bar. Its frame buffer uses 88,320 bytes (86.25 KiB) allocated outside LVGL's internal heap. No runtime PNG decoding, TF-card access or PSRAM configuration is required by this revision. TF-card support is still not implemented. The UI logs renderer wall-time mean/peak, callback interval mean/peak and free heap every 60 visible frames. Renderer wall time includes task preemption and excludes subsequent LVGL composition/LCD transfer; callback intervals expose their scheduling cost. These are timing measurements, not optical FPS.

## Preview and verification

```sh
python3 tools/preview_aquarium.py
cc -O1 -g -fsanitize=address,undefined -Ifirmware/main tools/test_aquarium.c firmware/main/box0_fish_motion.c -lm -o /tmp/box0-aquarium-test
/tmp/box0-aquarium-test
```

The preview contains 24 seconds at 25 frames/second, all three residents and a feeding event at second ten. The 240x184 native pixels are enlarged using nearest-neighbor display scaling. The video and GIF are generated from the firmware C renderer, with no Python reimplementation of its motion or effects:

- `docs/previews/aquarium-v2.mp4`: full 600-frame preview, 720x552.
- `docs/previews/aquarium-v2.gif`: inline 480x368 preview.
- `docs/previews/aquarium-v2-{second}.png`: review stills.

`tools/test_aquarium.c` tests head registration across all nine views, active tail deformation, fixed roots, deterministic redraw, feeding expiry and 600 ASan/UBSan-rendered frames. `tools/render_fish_preview.c` validates that the mutable scene reaches LVGL flush pixel-for-pixel over 240 frames, using a 64 KiB LVGL heap. These are host correctness checks; device timing and memory are checked separately below.

The 2026-11-26 performance investigation reproduces the production renderer on the ESP32 and also measures the full LVGL/LCD/BLE workload. See the device performance workflow below and the latest results in `PROGRESS.md`.

The built-in imagegen source prompts are recorded in [PROMPTS.md](PROMPTS.md).

## Device performance regression

Use the ESP-IDF Python environment (pyserial/esptool required). Build from the repository root after sourcing the ESP-IDF environment:

```sh
# Isolated production renderer: five frames each with one and three fish.
idf.py -C firmware -DBOX0_AQUARIUM_BENCHMARK=ON build
# Flash only 0x10000 using the existing partition table; preserve NVS.
python -m esptool --chip esp32s3 --port /dev/cu.usbmodem21301 --baud 115200 write-flash --flash-mode keep --flash-freq keep --flash-size keep 0x10000 firmware/build/box0_ble_probe.bin
python tools/check_aquarium_performance.py --port /dev/cu.usbmodem21301 --budget-ms 40

# Full UI: automatically opens the aquarium with three fish; BLE/model updates continue.
idf.py -C firmware -DBOX0_AQUARIUM_BENCHMARK=UI build
# Flash the application again using the command above, then check three 60-frame windows.
python tools/check_aquarium_performance.py --port /dev/cu.usbmodem21301 --ui --budget-ms 40 --frame-budget-ms 50

# Always build and flash normal firmware after measurement; the CMake option is cached.
idf.py -C firmware -DBOX0_AQUARIUM_BENCHMARK=OFF build
```

The checker resets the device. The isolated image does not initialize BLE/LCD or write NVS; the UI image displays three fish without saving benchmark progress and temporarily suppresses reminder-driven page switching. Neither benchmark should be left installed for normal use.

The original debug build at 160 MHz took about 356 ms (one fish) / 408 ms (three fish) per render, before screen refresh. Pixel sampling, blending and lighting now use fixed-point arithmetic; continuous motion stays floating point. Opaque row spans, cached palette conversion and wave terms avoid work without reducing resolution or removing effects. CPU frequency is 240 MHz, which increases active power consumption; no runtime current measurement was made. DMA buffers hold 48 rows each rather than 24, trading 23,040 bytes for fewer LVGL partial refreshes.

Final full-UI three-fish gate (three windows of 60 frames): renderer mean 29.202 / 30.179 / 29.245 ms, peak 33.977 ms; callback interval mean 48.864 / 49.683 / 47.583 ms. Both the 40 ms rendering budget and 50 ms average callback budget passed. Startup interval peak was 89.996 ms; later windows peaked at 61.989 / 50.022 ms. Connected free heap was approximately 25 KiB. These numbers do not establish an optically measured display rate or eliminate all connection-related jitter. LVGL-specific compile flag experiments were removed after failing to improve performance.

The final isolated gate measured one fish at 25.861 ms mean / 26.104 ms peak and three fish at 28.487 / 28.547 ms. The normal `OFF` image was then flashed to the application partition; startup, 240 MHz, LVGL and authenticated BLE were observed for 18 seconds without a panic or heap-corruption report. Benchmark/debug modes are not active in the installed image.
