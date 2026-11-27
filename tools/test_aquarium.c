/* Renderer regression tests, including the private anatomical rig seam.
 * Run: cc -O1 -g -fsanitize=address,undefined -Ifirmware/main tools/test_aquarium.c firmware/main/box0_fish_motion.c -lm -o /tmp/box0-aquarium-test && /tmp/box0-aquarium-test
 * Including the implementation exposes no firmware interface and lets the test inspect alpha
 * before lighting; otherwise legitimate moving illumination could look like head registration drift.
 */
#include "../firmware/main/box0_aquarium.c"
#include <stdio.h>
#include <stdlib.h>

/* Catch head deformation, a frozen tail, moving roots, non-deterministic redraw and buffer overrun. */
int main(void)
{
    for (unsigned value = 0; value <= 65535; ++value) assert(divide_255_u16(value) == value / 255);
    // The integer bilinear sampler relies on generator-owned binary palette coverage.
    const aquarium_texture_t *sources[] = {
        &aquarium_floor, &aquarium_plant_0, &aquarium_plant_1,
        &aquarium_fish_0_0, &aquarium_fish_0_1, &aquarium_fish_0_2,
        &aquarium_fish_1_0, &aquarium_fish_1_1, &aquarium_fish_1_2,
        &aquarium_fish_2_0, &aquarium_fish_2_1, &aquarium_fish_2_2,
    };
    for (unsigned source = 0; source < sizeof(sources) / sizeof(sources[0]); ++source) {
        if (source) assert(sources[source]->bits == 4);
        for (unsigned index = 0; index < (1U << sources[source]->bits); ++index)
            assert(sources[source]->data[index * 4 + 3] == 0 || sources[source]->data[index * 4 + 3] == 255);
    }
    for (unsigned species = 0; species < 3; ++species) {
        for (unsigned view = 0; view < 3; ++view) {
            const aquarium_texture_t *texture = aquarium_fish_views[species][view];
            fish_column_t fixed = fish_column(texture, view, 0, 0, 2, false);
            bool tail_moves = false;
            for (unsigned frame = 0; frame < 100; ++frame) {
                float phase = frame * .11f;
                fish_column_t head = fish_column(texture, view, 0, phase, 2, false);
                assert(head.x == fixed.x && head.body_y == 0 && head.fin == 0);
                fish_column_t tail = fish_column(texture, view, -texture->width * .65f, phase, 2, false);
                tail_moves |= fabsf(tail.body_y) > .3f;
            }
            if (view != 2) assert(tail_moves);
        }
    }
    box0_aquarium_t scene;
    box0_aquarium_init(&scene);
    uint16_t *pixels = malloc(BOX0_AQUARIUM_PIXELS * sizeof(uint16_t));
    uint16_t *same = malloc(BOX0_AQUARIUM_PIXELS * sizeof(uint16_t));
    assert(pixels && same);
    box0_aquarium_render(&scene, pixels, 0, 15);
    box0_aquarium_render(&scene, same, 0, 15);
    assert(memcmp(pixels, same, BOX0_AQUARIUM_PIXELS * 2) == 0);
    // An isolated rooted plant must keep its last row fixed while its upper rows move.
    memset(pixels, 0, BOX0_AQUARIUM_PIXELS * 2);
    memset(same, 0, BOX0_AQUARIUM_PIXELS * 2);
    scene.time = 0;
    draw_plant(&scene, pixels, 0, 30, 40, 1, .2f);
    scene.time = 2;
    draw_plant(&scene, same, 0, 30, 40, 1, .2f);
    unsigned root = (40 + aquarium_plant_0.height - 1) * WIDTH;
    assert(memcmp(pixels + root, same + root, WIDTH * 2) == 0);
    assert(memcmp(pixels, same, BOX0_AQUARIUM_PIXELS * 2) != 0);
    for (unsigned frame = 0; frame < 600; ++frame) {
        if (frame == 250) box0_aquarium_feed(&scene);
        box0_aquarium_render(&scene, pixels, .04f, 15);
        for (unsigned i = 0; i < 3; ++i) {
            assert(isfinite(scene.fish[i].x) && isfinite(scene.fish[i].y));
            assert(scene.fish[i].x >= 12 + scene.fish[i].half_width);
            assert(scene.fish[i].x <= 228 - scene.fish[i].half_width);
        }
    }
    assert(scene.food_seconds == 0);
    free(pixels); free(same);
    puts("aquarium: fixed head, live tail, anchored plant roots, deterministic redraw and 600 ASan/UBSan frames passed");
}
