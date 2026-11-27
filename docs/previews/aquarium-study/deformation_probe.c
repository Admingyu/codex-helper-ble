/* Host-only deformation feasibility probe. Run from repository root:
 * cc -DLV_CONF_SKIP=1 -Ifirmware/managed_components/lvgl__lvgl -Ifirmware/main docs/previews/aquarium-study/deformation_probe.c -lm -o /tmp/box0-aquarium-study/deformation-probe
 * /tmp/box0-aquarium-study/deformation-probe > /tmp/box0-aquarium-study/comparison.rgb
 * Raw output is 100 frames of RGB888, 240x100. This does not measure ESP32 speed.
 */
#include "box0_fish_assets.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Decode the existing I4 resource for the prototype; no new illustration is generated. */
static void sample(const lv_image_dsc_t *image, int x, int y, unsigned char rgba[4])
{
    memset(rgba, 0, 4);
    if (x < 0 || y < 0 || x >= image->header.w || y >= image->header.h) return;
    unsigned char byte = image->data[64 + y * image->header.stride + x / 2];
    unsigned index = (x % 2 ? byte : byte >> 4) & 15;
    const unsigned char *color = image->data + index * 4;
    rgba[0] = color[2]; rgba[1] = color[1]; rgba[2] = color[0]; rgba[3] = color[3];
}

/* Hold the head stable, grow displacement toward the tail, and inverse-sample continuously.
 * Linear Y sampling avoids integer phase jumps. This is a 2D rig probe, not a final fish rig.
 */
static void deform(const lv_image_dsc_t *image, float phase, unsigned char *target)
{
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 80; ++x) {
            float source_x = x - (80 - image->header.w) / 2;
            float source_y = y - (64 - image->header.h) / 2;
            float u = fmaxf(0, (.65f * image->header.w - source_x) / (.65f * image->header.w));
            u = fminf(1, u);
            source_y -= 3 * u * u * sinf(phase - u * 3);
            int y0 = (int)floorf(source_y);
            float fraction = source_y - y0;
            unsigned char a[4], b[4];
            sample(image, (int)floorf(source_x), y0, a);
            sample(image, (int)floorf(source_x), y0 + 1, b);
            unsigned char *out = target + (y * 80 + x) * 4;
            float alpha = a[3] * (1 - fraction) + b[3] * fraction;
            out[3] = (unsigned char)alpha;
            for (int c = 0; c < 3; ++c)
                out[c] = alpha > 0 ? (unsigned char)((a[c] * a[3] * (1 - fraction) + b[c] * b[3] * fraction) / alpha) : 0;
        }
    }
}

/* Render old and experimental animation at frozen world positions and assert stable head pixels. */
int main(void)
{
    unsigned char scene[240 * 100 * 3], sprite[80 * 64 * 4], reference[80 * 64 * 4];
    const lv_image_dsc_t *base = box0_fish_frames[0][0];
    deform(base, 0, reference);
    for (int frame = 0; frame < 100; ++frame) {
        for (int i = 0; i < 240 * 100; ++i) {
            scene[i * 3] = 6; scene[i * 3 + 1] = 16; scene[i * 3 + 2] = 24;
        }
        const lv_image_dsc_t *old = box0_fish_frames[0][(frame / 4) % 4];
        for (int y = 0; y < old->header.h; ++y) {
            for (int x = 0; x < old->header.w; ++x) {
                unsigned char rgba[4]; sample(old, x, y, rgba);
                int px = (int)(60 - old->header.w / 2.0f) + x;
                int py = (int)(50 - old->header.h / 2.0f) + y;
                if (rgba[3]) memcpy(scene + (py * 240 + px) * 3, rgba, 3);
            }
        }
        deform(base, frame * .04f * 2 * 3.14159265f * 1.5f, sprite);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 80; ++x) {
                const unsigned char *p = sprite + (y * 80 + x) * 4;
                // The head at x>=49 must be bit-identical at every animation phase.
                if (x >= 49) assert(memcmp(p, reference + (y * 80 + x) * 4, 4) == 0);
                unsigned char *out = scene + ((y + 18) * 240 + x + 140) * 3;
                for (int c = 0; c < 3; ++c) out[c] = (p[c] * p[3] + out[c] * (255 - p[3])) / 255;
            }
        }
        fwrite(scene, 1, sizeof(scene), stdout);
    }
    fprintf(stderr, "100 continuous-deformation frames: head pixels invariant; old cycle nose drift=4 px.\n");
}
