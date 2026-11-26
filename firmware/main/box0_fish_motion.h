/* Deterministic aquarium steering, independent of LVGL for host verification. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* One resident's center, waypoint, eased speed and animation clocks, in pixels/seconds. */
typedef struct {
    float x, y, target_x, target_y;
    float speed, swim_clock, turn_clock, time;
    float cruise_speed, half_width;
    uint32_t random_state;
    int direction;
    uint8_t frame;
    bool turning;
    bool feeding;
} box0_fish_motion_t;

/* Seed a repeatable resident trajectory and geometry; species is in 0..2. */
void box0_fish_motion_init(box0_fish_motion_t *fish, unsigned species);

/* Advance by dt seconds (0 < dt <= .1); feeding attracts fish to food_x/food_y. */
void box0_fish_motion_step(box0_fish_motion_t *fish, float dt, bool feeding,
                          float food_x, float food_y);
