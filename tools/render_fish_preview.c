/* Render the packed I8/I4 assets with LVGL's software renderer, without a device.
 * Build LVGL with LV_CONF_SKIP=1, LV_BIN_DECODER_RAM_LOAD=0 and LV_MEM_SIZE=65536.
 * Example after building /tmp/box0-lvgl-host/liblvgl.a:
 * cc -DLV_CONF_SKIP=1 -DLV_BIN_DECODER_RAM_LOAD=0 -DLV_MEM_SIZE=65536 -Ifirmware/managed_components/lvgl__lvgl -Ifirmware/main tools/render_fish_preview.c /tmp/box0-lvgl-host/liblvgl.a -lm -o /tmp/box0-fish-render
 * /tmp/box0-fish-render /tmp/box0-fish.ppm
 */
#include "lvgl.h"
#include "box0_fish_assets.h"
#include <assert.h>
#include <stdio.h>

/* Keep the rendered framebuffer and a partial draw buffer outside LVGL's 64 KiB heap. */
static uint16_t pixels[240 * 240];
static uint16_t draw_buffer[240 * 24];

/* Copy flushed RGB565 rows to the host framebuffer exactly as an LCD would receive them. */
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *data)
{
    const uint16_t *source = (const uint16_t *)data;
    for (int y = area->y1; y <= area->y2; ++y)
        for (int x = area->x1; x <= area->x2; ++x)
            pixels[y * 240 + x] = *source++;
    lv_display_flush_ready(display);
}

/* Exercise every sprite pose and write a framebuffer capture using the final LCD pixel sizes. */
int main(int argc, char **argv)
{
    assert(argc == 2);
    lv_init();
    lv_display_t *display = lv_display_create(240, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x081018), 0);
    lv_obj_t *background = lv_image_create(lv_screen_active());
    lv_image_set_src(background, &box0_tank_backdrop);
    lv_obj_set_pos(background, 0, 28);
    lv_obj_t *fish[3];
    for (unsigned i = 0; i < 3; ++i) {
        fish[i] = lv_image_create(lv_screen_active());
        lv_image_set_pivot(fish[i], 0, 0);
        lv_image_set_antialias(fish[i], false);
        lv_obj_set_pos(fish[i], 42 + 35 * i, 84 + 24 * i);
    }
    for (unsigned n = 0; n < 240; ++n) {
        for (unsigned i = 0; i < 3; ++i) {
            lv_image_set_src(fish[i], box0_fish_frames[i][n % 12]);
        }
        lv_tick_inc(40);
        lv_refr_now(display);
    }
    // Count vivid fish pixels in open water; decoder failures would leave only dark background.
    unsigned vivid = 0;
    for (int y = 85; y < 110; ++y)
        for (int x = 42; x < 106; ++x)
            vivid += ((pixels[y * 240 + x] >> 11) & 31) > 20;
    FILE *out = fopen(argv[1], "wb");
    assert(out);
    fprintf(out, "P6\n240 240\n255\n");
    for (unsigned i = 0; i < 240 * 240; ++i) {
        unsigned char rgb[] = {((pixels[i] >> 11) & 31) * 255 / 31,
                              ((pixels[i] >> 5) & 63) * 255 / 63, (pixels[i] & 31) * 255 / 31};
        fwrite(rgb, 1, 3, out);
    }
    fclose(out);
    assert(vivid > 15);
    puts("LVGL: 240 frames, 36 sprite poses, indexed decoding passed with 64 KiB heap");
    lv_deinit();
}
