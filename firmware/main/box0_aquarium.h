/* Shared C aquarium renderer: used unchanged by LVGL firmware and host previews. */
#pragma once
#include <stdint.h>
#include "box0_fish_motion.h"

#define BOX0_AQUARIUM_WIDTH 240
#define BOX0_AQUARIUM_HEIGHT 184
#define BOX0_AQUARIUM_PIXELS (BOX0_AQUARIUM_WIDTH * BOX0_AQUARIUM_HEIGHT)

/* Scene simulation and coarse dynamic light field; frame storage belongs to the caller. */
typedef struct {
    box0_fish_motion_t fish[3];
    float time;
    float bubble_time;
    float food_seconds;
    int16_t light[24][31]; /* Signed Q12 wave samples; interpolate before extracting ridges. */
    uint16_t floor_base[256]; /* Preconverted palette for unlit clear-water texels. */
    uint16_t water_threshold[256][4]; /* Exact Q12 shaft thresholds for R/G/G/B increments. */
    uint8_t floor_water[256]; /* Palette classification avoids repeating RGB tests per frame. */
    float wave_x[3][31][2]; /* sin/cos of each fixed wave column, reused every frame. */
    uint8_t plant_bounds[2][110][2]; /* Inclusive opaque row spans; left=255 means empty. */
} box0_aquarium_t;

/* Initialize separated fish trajectories; no allocation or hardware access is performed. */
void box0_aquarium_init(box0_aquarium_t *scene);

/* Start one food pellet; persistence remains the responsibility of the existing button path. */
void box0_aquarium_feed(box0_aquarium_t *scene);

/* Advance dt seconds (0..0.1) and paint native RGB565 into a 240x184 caller-owned buffer.
 * feed_count controls the existing 0/6/15 resident unlock milestones. A zero dt redraws only.
 */
void box0_aquarium_render(box0_aquarium_t *scene, uint16_t *pixels, float dt, uint16_t feed_count);
