/* Smooth waypoint steering. Host check:
 * cc -std=c11 -Ifirmware/main tools/test_fish_motion.c firmware/main/box0_fish_motion.c -lm -o /tmp/box0-fish-test
 * /tmp/box0-fish-test
 */
#include "box0_fish_motion.h"
#include <assert.h>
#include <math.h>

/* Pick a route across the tank and alternate height bands for frequent climbs and dives. */
static void choose_waypoint(box0_fish_motion_t *fish)
{
    uint32_t r = fish->random_state;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    fish->random_state = r;
    float left = fish->x - (18 + fish->half_width);
    float right = (222 - fish->half_width) - fish->x;
    bool swim_right = left < 36 || (right >= 36 && (r & 1));
    float room = fminf(96, swim_right ? right : left);
    float distance = 36 + (room - 36) * ((r >> 1) & 255) / 255;
    fish->target_x = fish->x + (swim_right ? distance : -distance);
    fish->target_y = (fish->y < 103 ? 109 : 62) + ((r >> 12) % 37);
}

/* Start species at separated depths, facing different ways and using distinct cruise speeds. */
void box0_fish_motion_init(box0_fish_motion_t *fish, unsigned species)
{
    assert(fish && species < 3);
    static const float widths[] = {32, 20, 12};
    *fish = (box0_fish_motion_t){
        .x = 76 + species * 39, .y = 112 - species * 20,
        .cruise_speed = 15 + species * 3, .half_width = widths[species],
        .direction = species == 1 ? -1 : 1, .heading = species == 1 ? 4 : 0,
        .time = -(float)species * 1.5f, .swim_clock = species * .8f,
        .random_state = 0x719a3fU + species * 0x12a73U,
    };
    choose_waypoint(fish);
}

/* Follow a diagonal arc, ease into a frontal turn, and resume at the new heading. */
void box0_fish_motion_step(box0_fish_motion_t *fish, float dt, bool feeding,
                          float food_x, float food_y)
{
    assert(fish && dt > 0 && dt <= .1f);
    // Both cruise cycles repeat after 4π; wrapping retains sub-frame clock precision.
    const float cruise_period = 12.5663706f;
    fish->time += dt;
    if (fish->time >= cruise_period) fish->time -= cruise_period;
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
    float desired = 0, desired_y = 0;
    if (fish->turning) {
        fish->turn_clock += dt;
        if (fish->turn_clock >= .72f) {
            fish->direction = -fish->direction;
            fish->turning = false;
        }
    } else {
        // Ease the horizontal approach; use the remaining travel time to pace the climb or dive.
        float approach = fminf(1, fabsf(dx) / 32);
        approach = approach * approach * (3 - 2 * approach);
        if (wanted == fish->direction) {
            desired = fish->cruise_speed * approach * (.77f + .23f * sinf(fish->time));
            if (feeding) desired *= 1.35f;
        }
        float travel = fabsf(dx) / fmaxf(9, fish->speed);
        desired_y = fmaxf(-13, fminf(13, dy / (.9f + travel)));
    }
    fish->speed += (desired - fish->speed) * dt / (.42f + dt);
    fish->vertical_speed += (desired_y - fish->vertical_speed) * dt / (.38f + dt);
    if (!fish->turning) fish->x += fish->direction * fish->speed * dt;
    fish->y = fmaxf(62, fminf(147, fish->y + fish->vertical_speed * dt));
    fish->x = fmaxf(12 + fish->half_width, fminf(228 - fish->half_width, fish->x));

    // Alternate profile and three-quarter glides; a turn joins the current pose at both ends.
    float oblique = fmaxf(0, fminf(1, (sinf(fish->time * .5f) - .30f) * 2.4f));
    oblique = oblique * oblique * (3 - 2 * oblique);
    float turn = fish->turning ? fish->turn_clock / .72f : 0;
    turn = turn * turn * (3 - 2 * turn);
    float facing = oblique + (4 - 2 * oblique) * turn;
    fish->heading = fish->direction > 0 ? facing : 4 - facing;

    // Tail strokes slow during glides and pick up when accelerating or climbing.
    fish->swim_clock += dt * (1.5f + fish->speed * .21f + fabsf(fish->vertical_speed) * .09f);
    if (fish->swim_clock >= 4) fish->swim_clock -= 4;
}
