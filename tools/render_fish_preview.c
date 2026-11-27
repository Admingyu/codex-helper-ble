/* Render the shared RGB565 scene with LVGL software rendering, without a device.
 * Build LVGL with LV_CONF_SKIP=1, LV_BIN_DECODER_RAM_LOAD=0 and LV_MEM_SIZE=65536.
 * Example after building /tmp/box0-lvgl-host/liblvgl.a:
 * cc -DLV_CONF_SKIP=1 -DLV_BIN_DECODER_RAM_LOAD=0 -DLV_MEM_SIZE=65536 -Ifirmware/managed_components/lvgl__lvgl -Ifirmware/main tools/render_fish_preview.c firmware/main/box0_aquarium.c firmware/main/box0_fish_motion.c /tmp/box0-lvgl-host/liblvgl.a -lm -o /tmp/box0-fish-render
 * /tmp/box0-fish-render /tmp/box0-fish.ppm
 */
#include "lvgl.h"
#include "box0_aquarium.h"
#include <string.h>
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

/* Verify that a mutable RGB565 source reaches LVGL flush output without stale cached frames. */
int main(int argc, char **argv)
{
    assert(argc == 2);
    lv_init();
    lv_display_t *display = lv_display_create(240, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x081018), 0);
    box0_aquarium_t scene;
    static uint16_t source[BOX0_AQUARIUM_PIXELS];
    box0_aquarium_init(&scene);
    lv_image_dsc_t descriptor = {
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                   .w = 240, .h = 184, .stride = 480},
        .data_size = sizeof(source), .data = (const uint8_t *)source,
    };
    lv_obj_t *image = lv_image_create(lv_screen_active());
    lv_image_set_src(image, &descriptor);
    lv_obj_set_pos(image, 0, 28);
    for (unsigned n = 0; n < 240; ++n) {
        box0_aquarium_render(&scene, source, .04f, 15);
        lv_obj_invalidate(image);
        lv_tick_inc(40);
        lv_refr_now(display);
        assert(memcmp(pixels + 28 * 240, source, sizeof(source)) == 0);
    }
    FILE *out = fopen(argv[1], "wb");
    assert(out);
    fprintf(out, "P6\n240 240\n255\n");
    for (unsigned i = 0; i < 240 * 240; ++i) {
        unsigned char rgb[] = {((pixels[i] >> 11) & 31) * 255 / 31,
                              ((pixels[i] >> 5) & 63) * 255 / 63, (pixels[i] & 31) * 255 / 31};
        fwrite(rgb, 1, 3, out);
    }
    fclose(out);
    puts("LVGL: 240 mutable RGB565 frames matched the scene pixel-for-pixel with 64 KiB LVGL heap");
    lv_deinit();
}
