/* Smooth waypoint steering. Host check:
 * cc -std=c11 -Ifirmware/main tools/test_fish_motion.c firmware/main/box0_fish_motion.c -lm -o /tmp/box0-fish-test
 * /tmp/box0-fish-test
 */
#include "box0_fish_motion.h"
#include <assert.h>
#include <math.h>

/* Pick a bounded waypoint using per-fish xorshift state, without global RNG contention. */
static void choose_waypoint(box0_fish_motion_t *fish)
{
    uint32_t r = fish->random_state;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    fish->random_state = r;
    fish->target_x = 18 + fish->half_width + (r % 1000) / 999.0f * (204 - 2 * fish->half_width);
    fish->target_y = 62 + ((r >> 12) % 86);
}

/* Start species at separated depths, facing different ways and using distinct cruise speeds. */
void box0_fish_motion_init(box0_fish_motion_t *fish, unsigned species)
{
    assert(fish && species < 3);
    static const float widths[] = {32, 20, 12};
    *fish = (box0_fish_motion_t){
        .x = 76 + species * 39, .y = 112 - species * 20,
        .cruise_speed = 15 + species * 3, .half_width = widths[species],
        .direction = species == 1 ? -1 : 1,
        .random_state = 0x719a3fU + species * 0x12a73U,
    };
    choose_waypoint(fish);
}

/* Brake on approach, turn through frontal poses, then accelerate in the new direction. */
void box0_fish_motion_step(box0_fish_motion_t *fish, float dt, bool feeding,
                          float food_x, float food_y)
{
    assert(fish && dt > 0 && dt <= .1f);
    fish->time += dt;
    if (feeding) {
        fish->target_x = fmaxf(18 + fish->half_width,
                               fminf(222 - fish->half_width, food_x - fish->direction * fish->half_width * .65f));
        fish->target_y = fmaxf(62, fminf(147, food_y));
    } else if (fish->feeding) {
        choose_waypoint(fish);
    }
    fish->feeding = feeding;
    float dx = fish->target_x - fish->x;
    float dy = fish->target_y - fish->y;
    if (!feeding && fabsf(dx) < 5 && fabsf(dy) < 6 && !fish->turning) {
        choose_waypoint(fish);
        dx = fish->target_x - fish->x;
        dy = fish->target_y - fish->y;
    }
    // A dead band prevents rapid left/right flips while hovering near a food pellet.
    int wanted = dx > 7 ? 1 : (dx < -7 ? -1 : fish->direction);
    if (!fish->turning && wanted != fish->direction && fish->speed < 2) {
        fish->turning = true;
        fish->turn_clock = 0;
    }
    // Tail frequency rises with forward speed; idle fish still move their fins slowly.
    fish->swim_clock += dt * (3 + fish->speed * .21f);
    if (fish->swim_clock >= 4) fish->swim_clock = fmodf(fish->swim_clock, 4);
    if (fish->turning) {
        fish->turn_clock += dt;
        fish->speed += (0 - fish->speed) * dt / (.16f + dt);
        unsigned pose = (unsigned)(fish->turn_clock / .18f);
        if (pose > 3) pose = 3;
        static const uint8_t right_to_left[] = {8, 9, 10, 11};
        static const uint8_t left_to_right[] = {10, 9, 8, 0};
        fish->frame = fish->direction > 0 ? right_to_left[pose] : left_to_right[pose];
        if (fish->turn_clock >= .72f) {
            fish->direction = -fish->direction;
            fish->turning = false;
        }
        return;
    }
    // Smoothstep makes approach speed converge to zero; the low-pass response limits jerk.
    float approach = fminf(1, fabsf(dx) / 32);
    approach = approach * approach * (3 - 2 * approach);
    float desired = (wanted == fish->direction ? fish->cruise_speed * approach : 0);
    desired *= .82f + .18f * sinf(fish->time * 1.4f);
    if (feeding) desired *= 1.35f;
    fish->speed += (desired - fish->speed) * dt / (.42f + dt);
    fish->x += fish->direction * fish->speed * dt;
    fish->y += fmaxf(-7 * dt, fminf(7 * dt, dy * dt * .8f));
    fish->x = fmaxf(12 + fish->half_width, fminf(228 - fish->half_width, fish->x));
    fish->frame = (fish->direction > 0 ? 0 : 4) + (unsigned)fish->swim_clock;
}
