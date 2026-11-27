/* Stream the exact firmware renderer as RGB565 frames.
 * Run through python3 tools/preview_aquarium.py; output is binary on stdout.
 */
#define _POSIX_C_SOURCE 200809L
#include "box0_aquarium.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>

/* Render 24 seconds including a feeding event; report CPU-only host timings separately. */
int main(void)
{
    box0_aquarium_t scene;
    static uint16_t pixels[BOX0_AQUARIUM_PIXELS];
    box0_aquarium_init(&scene);
    double seconds = 0, peak = 0;
    for (unsigned frame = 0; frame < 600; ++frame) {
        if (frame == 250) box0_aquarium_feed(&scene);
        struct timespec before, after;
        clock_gettime(CLOCK_MONOTONIC, &before);
        box0_aquarium_render(&scene, pixels, .04f, 15);
        clock_gettime(CLOCK_MONOTONIC, &after);
        double elapsed = after.tv_sec - before.tv_sec + (after.tv_nsec - before.tv_nsec) / 1e9;
        seconds += elapsed;
        if (elapsed > peak) peak = elapsed;
        assert(fwrite(pixels, sizeof(pixels), 1, stdout) == 1);
    }
    fprintf(stderr, "600 firmware-renderer frames: host CPU mean %.3f ms, peak %.3f ms; NOT ESP32 timing\n",
            seconds * 1000 / 600, peak * 1000);
}
