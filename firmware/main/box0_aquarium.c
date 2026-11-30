/* Layered CPU rendering: indexed source art, anchored texture deformation and live caustics.
 * Host preview: python3 tools/preview_aquarium.py
 * Firmware build: idf.py -C firmware build
 */
#include "box0_aquarium.h"
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#define WIDTH BOX0_AQUARIUM_WIDTH
#define HEIGHT BOX0_AQUARIUM_HEIGHT
#define PI 3.14159265358979323846f

/* One flash-resident indexed source; the palette precedes row-major packed texels. */
typedef struct {
    uint16_t width, height, stride;
    uint8_t bits;
    const uint8_t *data;
} aquarium_texture_t;

/* Filtered premultiplied color: RGB uses Q8 (0..255*256), alpha uses Q8 (0..256).
 * Pixel work stays integer; continuous motion and the coarse wave simulation remain float.
 */
typedef struct { int32_t r, g, b, a; } aquarium_color_t;

#include "box0_aquarium_assets.h"

/* Read one palette index without allocating or decoding an entire source image. */
static const uint8_t *texel(const aquarium_texture_t *texture, int x, int y)
{
    static const uint8_t transparent[4] = {0};
    if (x < 0 || y < 0 || x >= texture->width || y >= texture->height) return transparent;
    const uint8_t *indices = texture->data + (4U << texture->bits);
    unsigned index = indices[y * texture->stride + (texture->bits == 8 ? x : x / 2)];
    if (texture->bits == 4) index = (x % 2 ? index : index >> 4) & 15;
    return texture->data + index * 4;
}

/* Bilinear filtering of the generated I4 fish/plants preserves sub-pixel edges and color.
 * The I8 floor has its own direct path; this hot sampler never decodes other formats.
 */
static aquarium_color_t sample(const aquarium_texture_t *texture, float x, float y, bool mirror)
{
    if (mirror) x = texture->width - 1 - x;
    aquarium_color_t transparent = {0};
    // Outside this one-texel guard all four taps are transparent; avoid the sampler entirely.
    if (x <= -1 || y <= -1 || x >= texture->width || y >= texture->height) return transparent;
    // Texture coordinates are finite and small. Cast + negative correction is exact floor here,
    // avoiding libm floorf calls for every bilinear sample on the ESP32-S3.
    int ix = (int)x, iy = (int)y;
    if (x < ix) --ix;
    if (y < iy) --iy;
    unsigned fx = (unsigned)((x - ix) * 256), fy = (unsigned)((y - iy) * 256);
    aquarium_color_t out = {0};
    for (int v = 0; v < 2; ++v) {
        unsigned sy = (unsigned)(iy + v);
        if (sy >= texture->height) continue;
        const uint8_t *row = texture->data + 64 + sy * texture->stride;
        for (int u = 0; u < 2; ++u) {
            unsigned sx = (unsigned)(ix + u);
            if (sx >= texture->width) continue;
            unsigned index = (row[sx >> 1] >> ((sx & 1) ? 0 : 4)) & 15;
            const uint8_t *p = texture->data + index * 4;
            if (!p[3]) continue;
            // All generated palettes have binary coverage. Q16 tap weights accumulate
            // before the final Q8 rounding, preserving smooth sub-pixel edges.
            unsigned weight = (u ? fx : 256 - fx) * (v ? fy : 256 - fy);
            out.r += p[2] * weight; out.g += p[1] * weight; out.b += p[0] * weight;
            out.a += weight;
        }
    }
    out.r = (out.r + 128) >> 8; out.g = (out.g + 128) >> 8;
    out.b = (out.b + 128) >> 8; out.a = (out.a + 128) >> 8;
    return out;
}

/* Interpolate a shared low-resolution lighting field at a screen-space surface location. */
static inline __attribute__((always_inline)) unsigned illumination(const box0_aquarium_t *scene, int x, int y)
{
    unsigned gx = (unsigned)x >> 3, gy = (unsigned)y >> 3;
    unsigned fx = (unsigned)x & 7, fy = (unsigned)y & 7;
    int top = scene->light[gy][gx] * (8 - (int)fx) + scene->light[gy][gx + 1] * (int)fx;
    int bottom = scene->light[gy + 1][gx] * (8 - (int)fx) + scene->light[gy + 1][gx + 1] * (int)fx;
    int wave = (top * (8 - (int)fy) + bottom * (int)fy) / 64;
    // Same 40%-wider ridge as the float shader, now Q12: slope=5, ambient=.76, peak gain=1.86.
    int ridge = 4096 - (wave < 0 ? -wave : wave) * 5;
    if (ridge < 0) ridge = 0;
    return 3113 + (((ridge * ridge) >> 12) * 4506 >> 12);
}

/* Exact division by 255 for 16-bit numerators. All RGB normalization inputs are bounded
 * below 32768; shift/add avoids a hardware integer divide for every channel and pixel.
 */
static inline __attribute__((always_inline)) unsigned divide_255_u16(unsigned value)
{
    ++value;
    return (value + (value >> 8)) >> 8;
}

/* Blend Q8 premultiplied color with Q12 lighting into RGB565, with finite integer saturation. */
static inline __attribute__((always_inline)) void blend(uint16_t *destination, aquarium_color_t color, unsigned light)
{
    if (color.a <= 0) return;
    unsigned inverse = 256 - color.a;
    unsigned red = (color.r * light + 2048) >> 12;
    unsigned green = (color.g * light + 2048) >> 12;
    unsigned blue = (color.b * light + 2048) >> 12;
    red *= 31; green *= 63; blue *= 31;
    // Most interior texels are opaque: no destination read/expand/multiply is required there.
    if (inverse) {
        uint16_t old = *destination;
        red += ((old >> 11) & 31) * inverse * 255;
        green += ((old >> 5) & 63) * inverse * 255;
        blue += (old & 31) * inverse * 255;
    }
    red = divide_255_u16(red >> 8);
    green = divide_255_u16(green >> 8);
    blue = divide_255_u16(blue >> 8);
    if (red > 31) red = 31;
    if (green > 63) green = 63;
    if (blue > 31) blue = 31;
    *destination = (uint16_t)((red << 11) | (green << 5) | blue);
}

/* Root-anchored bending plus small leaf flutter; all components vanish at the root row. */
static void draw_plant(const box0_aquarium_t *scene, uint16_t *pixels, unsigned plant,
                        float origin_x, float origin_y, float scale, float offset)
{
    const aquarium_texture_t *texture = aquarium_plants[plant];
    int height = (int)ceilf(texture->height * scale);
    float phase = scene->time * (2 * PI / 120);
    float inverse_scale = 1 / scale, inverse_height = 1.0f / (height - 1);
    for (int row = 0; row < height; ++row) {
        int y = (int)origin_y + row;
        if (y < 0 || y >= HEIGHT) continue;
        float tip = 1 - row * inverse_height;
        float bend = 3.0f * scale * tip * tip * sinf(phase * 19 + offset - tip * 1.7f);
        float flutter = .55f * scale * tip * sinf(phase * 37 + row * .19f + offset);
        float source_y = row * inverse_scale;
        unsigned row_a = (unsigned)source_y;
        if (row_a >= texture->height) continue;
        unsigned row_b = row_a + 1 < texture->height ? row_a + 1 : row_a;
        unsigned left = scene->plant_bounds[plant][row_a][0];
        unsigned right = scene->plant_bounds[plant][row_a][1];
        if (scene->plant_bounds[plant][row_b][0] < left) left = scene->plant_bounds[plant][row_b][0];
        if (scene->plant_bounds[plant][row_b][1] > right) right = scene->plant_bounds[plant][row_b][1];
        if (left == 255) continue;
        // A one-source-texel guard retains all bilinear edge coverage after bending/scaling.
        int first_col = (int)floorf(((int)left - 1) * scale + bend + flutter) - 1;
        int last_col = (int)ceilf((right + 1) * scale + bend + flutter) + 1;
        for (int col = first_col; col <= last_col; ++col) {
            int x = (int)origin_x + col;
            if (x < 0 || x >= WIDTH) continue;
            aquarium_color_t color = sample(texture, (col - bend - flutter) * inverse_scale, source_y, false);
            if (color.a > 0)
                blend(pixels + y * WIDTH + x, color, (illumination(scene, x, y) * 4588) >> 12);
        }
    }
}

/* Precomputed per-column rig weights eliminate trigonometry from the inner pixel loop. */
typedef struct {
    float x, head_y, body_y, fin;
} fish_column_t;

/* Keep head texels anchored while tail/body displacement increases smoothly behind the gills. */
static fish_column_t fish_column(const aquarium_texture_t *texture, unsigned view,
                                 float dx, float phase, float amplitude, bool mirror)
{
    static const float head_x[] = {.76f, .69f, .50f};
    static const float head_y[] = {.55f, .61f, .65f};
    float x = (mirror ? -dx : dx) + head_x[view] * texture->width;
    float along = x / texture->width;
    float posterior = head_x[view] - .10f;
    float tail = view == 2 ? 0 : (posterior - along) / posterior;
    if (tail < 0) tail = 0;
    if (tail > 1) tail = 1;
    float fin = view == 2 ? (fabsf(along - .5f) - .2f) / .3f
                         : 1 - fabsf(along - (head_x[view] - .15f)) * 7;
    if (fin < 0) fin = 0;
    return (fish_column_t){
        .x = x + tail * tail * .65f * sinf(phase + .8f),
        .head_y = head_y[view] * texture->height,
        .body_y = amplitude * tail * tail * sinf(phase - tail * 3.1f),
        .fin = fin,
    };
}

/* Separate dorsal and pectoral flutter from the posterior body wave without hard texture seams. */
static inline __attribute__((always_inline)) aquarium_color_t fish_view(const aquarium_texture_t *texture, fish_column_t column,
                                  float dy, float pectoral, float dorsal)
{
    float y = dy + column.head_y;
    bool pectoral_region = y > texture->height * .64f;
    bool dorsal_region = y < texture->height * .32f;
    y -= column.body_y;
    if (pectoral_region) y -= column.fin * pectoral;
    if (dorsal_region) y -= column.fin * dorsal;
    return sample(texture, column.x, y, false);
}

/* Project the current heading and pitch around the head, then articulate the body and fins. */
static void draw_fish(const box0_aquarium_t *scene, uint16_t *pixels, unsigned species)
{
    const box0_fish_motion_t *fish = &scene->fish[species];
    bool mirror = fish->heading > 2;
    float view_position = mirror ? 4 - fish->heading : fish->heading;
    unsigned a = (unsigned)view_position, b = a < 2 ? a + 1 : a;
    float crossfade = view_position - a;
    float phase = fish->swim_clock * (PI / 2);
    float facing = cosf(fish->heading * (PI / 4));
    float profile_width = aquarium_fish_views[species][0]->width;
    float projected_width = profile_width * (.55f + .45f * fabsf(facing));
    float projected_height = aquarium_fish_views[species][a]->height * (1 - crossfade)
                           + aquarium_fish_views[species][b]->height * crossfade;
    float amplitude = (.55f + fish->speed * .10f) * (species ? .6f : 1);
    float head_offset = facing * profile_width * .24f;
    float head_x = fish->x + head_offset;
    float climb = .85f * fish->vertical_speed / (10 + fish->speed);
    float pitch = facing * fmaxf(-.38f, fminf(.38f, climb));
    float head_y = fish->y - 28 + pitch * head_offset;
    // The margin covers tail and fin excursions. Pitch shifts each column's bounds so
    // the inner loop visits only the tilted silhouette's span, even during steep dives.
    static const float anchor_x[] = {.76f, .69f, .50f};
    static const float anchor_y[] = {.55f, .61f, .65f};
    float ax = mirror && a != 2 ? 1 - anchor_x[a] : anchor_x[a];
    float bx = mirror && b != 2 ? 1 - anchor_x[b] : anchor_x[b];
    bool mix_views = crossfade > .001f;
    float left_anchor = mix_views ? fmaxf(ax, bx) : ax;
    float right_anchor = mix_views ? fminf(ax, bx) : ax;
    float top_anchor = mix_views ? fmaxf(anchor_y[a], anchor_y[b]) : anchor_y[a];
    float bottom_anchor = mix_views ? fminf(anchor_y[a], anchor_y[b]) : anchor_y[a];
    int x0 = (int)floorf(head_x - left_anchor * projected_width - 2);
    int x1 = (int)ceilf(head_x + (1 - right_anchor) * projected_width + 2);
    int y0 = (int)floorf(head_y - top_anchor * projected_height - 5);
    int y1 = (int)ceilf(head_y + (1 - bottom_anchor) * projected_height + 5);
    if (x0 < 0) x0 = 0;
    if (x1 >= WIDTH) x1 = WIDTH - 1;
    float pectoral = (.55f + fish->speed * .025f) * sinf(phase * 2);
    float dorsal = .45f * sinf(phase + 1.4f);
    float x_scale_a = aquarium_fish_views[species][a]->width / projected_width;
    float x_scale_b = aquarium_fish_views[species][b]->width / projected_width;
    float y_scale_a = aquarium_fish_views[species][a]->height / projected_height;
    float y_scale_b = aquarium_fish_views[species][b]->height / projected_height;
    for (int x = x0; x <= x1; ++x) {
        float dx = x - head_x;
        float shift = dx * pitch;
        int row_shift = (int)floorf(shift + .5f);
        int first_row = y0 + row_shift, last_row = y1 + row_shift;
        if (first_row < 0) first_row = 0;
        if (last_row >= HEIGHT) last_row = HEIGHT - 1;
        float column_head_y = head_y + shift;
        fish_column_t first = fish_column(aquarium_fish_views[species][a], a, dx * x_scale_a,
                                          phase, amplitude, mirror && a != 2);
        fish_column_t second = {0};
        if (mix_views)
            second = fish_column(aquarium_fish_views[species][b], b, dx * x_scale_b,
                                 phase, amplitude, mirror && b != 2);
        for (int y = first_row; y <= last_row; ++y) {
            float dy = y - column_head_y;
            aquarium_color_t color = fish_view(aquarium_fish_views[species][a], first, dy * y_scale_a, pectoral, dorsal);
            if (mix_views) {
                aquarium_color_t next = fish_view(aquarium_fish_views[species][b], second, dy * y_scale_b, pectoral, dorsal);
                color.r += (next.r - color.r) * crossfade;
                color.g += (next.g - color.g) * crossfade;
                color.b += (next.b - color.b) * crossfade;
                color.a += (next.a - color.a) * crossfade;
            }
            if (color.a > 0)
                blend(pixels + y * WIDTH + x, color, (illumination(scene, x, y) * 4424) >> 12);
        }
    }
}

/* Find the first Q12 beam intensity that increases a quantized channel. Water colors are
 * dark enough for at most one R/B and two G increments over the entire five-level shaft range.
 */
static uint16_t water_threshold(unsigned component, unsigned mask, unsigned coefficient, unsigned next)
{
    unsigned low = 0, high = 20481;
    while (low < high) {
        unsigned middle = (low + high) / 2;
        unsigned channel = component * 4096 + ((middle * coefficient) >> 12);
        if (divide_255_u16((channel * mask) >> 12) >= next) high = middle;
        else low = middle + 1;
    }
    return (uint16_t)low;
}

/* Initialize simulation; buffers and texture storage are not owned by the scene. */
void box0_aquarium_init(box0_aquarium_t *scene)
{
    assert(scene);
    memset(scene, 0, sizeof(*scene));
    for (unsigned i = 0; i < 3; ++i) box0_fish_motion_init(&scene->fish[i], i);
    static const float wave_frequency[3] = {.73f, .39f, .27f};
    for (unsigned wave = 0; wave < 3; ++wave) {
        for (unsigned x = 0; x < 31; ++x) {
            scene->wave_x[wave][x][0] = sinf(x * wave_frequency[wave]);
            scene->wave_x[wave][x][1] = cosf(x * wave_frequency[wave]);
        }
    }
    assert(aquarium_floor.bits == 8);
    for (unsigned i = 0; i < 256; ++i) {
        const uint8_t *p = aquarium_floor.data + i * 4;
        scene->floor_water[i] = p[2] + p[1] + p[0] < 70;
        scene->floor_base[i] = (uint16_t)(((p[2] * 31 / 255) << 11)
                              | ((p[1] * 63 / 255) << 5) | (p[0] * 31 / 255));
        if (scene->floor_water[i]) {
            scene->water_threshold[i][0] = water_threshold(p[2], 31, 2662, p[2] * 31 / 255 + 1);
            scene->water_threshold[i][1] = water_threshold(p[1], 63, 4096, p[1] * 63 / 255 + 1);
            scene->water_threshold[i][2] = water_threshold(p[1], 63, 4096, p[1] * 63 / 255 + 2);
            scene->water_threshold[i][3] = water_threshold(p[0], 31, 5325, p[0] * 31 / 255 + 1);
        }
    }
    for (unsigned plant = 0; plant < 2; ++plant) {
        const aquarium_texture_t *texture = aquarium_plants[plant];
        assert(texture->height <= 110);
        for (unsigned y = 0; y < texture->height; ++y) {
            unsigned left = 255, right = 0;
            for (unsigned x = 0; x < texture->width; ++x) {
                if (!texel(texture, x, y)[3]) continue;
                if (left == 255) left = x;
                right = x;
            }
            scene->plant_bounds[plant][y][0] = (uint8_t)left;
            scene->plant_bounds[plant][y][1] = (uint8_t)right;
        }
    }
}

/* Retain the existing eight visible seconds of feeding opportunity. */
void box0_aquarium_feed(box0_aquarium_t *scene)
{
    assert(scene);
    scene->food_seconds = 8;
}

/* Advance the scene, compute animated light, then composite depth-ordered layers. */
void box0_aquarium_render(box0_aquarium_t *scene, uint16_t *pixels, float dt, uint16_t feed_count)
{
    assert(scene && pixels && dt >= 0 && dt <= .1f);
    scene->time = fmodf(scene->time + dt, 120);
    scene->bubble_time = fmodf(scene->bubble_time + dt, 1008);
    float phase = scene->time * (2 * PI / 120);
    bool feeding = scene->food_seconds > 0;
    float food_y = 54 + fminf(46, (8 - scene->food_seconds) * 12);
    for (unsigned i = 0; i < 3; ++i) {
        if (feed_count < (i == 0 ? 0 : (i == 1 ? 6 : 15))) continue;
        if (dt > 0) box0_fish_motion_step(&scene->fish[i], dt, feeding, 120, food_y);
        const box0_fish_motion_t *fish = &scene->fish[i];
        float mouth = fish->x + fish->direction * fish->half_width * .65f;
        if (feeding && !fish->turning && fabsf(mouth - 120) < 9 && fabsf(fish->y - food_y) < 9) {
            feeding = false;
            scene->food_seconds = 0;
        }
    }
    scene->food_seconds = fmaxf(0, scene->food_seconds - dt);
    // Interfering waves form moving narrow ridges. This is procedural caustic lighting,
    // not ray tracing; the wave field is sampled before its narrow ridges are reconstructed.
    for (unsigned y = 0; y < 24; ++y) {
        // Angle addition separates fixed x from animated y/time: 144 trig calls instead of 2232.
        float a = y * .29f + phase * 7, b = -((float)y) * .65f + phase * 11;
        float c = y * .43f - phase * 5;
        float sa = sinf(a), ca = cosf(a), sb = sinf(b), cb = cosf(b), sc = sinf(c), cc = cosf(c);
        for (unsigned x = 0; x < 31; ++x) {
            float wave = scene->wave_x[0][x][0] * ca + scene->wave_x[0][x][1] * sa
                       + (scene->wave_x[1][x][0] * cb + scene->wave_x[1][x][1] * sb) * .65f
                       + (scene->wave_x[2][x][1] * cc - scene->wave_x[2][x][0] * sc) * .25f;
            scene->light[y][x] = (int16_t)(wave * 4096 + (wave < 0 ? -.5f : .5f));
        }
    }
    // Q12 1/(1+d*d), sampled every 1/16 beam-width; interpolation avoids per-water-pixel
    // software float division. Beyond eight widths the <0.08/255 contribution is sub-quantum.
    static const uint16_t shaft_profile[129] = {
        4096,4080,4033,3957,3855,3732,3591,3438,3277,3112,2945,2781,2621,2467,2320,2180,
        2048,1924,1808,1699,1598,1504,1417,1336,1260,1190,1125,1065,1008,956,907,862,
        819,780,743,708,676,645,617,590,565,541,519,498,478,460,442,425,
        410,395,380,367,354,342,331,320,309,299,290,281,272,264,256,248,
        241,234,227,221,215,209,203,198,193,188,183,178,174,170,165,161,
        158,154,150,147,143,140,137,134,131,128,125,123,120,118,115,113,
        111,108,106,104,102,100,98,97,95,93,91,90,88,86,85,83,
        82,81,79,78,76,75,74,73,72,70,69,68,67,66,65,64,
        63,
    };
    float shaft_offset = sinf(phase * 3) * 3;
    for (int y = 0; y < HEIGHT; ++y) {
        int shaft_x = (int)((84 + y * .19f + shaft_offset) * 256);
        unsigned inverse_width = (unsigned)(4096 / (2.5f + y * .07f));
        unsigned strength = y < 135 ? (unsigned)(5 * 4096 * (135 - y) / 135) : 0;
        for (int x = 0; x < WIDTH; ++x) {
            unsigned index = aquarium_floor.data[1024 + y * aquarium_floor.stride + x];
            bool water = y < 145 && scene->floor_water[index];
            unsigned shaft = 0;
            if (strength && water) {
                int delta = (x << 8) - shaft_x;
                unsigned distance = ((delta < 0 ? -delta : delta) * inverse_width) >> 12;
                unsigned bin = distance >> 4;
                if (bin < 128) {
                    unsigned fraction = distance & 15;
                    unsigned attenuation = (shaft_profile[bin] * (16 - fraction)
                                          + shaft_profile[bin + 1] * fraction) >> 4;
                    shaft = (strength * attenuation) >> 12;
                }
            }
            if (water) {
                unsigned color = scene->floor_base[index];
                if (shaft) {
                    const uint16_t *threshold = scene->water_threshold[index];
                    if (shaft >= threshold[0]) color += 1 << 11;
                    if (shaft >= threshold[1]) color += 1 << 5;
                    if (shaft >= threshold[2]) color += 1 << 5;
                    if (shaft >= threshold[3]) color += 1;
                }
                pixels[y * WIDTH + x] = (uint16_t)color;
                continue;
            }
            const uint8_t *p = aquarium_floor.data + index * 4;
            unsigned light = water ? 4096 : illumination(scene, x, y);
            unsigned r = p[2] * light + ((shaft * 2662) >> 12);
            unsigned g = p[1] * light + shaft;
            unsigned b = p[0] * light + ((shaft * 5325) >> 12);
            unsigned red = divide_255_u16((r * 31) >> 12);
            unsigned green = divide_255_u16((g * 63) >> 12);
            unsigned blue = divide_255_u16((b * 31) >> 12);
            if (red > 31) red = 31;
            if (green > 63) green = 63;
            if (blue > 31) blue = 31;
            pixels[y * WIDTH + x] = (uint16_t)((red << 11) | (green << 5) | blue);
        }
    }
    draw_plant(scene, pixels, 1, 157, 128, .47f, 2.1f);
    draw_plant(scene, pixels, 0, 43, 129, .45f, 4.3f);
    // Small bubbles are behind the residents, with staggered waiting intervals.
    for (unsigned i = 0; i < 4; ++i) {
        float age = fmodf(scene->bubble_time + i * 3.7f, 12 + i * 2);
        float flight = 9 + i * .5f;
        if (age >= flight) continue;
        int x = (int)((i % 2 ? 190 : 46) + (i / 2) * 7 + sinf(age * 1.8f + i) * 2);
        int y = (int)(168 - age / flight * 158);
        float fade = fminf(1, fminf(age / .5f, (flight - age) / 1.6f)) * .55f;
        aquarium_color_t color = {160 * fade * 256, 218 * fade * 256, 238 * fade * 256, fade * 256};
        blend(pixels + y * WIDTH + x, color, 4096);
        if (i == 1) blend(pixels + (y + 1) * WIDTH + x + 1, color, 2867);
    }
    // Small distant residents first; foreground plants can occlude any passing fish.
    for (int i = 2; i >= 0; --i)
        if (feed_count >= (i == 0 ? 0 : (i == 1 ? 6 : 15))) draw_fish(scene, pixels, (unsigned)i);
    draw_plant(scene, pixels, 0, -5, 66, 1, .2f);
    draw_plant(scene, pixels, 1, 187, 64, 1, 2.8f);
    if (scene->food_seconds > 0) {
        int y = (int)food_y - 28;
        pixels[y * WIDTH + 119] = 0xfd87;
        pixels[y * WIDTH + 120] = 0xff48;
        pixels[(y + 1) * WIDTH + 119] = 0xbbe4;
    }
}
