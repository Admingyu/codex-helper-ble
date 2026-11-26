/* Simulate bounds, real turning, smooth acceleration and food tracking without hardware.
 * Run: cc -std=c11 -Ifirmware/main tools/test_fish_motion.c firmware/main/box0_fish_motion.c -lm -o /tmp/box0-fish-test && /tmp/box0-fish-test
 */
#include "box0_fish_motion.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

/* Verify long-running trajectories and a forced reversal followed by pellet pursuit. */
int main(void)
{
    for (unsigned i = 0; i < 3; ++i) {
        box0_fish_motion_t fish;
        box0_fish_motion_init(&fish, i);
        unsigned turns = 0;
        for (unsigned step = 0; step < 36000; ++step) {
            float previous = fish.speed;
            box0_fish_motion_step(&fish, .04f, false, 0, 0);
            assert(isfinite(fish.x) && isfinite(fish.y));
            assert(fish.x >= 12 + fish.half_width && fish.x <= 228 - fish.half_width);
            assert(fish.y >= 62 && fish.y <= 147);
            assert(fish.frame < 12 && fish.speed >= 0);
            assert(fabsf(fish.speed - previous) < 3);
            turns += fish.frame >= 8;
        }
        assert(turns > 50);
        fish.x = 180; fish.direction = 1; fish.speed = 0; fish.turning = false;
        bool frontal = false;
        for (unsigned step = 0; step < 1500; ++step) {
            box0_fish_motion_step(&fish, .04f, true, 110, 85);
            frontal |= fish.frame == 9;
        }
        assert(frontal && fish.direction == -1);
        float mouth = fish.x + fish.direction * fish.half_width * .65f;
        assert(fabsf(mouth - 110) < 8 && fabsf(fish.y - 85) < 1);
    }
    puts("fish motion: 3 residents x 24 simulated minutes, turns and feeding passed");
}
