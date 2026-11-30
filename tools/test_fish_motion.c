/* Simulate bounds, real turning, smooth acceleration and food tracking without hardware.
 * Run: cc -std=c11 -Ifirmware/main tools/test_fish_motion.c firmware/main/box0_fish_motion.c -lm -o /tmp/box0-fish-test && /tmp/box0-fish-test
 */
#include "box0_fish_motion.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

/* Verify long-running diagonal routes, oblique glides, and a frontal turn toward food. */
int main(void)
{
    for (unsigned i = 0; i < 3; ++i) {
        box0_fish_motion_t fish;
        box0_fish_motion_init(&fish, i);
        unsigned turns = 0;
        bool climbing[2] = {false}, diving[2] = {false}, oblique[2] = {false};
        for (unsigned step = 0; step < 36000; ++step) {
            float previous = fish.speed;
            float previous_heading = fish.heading;
            bool was_turning = fish.turning;
            box0_fish_motion_step(&fish, .04f, false, 0, 0);
            assert(isfinite(fish.x) && isfinite(fish.y));
            assert(fish.x >= 12 + fish.half_width && fish.x <= 228 - fish.half_width);
            assert(fish.y >= 62 && fish.y <= 147);
            assert(fish.heading >= 0 && fish.heading <= 4 && fish.speed >= 0);
            assert(fabsf(fish.speed - previous) < 3);
            assert(fabsf(fish.heading - previous_heading) < .4f);
            turns += fish.turning && !was_turning;
            if (!fish.turning && fish.speed > 6) {
                unsigned side = fish.direction > 0;
                climbing[side] |= fish.vertical_speed < -6;
                diving[side] |= fish.vertical_speed > 6;
                oblique[side] |= fabsf(fish.heading - 2) < 1.1f;
            }
        }
        assert(turns > 50);
        for (unsigned side = 0; side < 2; ++side)
            assert(climbing[side] && diving[side] && oblique[side]);
        fish.x = 180; fish.direction = 1; fish.speed = 0; fish.turning = false;
        bool frontal = false;
        for (unsigned step = 0; step < 1500; ++step) {
            box0_fish_motion_step(&fish, .04f, true, 110, 85);
            frontal |= fish.turning && fabsf(fish.heading - 2) < .25f;
        }
        assert(frontal && fish.direction == -1);
        float mouth = fish.x + fish.direction * fish.half_width * .65f;
        assert(fabsf(mouth - 110) < 8 && fabsf(fish.y - 85) < 1);
    }
    puts("fish motion: 3 residents x 24 simulated minutes, climbs, dives, oblique glides, turns and feeding passed");
}
