/* LVGL screens and motion for the BOX0 240×240 ST7789 display. */
#include "box0_ui.h"

#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include "box0_font.h"
#include "box0_fish_assets.h"
#include "box0_fish_motion.h"

#define UI_WIDTH 240
#define UI_HEIGHT 240
#define STATUS_BAR_HEIGHT 26
#define CAPTION_WIDTH 208
#define CAPTION_HEIGHT 16
#define CAPTION_PIXELS (CAPTION_WIDTH * CAPTION_HEIGHT)
#define MOTION_MS 220
#define PAGE_DOTS_Y 231
#define NORMAL_PAGE_COUNT 4
#define FISH_COUNT 3
#define BUBBLE_COUNT 4

/* Keep each animated label's resting position stable between model updates. */
typedef struct {
    lv_obj_t *object;
    int16_t resting_y;
    int16_t travel_y;
} label_motion_t;

/* Track the displayed value so numeric changes can count smoothly. */
typedef struct {
    lv_obj_t *label;
    label_motion_t *text_motion;
    int32_t current;
    char suffix;
    bool initialized;
} number_motion_t;

/* Hold one session-scoped monochrome caption and its RGB565 render buffer. */
typedef struct {
    lv_obj_t *images[2];
    size_t image_count;
    lv_image_dsc_t descriptor;
    uint16_t pixels[CAPTION_PIXELS];
    uint8_t last_message[426];
    uint16_t last_ink;
    bool has_message;
} caption_image_t;

/* Interpolate each page dot's width and color around a fixed center point. */
typedef struct {
    lv_obj_t *object;
    int16_t center_x;
    int16_t from_width;
    int16_t target_width;
    uint16_t current_color;
    uint16_t from_color;
    uint16_t target_color;
} indicator_motion_t;

/* Animate the mouth between neutral, waiting, and completed expressions. */
typedef struct {
    lv_obj_t *object;
    int16_t from_x;
    int16_t from_y;
    int16_t from_width;
    int16_t from_height;
    int16_t target_x;
    int16_t target_y;
    int16_t target_width;
    int16_t target_height;
} shape_motion_t;

/* Own all LVGL objects and model values used by the normal and pairing screens. */
typedef struct {
    lv_obj_t *screen[5];
    lv_obj_t *indicator[NORMAL_PAGE_COUNT][NORMAL_PAGE_COUNT];
    indicator_motion_t indicator_motion[NORMAL_PAGE_COUNT][NORMAL_PAGE_COUNT];
    lv_obj_t *topbar;
    lv_obj_t *link_label;
    lv_obj_t *bt_segments[3];
    lv_obj_t *battery_body;
    lv_obj_t *battery_fill;
    lv_obj_t *battery_nub;
    lv_obj_t *battery_percent;
    lv_obj_t *battery_bolt;
    lv_obj_t *status_value;
    lv_obj_t *status_hint;
    lv_obj_t *face_ring;
    lv_obj_t *face;
    lv_obj_t *left_eye;
    lv_obj_t *right_eye;
    lv_obj_t *mouth;
    lv_obj_t *usage_window;
    lv_obj_t *usage_title;
    lv_obj_t *usage_icon[3];
    lv_obj_t *usage_percent;
    lv_obj_t *usage_bar;
    lv_obj_t *token_label;
    lv_obj_t *token_value;
    lv_obj_t *source_label;
    lv_obj_t *source_value;
    lv_obj_t *reminder_title;
    lv_obj_t *reminder_header;
    lv_obj_t *reminder_icon_ring;
    lv_obj_t *reminder_icon_bar;
    lv_obj_t *reminder_icon_dot;
    lv_obj_t *reminder_body;
    lv_obj_t *reminder_read;
    lv_obj_t *reminder_card;
    lv_obj_t *pairing_passkey;
    lv_obj_t *fish[FISH_COUNT];
    lv_obj_t *fish_bubbles[BUBBLE_COUNT];
    lv_obj_t *fish_pellet;
    lv_obj_t *fish_feed_label;
    box0_fish_motion_t fish_motion[FISH_COUNT];
    uint8_t fish_last_frame[FISH_COUNT];
    uint32_t fish_last_tick;
    uint16_t fish_feed_count;
    float fish_feeding_seconds;
    float fish_bubble_clock;
    label_motion_t status_value_motion;
    label_motion_t status_hint_motion;
    label_motion_t window_motion;
    label_motion_t percent_motion;
    label_motion_t token_value_motion;
    label_motion_t source_label_motion;
    label_motion_t source_value_motion;
    label_motion_t reminder_title_motion;
    label_motion_t reminder_body_motion;
    label_motion_t reminder_read_motion;
    label_motion_t pairing_motion;
    shape_motion_t mouth_motion;
    number_motion_t quota_number;
    number_motion_t token_number;
    caption_image_t captions[2];
    lv_obj_t *feedback_banner;
    lv_obj_t *feedback_label;
    uint8_t page;
    uint8_t state;
    uint8_t link_phase;
    int battery_level;
    bool battery_charging;
    uint8_t last_quota;
    uint32_t last_tokens;
    uint32_t last_reminder_id;
    bool reminder_read_state;
    bool has_model;
    bool pairing_visible;
    uint8_t feedback_state;
} box0_ui_t;

static box0_ui_t ui;
static lv_font_t box0_lv_font;
static const uint16_t state_colors[8] = {
    0x7bef, 0x07d4, 0x05ff, 0xfd20, 0x07e0, 0xf800, 0x7bef, 0x8c1f
};
static const char *const state_titles[8] = {
    "离线", "空闲", "工作中", "需要输入", "本轮完成", "已中断", "未确认", "需要批准"
};
/* A short second line explains what the user can expect in the current state. */
static const char *const state_hints[8] = {
    "等待蓝牙连接", "等待新任务", "Codex 正在处理", "请在电脑上回答",
    "本轮任务已完成", "本轮任务已中断", "暂无有效状态", "请在电脑上批准"
};
static const char *const window_names[3] = {"", "主额度", "次额度"};
static const char *const link_titles[3] = {"未连接", "配对中", "已连接"};
static const uint16_t link_colors[3] = {0x7bef, 0xfd20, 0x07e0};

/* Convert a code point to the index of its generated 16×20 bitmap. */
static int glyph_index(uint32_t codepoint)
{
    for (size_t i = 0; i < sizeof(box0_glyphs) / sizeof(box0_glyphs[0]); ++i) {
        if (box0_glyphs[i].codepoint == codepoint) return (int)i;
    }
    return -1;
}

/* Expose the existing monochrome glyph bitmaps to LVGL's font renderer. */
static bool font_get_glyph(const lv_font_t *font, lv_font_glyph_dsc_t *dsc,
                           uint32_t codepoint, uint32_t next_codepoint)
{
    (void)font;
    (void)next_codepoint;
    int index = glyph_index(codepoint);
    if (index < 0) return false;
    dsc->gid.index = (uint32_t)index;
    dsc->adv_w = 16;
    dsc->box_w = 16;
    dsc->box_h = 20;
    dsc->ofs_x = 0;
    dsc->ofs_y = 0;
    dsc->stride = 2;
    dsc->format = LV_FONT_GLYPH_FORMAT_A1;
    dsc->req_raw_bitmap = 0;
    return true;
}

/* Expand one generated A1 glyph into LVGL's temporary A8 draw buffer. */
static const void *font_get_bitmap(lv_font_glyph_dsc_t *dsc, lv_draw_buf_t *draw_buf)
{
    const uint8_t *source = box0_glyphs[dsc->gid.index].rows;
    uint8_t *target = draw_buf->data;
    for (unsigned y = 0; y < 20; ++y) {
        uint16_t row = (uint16_t)((source[y * 2] << 8) | source[y * 2 + 1]);
        for (unsigned x = 0; x < 16; ++x)
            target[y * draw_buf->header.stride + x] = (row & (1U << (15 - x))) ? 0xff : 0;
    }
    return draw_buf;
}

/* Build the one-line glyph font used by all UI labels. */
static void init_font(void)
{
    box0_lv_font.get_glyph_dsc = font_get_glyph;
    box0_lv_font.get_glyph_bitmap = font_get_bitmap;
    box0_lv_font.line_height = 20;
    box0_lv_font.base_line = 0;
    box0_lv_font.subpx = LV_FONT_SUBPX_NONE;
    box0_lv_font.kerning = LV_FONT_KERNING_NONE;
    box0_lv_font.static_bitmap = 0;
}

/* Expand RGB565 values from the current palette into LVGL's color type. */
static lv_color_t ui_color(uint16_t value)
{
    uint8_t red = (uint8_t)(((value >> 11) & 0x1f) * 255 / 31);
    uint8_t green = (uint8_t)(((value >> 5) & 0x3f) * 255 / 63);
    uint8_t blue = (uint8_t)((value & 0x1f) * 255 / 31);
    return lv_color_make(red, green, blue);
}

/* Apply the screen's dark background and remove scroll behavior. */
static void style_screen(lv_obj_t *screen)
{
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, ui_color(0x0843), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(screen, 0, 0);
    lv_obj_set_scrollable(screen, false);
}

/* Create a centered label with the retained CJK bitmap font. */
static lv_obj_t *make_label(lv_obj_t *parent, const char *text, int x, int y,
                            int width, uint16_t ink)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_size(label, width, 22);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_style_text_color(label, ui_color(ink), 0);
    lv_obj_set_style_text_font(label, &box0_lv_font, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(label, 0, 0);
    lv_obj_set_style_text_opa(label, LV_OPA_COVER, 0);
    return label;
}

/* Animate a changed label with a short upward slide and fade. */
static void label_motion_exec(void *var, int32_t value)
{
    label_motion_t *motion = var;
    int32_t remaining = 100 - value;
    lv_obj_set_y(motion->object, motion->resting_y + motion->travel_y * remaining / 100);
    lv_obj_set_style_opa(motion->object, (lv_opa_t)(value * LV_OPA_COVER / 100), 0);
}

/* Update a label only when its content changes, avoiding repeated animations. */
static void set_label_animated(label_motion_t *motion, const char *text)
{
    if (!motion->object || strcmp(lv_label_get_text(motion->object), text) == 0) return;
    lv_label_set_text(motion->object, text);
    lv_anim_delete(motion, label_motion_exec);
    lv_obj_set_y(motion->object, motion->resting_y + motion->travel_y);
    lv_obj_set_style_opa(motion->object, LV_OPA_TRANSP, 0);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, motion);
    lv_anim_set_exec_cb(&animation, label_motion_exec);
    lv_anim_set_values(&animation, 0, 100);
    lv_anim_set_duration(&animation, MOTION_MS);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_start(&animation);
}

/* Animate a numeric label between two displayed values. */
static void number_motion_exec(void *var, int32_t value)
{
    number_motion_t *number = var;
    number->current = value;
    if (number->suffix) lv_label_set_text_fmt(number->label, "%ld%c", (long)value, number->suffix);
    else lv_label_set_text_fmt(number->label, "%ld%%", (long)value);
}

/* Count a changed quota or token value while keeping unknown values explicit. */
static void set_number_animated(number_motion_t *number, int32_t value, char suffix,
                               bool animate)
{
    if (!number->label) return;
    if (!animate || (number->initialized && number->suffix != suffix)) {
        if (animate && number->initialized && number->suffix != suffix && number->text_motion) {
            char text[16];
            if (suffix) snprintf(text, sizeof(text), "%ld%c", (long)value, suffix);
            else snprintf(text, sizeof(text), "%ld%%", (long)value);
            set_label_animated(number->text_motion, text);
        }
        number->suffix = suffix;
        number->current = value;
        number->initialized = true;
        if (suffix) lv_label_set_text_fmt(number->label, "%ld%c", (long)value, suffix);
        else lv_label_set_text_fmt(number->label, "%ld%%", (long)value);
        return;
    }
    if (!number->initialized) {
        number->suffix = suffix;
        number->current = 0;
        number->initialized = true;
    }
    if (number->current == value) return;
    lv_anim_delete(number, number_motion_exec);
    number->suffix = suffix;
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, number);
    lv_anim_set_exec_cb(&animation, number_motion_exec);
    lv_anim_set_values(&animation, number->current, value);
    lv_anim_set_duration(&animation, 360);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_start(&animation);
}

/* Create four compact dots that identify the current normal page. */
static void make_indicators(lv_obj_t *screen, lv_obj_t *indicators[NORMAL_PAGE_COUNT])
{
    for (unsigned i = 0; i < NORMAL_PAGE_COUNT; ++i) {
        indicators[i] = lv_obj_create(screen);
        lv_obj_remove_style_all(indicators[i]);
        lv_obj_set_size(indicators[i], 7, 5);
        lv_obj_set_pos(indicators[i], 90 + (int)i * 18, PAGE_DOTS_Y);
        lv_obj_set_style_radius(indicators[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(indicators[i], ui_color(0x6b4d), 0);
        lv_obj_set_style_bg_opa(indicators[i], LV_OPA_COVER, 0);
    }
}

/* Blend two RGB565 colors without relying on LVGL's color representation. */
static uint16_t blend_rgb565(uint16_t from, uint16_t to, int32_t progress)
{
    int32_t red = ((from >> 11) & 0x1f) + (((to >> 11) & 0x1f) - ((from >> 11) & 0x1f)) * progress / 100;
    int32_t green = ((from >> 5) & 0x3f) + (((to >> 5) & 0x3f) - ((from >> 5) & 0x3f)) * progress / 100;
    int32_t blue = (from & 0x1f) + ((to & 0x1f) - (from & 0x1f)) * progress / 100;
    return (uint16_t)((red << 11) | (green << 5) | blue);
}

/* Expand the selected page dot while its accent color fades into place. */
static void indicator_motion_exec(void *var, int32_t value)
{
    indicator_motion_t *motion = var;
    int32_t width = motion->from_width + (motion->target_width - motion->from_width) * value / 100;
    motion->current_color = blend_rgb565(motion->from_color, motion->target_color, value);
    lv_obj_set_width(motion->object, width);
    lv_obj_set_x(motion->object, motion->center_x - width / 2);
    lv_obj_set_style_bg_color(motion->object, ui_color(motion->current_color), 0);
}

/* Animate the page indicators together on a normal-page change. */
static void update_indicators(uint8_t page, bool animate)
{
    for (unsigned screen = 0; screen < NORMAL_PAGE_COUNT; ++screen) {
        for (unsigned i = 0; i < NORMAL_PAGE_COUNT; ++i) {
            indicator_motion_t *motion = &ui.indicator_motion[screen][i];
            motion->object = ui.indicator[screen][i];
            motion->center_x = (int16_t)(93 + 18 * (int)i);
            motion->target_width = (int16_t)(i == page ? 18 : 7);
            motion->target_color = i == page ? 0x05ff : 0x6b4d;
            lv_anim_delete(motion, indicator_motion_exec);
            if (!animate) {
                motion->from_width = motion->target_width;
                motion->current_color = motion->target_color;
                lv_obj_set_width(motion->object, motion->target_width);
                lv_obj_set_x(motion->object, motion->center_x - motion->target_width / 2);
                lv_obj_set_style_bg_color(motion->object, ui_color(motion->target_color), 0);
                continue;
            }
            motion->from_width = (int16_t)lv_obj_get_width(motion->object);
            motion->from_color = motion->current_color;
            lv_anim_t animation;
            lv_anim_init(&animation);
            lv_anim_set_var(&animation, motion);
            lv_anim_set_exec_cb(&animation, indicator_motion_exec);
            lv_anim_set_values(&animation, 0, 100);
            lv_anim_set_duration(&animation, 180);
            lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
            lv_anim_start(&animation);
        }
    }
}

/* Attach one caption bitmap to its image widget and animate content changes. */
static void caption_fade_exec(void *var, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)value, 0);
}

/* Slide the feedback banner into view and fade it in over the current page. */
static void feedback_y_exec(void *var, int32_t value)
{
    lv_obj_set_y((lv_obj_t *)var, value);
}

/* Fade the feedback banner without changing the content underneath it. */
static void feedback_opa_exec(void *var, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)value, 0);
}

/* Attach one caption bitmap to its image widgets and animate content changes. */
static void update_caption(caption_image_t *bitmap, const uint8_t message[426],
                           bool visible, uint16_t ink, uint16_t background)
{
    if (!visible) {
        for (size_t i = 0; i < bitmap->image_count; ++i) {
            lv_anim_delete(bitmap->images[i], caption_fade_exec);
            lv_obj_set_hidden(bitmap->images[i], true);
        }
        bitmap->has_message = false;
        return;
    }
    bool changed = !bitmap->has_message || memcmp(bitmap->last_message, message, 426) != 0
                   || bitmap->last_ink != ink;
    if (!changed) return;
    for (int y = 0; y < CAPTION_HEIGHT; ++y) {
        for (int x = 0; x < CAPTION_WIDTH; ++x) {
            bool set = (message[10 + y * 26 + x / 8] & (0x80U >> (x % 8))) != 0;
            bitmap->pixels[y * CAPTION_WIDTH + x] = set ? ink : background;
        }
    }
    memcpy(bitmap->last_message, message, 426);
    bitmap->last_ink = ink;
    bitmap->has_message = true;
    bitmap->descriptor.header.magic = LV_IMAGE_HEADER_MAGIC;
    bitmap->descriptor.header.cf = LV_COLOR_FORMAT_RGB565;
    bitmap->descriptor.header.w = CAPTION_WIDTH;
    bitmap->descriptor.header.h = CAPTION_HEIGHT;
    bitmap->descriptor.header.stride = CAPTION_WIDTH * sizeof(uint16_t);
    bitmap->descriptor.data_size = sizeof(bitmap->pixels);
    bitmap->descriptor.data = (const uint8_t *)bitmap->pixels;
    for (size_t i = 0; i < bitmap->image_count; ++i) {
        lv_obj_t *image = bitmap->images[i];
        lv_image_set_src(image, &bitmap->descriptor);
        lv_obj_set_hidden(image, false);
        lv_obj_set_style_opa(image, LV_OPA_TRANSP, 0);
        lv_anim_delete(image, caption_fade_exec);
        lv_anim_t animation;
        lv_anim_init(&animation);
        lv_anim_set_var(&animation, image);
        lv_anim_set_exec_cb(&animation, caption_fade_exec);
        lv_anim_set_values(&animation, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_duration(&animation, 260);
        lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
        lv_anim_start(&animation);
    }
}

/* Create a rounded card with the BOX0 dark HUD palette. */
static lv_obj_t *make_card(lv_obj_t *parent, int x, int y, int width, int height,
                           uint16_t border)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, width, height);
    lv_obj_set_style_bg_color(card, ui_color(0x10a5), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, ui_color(border), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 8, 0);
    lv_obj_set_scrollable(card, false);
    return card;
}

/* Bluetooth rune and charging bolt are polylines; the arrays must stay alive. */
static const lv_point_precise_t bt_stem_points[] = {{8, 2}, {8, 18}};
static const lv_point_precise_t bt_upper_points[] = {{8, 2}, {14, 7}, {2, 14}};
static const lv_point_precise_t bt_lower_points[] = {{2, 7}, {14, 14}, {8, 18}};
static const lv_point_precise_t bolt_points[] = {{7, 0}, {2, 6}, {5, 6}, {3, 12}};

/* Create a polyline icon with the shared two-pixel HUD stroke. */
static lv_obj_t *make_line(lv_obj_t *parent, const lv_point_precise_t *points,
                           uint32_t count, uint16_t ink, int width, int height)
{
    lv_obj_t *line = lv_line_create(parent);
    lv_obj_remove_style_all(line);
    lv_line_set_points(line, points, count);
    lv_obj_set_size(line, width, height);
    lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_set_style_line_color(line, ui_color(ink), 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    return line;
}

/* Small filled rectangle used for badges, battery cells, and the price bars. */
static lv_obj_t *make_rect(lv_obj_t *parent, int x, int y, int width, int height,
                           uint16_t ink, int radius)
{
    lv_obj_t *rect = lv_obj_create(parent);
    lv_obj_remove_style_all(rect);
    lv_obj_set_pos(rect, x, y);
    lv_obj_set_size(rect, width, height);
    lv_obj_set_style_radius(rect, radius, 0);
    lv_obj_set_style_bg_color(rect, ui_color(ink), 0);
    lv_obj_set_style_bg_opa(rect, LV_OPA_COVER, 0);
    return rect;
}

/* The status bar lives on the top layer so it stays visible on every page. */
static void create_status_bar(void)
{
    ui.topbar = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(ui.topbar);
    lv_obj_set_pos(ui.topbar, 0, 0);
    lv_obj_set_size(ui.topbar, UI_WIDTH, STATUS_BAR_HEIGHT);
    lv_obj_set_style_bg_color(ui.topbar, ui_color(0x0865), 0);
    lv_obj_set_style_bg_opa(ui.topbar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui.topbar, ui_color(0x2965), 0);
    lv_obj_set_style_border_width(ui.topbar, 1, 0);
    lv_obj_set_style_border_side(ui.topbar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_scrollable(ui.topbar, false);

    ui.bt_segments[0] = make_line(ui.topbar, bt_stem_points, 2, link_colors[0], 16, 20);
    ui.bt_segments[1] = make_line(ui.topbar, bt_upper_points, 3, link_colors[0], 16, 20);
    ui.bt_segments[2] = make_line(ui.topbar, bt_lower_points, 3, link_colors[0], 16, 20);
    for (unsigned i = 0; i < 3; ++i) lv_obj_set_pos(ui.bt_segments[i], 6, 3);
    ui.link_label = make_label(ui.topbar, link_titles[0], 26, 2, 82, link_colors[0]);
    lv_obj_set_style_text_align(ui.link_label, LV_TEXT_ALIGN_LEFT, 0);

    ui.battery_percent = make_label(ui.topbar, "--", 128, 2, 72, 0x7bef);
    lv_obj_set_style_text_align(ui.battery_percent, LV_TEXT_ALIGN_RIGHT, 0);
    ui.battery_body = lv_obj_create(ui.topbar);
    lv_obj_remove_style_all(ui.battery_body);
    lv_obj_set_pos(ui.battery_body, 204, 7);
    lv_obj_set_size(ui.battery_body, 25, 12);
    lv_obj_set_style_border_color(ui.battery_body, ui_color(0x7bef), 0);
    lv_obj_set_style_border_width(ui.battery_body, 2, 0);
    lv_obj_set_style_radius(ui.battery_body, 2, 0);
    ui.battery_fill = make_rect(ui.battery_body, 2, 2, 0, 8, 0x7bef, 1);
    ui.battery_nub = make_rect(ui.topbar, 230, 10, 3, 6, 0x7bef, 1);
    ui.battery_bolt = make_line(ui.topbar, bolt_points, 4, 0xffe0, 14, 14);
    lv_obj_set_pos(ui.battery_bolt, 212, 7);
    lv_obj_set_hidden(ui.battery_bolt, true);
}

/* Create a subtle animated halo around the status avatar. */
static void halo_size_exec(void *var, int32_t value)
{
    lv_obj_t *halo = var;
    lv_obj_set_size(halo, value, value);
    lv_obj_set_pos(halo, (UI_WIDTH - value) / 2, 96 - value / 2);
}

/* Apply one frame of the avatar's eye-height transition. */
static void eye_height_exec(void *var, int32_t value)
{
    lv_obj_set_height((lv_obj_t *)var, value);
}

/* Animate avatar eyes to match the new task state. */
static void animate_eye_height(lv_obj_t *eye, int32_t target)
{
    lv_anim_delete(eye, eye_height_exec);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, eye);
    lv_anim_set_exec_cb(&animation, eye_height_exec);
    lv_anim_set_values(&animation, lv_obj_get_height(eye), target);
    lv_anim_set_duration(&animation, 260);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_in_out);
    lv_anim_start(&animation);
}

/* Interpolate the mouth position and size for a compact state expression. */
static void mouth_shape_exec(void *var, int32_t value)
{
    shape_motion_t *motion = var;
    int32_t remaining = 100 - value;
    int32_t x = motion->target_x + (motion->from_x - motion->target_x) * remaining / 100;
    int32_t y = motion->target_y + (motion->from_y - motion->target_y) * remaining / 100;
    int32_t width = motion->target_width + (motion->from_width - motion->target_width) * remaining / 100;
    int32_t height = motion->target_height + (motion->from_height - motion->target_height) * remaining / 100;
    lv_obj_set_pos(motion->object, x, y);
    lv_obj_set_size(motion->object, width, height);
}

/* Change the avatar mouth into a smile, open alert, frown, or neutral line. */
static void animate_mouth(uint8_t state)
{
    shape_motion_t *motion = &ui.mouth_motion;
    int16_t x = 107, y = 110, width = 26, height = 4;
    if (state == 4) { x = 103; y = 108; width = 34; height = 7; }
    else if (state == 3 || state == 7) { x = 116; y = 108; width = 8; height = 9; }
    else if (state == 5) { x = 111; y = 112; width = 18; height = 3; }
    if (lv_obj_get_x(motion->object) == x && lv_obj_get_y(motion->object) == y
        && lv_obj_get_width(motion->object) == width && lv_obj_get_height(motion->object) == height) return;
    lv_anim_delete(motion, mouth_shape_exec);
    motion->from_x = (int16_t)lv_obj_get_x(motion->object);
    motion->from_y = (int16_t)lv_obj_get_y(motion->object);
    motion->from_width = (int16_t)lv_obj_get_width(motion->object);
    motion->from_height = (int16_t)lv_obj_get_height(motion->object);
    motion->target_x = x;
    motion->target_y = y;
    motion->target_width = width;
    motion->target_height = height;
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, motion);
    lv_anim_set_exec_cb(&animation, mouth_shape_exec);
    lv_anim_set_values(&animation, 0, 100);
    lv_anim_set_duration(&animation, 260);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_in_out);
    lv_anim_start(&animation);
}

/* Change a card border's thickness during an alert pulse. */
static void alert_border_exec(void *var, int32_t value)
{
    lv_obj_set_style_border_width((lv_obj_t *)var, value, 0);
}

/* Pulse the alert card after a new request arrives or its read state changes. */
static void pulse_alert_card(void)
{
    lv_anim_delete(ui.reminder_card, alert_border_exec);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, ui.reminder_card);
    lv_anim_set_exec_cb(&animation, alert_border_exec);
    lv_anim_set_values(&animation, 2, 5);
    lv_anim_set_duration(&animation, 180);
    lv_anim_set_reverse_duration(&animation, 180);
    lv_anim_set_repeat_count(&animation, 2);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_in_out);
    lv_anim_start(&animation);
}

/* Advance steering and frame selection at 25 Hz, only while the aquarium is visible. */
static void fish_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    uint32_t now = lv_tick_get();
    float dt = (now - ui.fish_last_tick) / 1000.0f;
    ui.fish_last_tick = now;
    if (ui.page != 3 || ui.pairing_visible || dt <= 0) return;
    if (dt > .1f) dt = .1f; /* Do not jump after a blocked render or a page transition. */
    /* Four staggered particles rise behind the fish, with quiet gaps between emissions.
     * Keep the clock bounded so long sessions retain sub-pixel movement precision.
     * All periods divide 1008 seconds, so wrapping does not interrupt a particle's flight.
     */
    ui.fish_bubble_clock = fmodf(ui.fish_bubble_clock + dt, 1008);
    for (unsigned i = 0; i < BUBBLE_COUNT; ++i) {
        float age = fmodf(ui.fish_bubble_clock + i * 3.7f, 12 + i * 2);
        float flight = 9 + i * .5f;
        lv_obj_set_hidden(ui.fish_bubbles[i], age >= flight);
        if (age >= flight) continue;
        float x = (i % 2 ? 190 : 46) + (i / 2) * 7 + sinf(age * 1.8f + i) * 2;
        float y = 196 - age / flight * 158;
        float fade = fminf(1, fminf(age / .5f, (flight - age) / 1.6f));
        lv_obj_set_pos(ui.fish_bubbles[i], (int)x, (int)y);
        lv_obj_set_style_opa(ui.fish_bubbles[i], (lv_opa_t)(fade * 155), 0);
    }
    bool feeding = ui.fish_feeding_seconds > 0;
    float food_y = 54 + fminf(46, (8 - ui.fish_feeding_seconds) * 12);
    static const uint16_t thresholds[FISH_COUNT] = {0, 6, 15};
    for (unsigned i = 0; i < FISH_COUNT; ++i) {
        bool visible = ui.fish_feed_count >= thresholds[i];
        lv_obj_set_hidden(ui.fish[i], !visible);
        if (!visible) continue;
        box0_fish_motion_t *fish = &ui.fish_motion[i];
        box0_fish_motion_step(fish, dt, feeding, 120, food_y);
        if (fish->frame != ui.fish_last_frame[i]) {
            lv_image_set_src(ui.fish[i], box0_fish_frames[i][fish->frame]);
            ui.fish_last_frame[i] = fish->frame;
        }
        const lv_image_dsc_t *frame = box0_fish_frames[i][fish->frame];
        const unsigned scale = 256; /* Frames are authored at their final LCD pixel sizes. */
        lv_obj_set_pos(ui.fish[i], (int)(fish->x - frame->header.w * scale / 512.0f),
                       (int)(fish->y - frame->header.h * scale / 512.0f));
        // The mouth, rather than the sprite origin, must reach the pellet before it disappears.
        float mouth_x = fish->x + fish->direction * fish->half_width * .65f;
        if (feeding && !fish->turning && fabsf(mouth_x - 120) < 9 && fabsf(fish->y - food_y) < 9) {
            ui.fish_feeding_seconds = 0;
            feeding = false;
        }
    }
    if (ui.fish_feeding_seconds > 0) {
        ui.fish_feeding_seconds = fmaxf(0, ui.fish_feeding_seconds - dt);
        lv_obj_set_pos(ui.fish_pellet, 118, (int)food_y - 2);
    }
    lv_obj_set_hidden(ui.fish_pellet, ui.fish_feeding_seconds <= 0);
}

/* Use the approved glass-and-caustics background with independently animated residents. */
static void create_fish_tank(void)
{
    lv_obj_t *screen = ui.screen[3];
    lv_obj_t *background = lv_image_create(screen);
    lv_image_set_src(background, &box0_tank_backdrop);
    lv_obj_set_pos(background, 0, 28);
    /* Native 1–3 px bubbles need no bitmap frames or additional animation timers. */
    static const uint8_t bubble_sizes[BUBBLE_COUNT] = {2, 3, 1, 2};
    for (unsigned i = 0; i < BUBBLE_COUNT; ++i) {
        lv_obj_t *bubble = lv_obj_create(screen);
        ui.fish_bubbles[i] = bubble;
        lv_obj_remove_style_all(bubble);
        lv_obj_set_size(bubble, bubble_sizes[i], bubble_sizes[i]);
        lv_obj_set_style_radius(bubble, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(bubble, 1, 0);
        lv_obj_set_style_border_color(bubble, ui_color(0xaedf), 0);
        lv_obj_set_hidden(bubble, true);
    }
    for (unsigned i = 0; i < FISH_COUNT; ++i) {
        box0_fish_motion_init(&ui.fish_motion[i], i);
        ui.fish_last_frame[i] = UINT8_MAX;
        ui.fish[i] = lv_image_create(screen);
        lv_image_set_src(ui.fish[i], box0_fish_frames[i][0]);
        lv_image_set_pivot(ui.fish[i], 0, 0);
        lv_image_set_antialias(ui.fish[i], false);
        lv_obj_set_pos(ui.fish[i], (int)ui.fish_motion[i].x - box0_fish_frames[i][0]->header.w / 2,
                       (int)ui.fish_motion[i].y - box0_fish_frames[i][0]->header.h / 2);
        lv_obj_set_hidden(ui.fish[i], i != 0);
    }
    ui.fish_pellet = make_rect(screen, 118, 52, 4, 4, 0xfcc0, 0);
    lv_obj_set_hidden(ui.fish_pellet, true);
    ui.fish_feed_label = make_label(screen, "投喂 0", 18, 211, 100, 0xffe0);
    make_label(screen, "中键投喂", 120, 211, 104, 0xffe0);
    ui.fish_last_tick = lv_tick_get();
    if (!lv_timer_create(fish_timer_cb, 40, NULL)) abort();
}

/* Build all static screen objects and the transition-ready pairing screen. */
static void create_screens(void)
{
    const uint16_t cyan = 0x05ff;
    for (unsigned page = 0; page < NORMAL_PAGE_COUNT; ++page) {
        ui.screen[page] = lv_obj_create(NULL);
        style_screen(ui.screen[page]);
        make_indicators(ui.screen[page], ui.indicator[page]);
    }

    /* Status page: a compact avatar, one state line, and a quiet explanation. */
    ui.face_ring = lv_obj_create(ui.screen[0]);
    lv_obj_remove_style_all(ui.face_ring);
    lv_obj_set_size(ui.face_ring, 128, 128);
    lv_obj_set_pos(ui.face_ring, 56, 32);
    lv_obj_set_style_radius(ui.face_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ui.face_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(ui.face_ring, ui_color(cyan), 0);
    lv_obj_set_style_border_width(ui.face_ring, 3, 0);

    ui.face = lv_obj_create(ui.screen[0]);
    lv_obj_remove_style_all(ui.face);
    lv_obj_set_size(ui.face, 116, 116);
    lv_obj_set_pos(ui.face, 62, 38);
    lv_obj_set_style_radius(ui.face, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(ui.face, ui_color(0x10a5), 0);
    lv_obj_set_style_bg_opa(ui.face, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui.face, ui_color(0x6b4d), 0);
    lv_obj_set_style_border_width(ui.face, 1, 0);

    ui.left_eye = lv_obj_create(ui.screen[0]);
    ui.right_eye = lv_obj_create(ui.screen[0]);
    ui.mouth = lv_obj_create(ui.screen[0]);
    lv_obj_t *face_parts[] = {ui.left_eye, ui.right_eye, ui.mouth};
    for (unsigned i = 0; i < 3; ++i) {
        lv_obj_remove_style_all(face_parts[i]);
        lv_obj_set_style_bg_color(face_parts[i], ui_color(cyan), 0);
        lv_obj_set_style_bg_opa(face_parts[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(face_parts[i], LV_RADIUS_CIRCLE, 0);
    }
    lv_obj_set_pos(ui.left_eye, 92, 76);
    lv_obj_set_size(ui.left_eye, 10, 24);
    lv_obj_set_pos(ui.right_eye, 138, 76);
    lv_obj_set_size(ui.right_eye, 10, 24);
    lv_obj_set_pos(ui.mouth, 107, 110);
    lv_obj_set_size(ui.mouth, 26, 4);
    ui.mouth_motion.object = ui.mouth;
    ui.captions[0].images[0] = lv_image_create(ui.screen[0]);
    lv_obj_set_pos(ui.captions[0].images[0], 16, 210);
    lv_obj_set_size(ui.captions[0].images[0], CAPTION_WIDTH, CAPTION_HEIGHT);
    lv_obj_set_hidden(ui.captions[0].images[0], true);
    ui.captions[0].images[1] = lv_image_create(ui.screen[2]);
    lv_obj_set_pos(ui.captions[0].images[1], 16, 50);
    lv_obj_set_size(ui.captions[0].images[1], CAPTION_WIDTH, CAPTION_HEIGHT);
    lv_obj_set_hidden(ui.captions[0].images[1], true);
    ui.captions[0].image_count = 2;
    ui.status_value = make_label(ui.screen[0], "离线", 24, 164, 192, cyan);
    ui.status_hint = make_label(ui.screen[0], state_hints[0], 16, 186, 208, 0x7bef);
    ui.status_value_motion = (label_motion_t){ui.status_value, 164, 8};
    ui.status_hint_motion = (label_motion_t){ui.status_hint, 186, 6};

    /* Usage page: title, rotating window, large quota bar, token, provenance. */
    ui.usage_title = make_label(ui.screen[1], "账户额度", 72, 28, 96, cyan);
    for (unsigned i = 0; i < 3; ++i)
        ui.usage_icon[i] = make_rect(ui.screen[1], 24 + (int)i * 7, 40 - (int)i * 4,
                                     5, 8 + (int)i * 4, cyan, 1);
    ui.usage_window = make_label(ui.screen[1], "", 40, 52, 160, cyan);
    ui.usage_percent = make_label(ui.screen[1], "--", 72, 72, 96, cyan);
    ui.usage_bar = lv_bar_create(ui.screen[1]);
    lv_obj_set_pos(ui.usage_bar, 16, 96);
    lv_obj_set_size(ui.usage_bar, 208, 26);
    lv_bar_set_range(ui.usage_bar, 0, 100);
    lv_bar_set_value(ui.usage_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(ui.usage_bar, ui_color(0x10a5), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui.usage_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(ui.usage_bar, ui_color(cyan), LV_PART_MAIN);
    lv_obj_set_style_border_width(ui.usage_bar, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(ui.usage_bar, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui.usage_bar, ui_color(cyan), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(ui.usage_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(ui.usage_bar, 4, LV_PART_INDICATOR);
    lv_obj_set_style_anim_time(ui.usage_bar, 420, 0);
    ui.token_label = make_label(ui.screen[1], "Today", 32, 128, 176, cyan);
    ui.token_value = make_label(ui.screen[1], "--", 64, 150, 112, cyan);
    make_rect(ui.screen[1], 16, 180, 208, 1, 0x2965, 0);
    ui.source_label = make_label(ui.screen[1], "日期", 24, 190, 52, cyan);
    ui.source_value = make_label(ui.screen[1], "--", 76, 190, 140, cyan);
    ui.window_motion = (label_motion_t){ui.usage_window, 52, 8};
    ui.percent_motion = (label_motion_t){ui.usage_percent, 72, 8};
    ui.token_value_motion = (label_motion_t){ui.token_value, 150, 8};
    ui.source_label_motion = (label_motion_t){ui.source_label, 190, 6};
    ui.source_value_motion = (label_motion_t){ui.source_value, 190, 6};
    ui.quota_number.label = ui.usage_percent;
    ui.token_number.label = ui.token_value;
    ui.token_number.text_motion = &ui.token_value_motion;

    /* Reminder page: an alert card, matching question caption, and read badge. */
    ui.reminder_header = make_label(ui.screen[2], "提醒", 88, 28, 64, cyan);
    ui.reminder_card = make_card(ui.screen[2], 16, 72, 208, 112, cyan);
    ui.reminder_icon_ring = lv_obj_create(ui.reminder_card);
    lv_obj_remove_style_all(ui.reminder_icon_ring);
    lv_obj_set_pos(ui.reminder_icon_ring, 12, 12);
    lv_obj_set_size(ui.reminder_icon_ring, 22, 22);
    lv_obj_set_style_radius(ui.reminder_icon_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(ui.reminder_icon_ring, ui_color(cyan), 0);
    lv_obj_set_style_border_width(ui.reminder_icon_ring, 2, 0);
    ui.reminder_icon_bar = make_rect(ui.reminder_card, 22, 16, 3, 9, cyan, 1);
    ui.reminder_icon_dot = make_rect(ui.reminder_card, 22, 28, 3, 3, cyan, 1);
    ui.reminder_title = make_label(ui.reminder_card, "暂无待处理", 42, 12, 154, cyan);
    lv_obj_set_style_text_align(ui.reminder_title, LV_TEXT_ALIGN_LEFT, 0);
    ui.reminder_body = make_label(ui.reminder_card, "等待新请求", 12, 48, 184, cyan);
    lv_obj_set_style_text_align(ui.reminder_body, LV_TEXT_ALIGN_LEFT, 0);
    ui.reminder_read = make_label(ui.screen[2], "", 24, 152, 192, cyan);
    ui.reminder_title_motion = (label_motion_t){ui.reminder_title, 12, 8};
    ui.reminder_body_motion = (label_motion_t){ui.reminder_body, 48, 8};
    ui.reminder_read_motion = (label_motion_t){ui.reminder_read, 152, 7};
    ui.captions[1].images[0] = lv_image_create(ui.screen[2]);
    lv_obj_set_pos(ui.captions[1].images[0], 16, 190);
    lv_obj_set_size(ui.captions[1].images[0], CAPTION_WIDTH, CAPTION_HEIGHT);
    lv_obj_set_hidden(ui.captions[1].images[0], true);
    ui.captions[1].image_count = 1;

    create_fish_tank();

    ui.screen[4] = lv_obj_create(NULL);
    style_screen(ui.screen[4]);
    lv_obj_t *pair_ring = lv_obj_create(ui.screen[4]);
    lv_obj_remove_style_all(pair_ring);
    lv_obj_set_size(pair_ring, 150, 150);
    lv_obj_set_pos(pair_ring, 45, 40);
    lv_obj_set_style_radius(pair_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(pair_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(pair_ring, ui_color(cyan), 0);
    lv_obj_set_style_border_width(pair_ring, 3, 0);
    make_label(ui.screen[4], "蓝牙配对码", 48, 48, 144, cyan);
    ui.pairing_passkey = make_label(ui.screen[4], "000000", 64, 104, 112, cyan);
    make_label(ui.screen[4], "请在电脑输入", 48, 158, 144, cyan);
    ui.pairing_motion = (label_motion_t){ui.pairing_passkey, 104, 8};

    create_status_bar();

    ui.feedback_banner = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(ui.feedback_banner);
    lv_obj_set_size(ui.feedback_banner, 176, 34);
    lv_obj_align(ui.feedback_banner, LV_ALIGN_TOP_MID, 0, -38);
    lv_obj_set_style_bg_color(ui.feedback_banner, ui_color(0x10a5), 0);
    lv_obj_set_style_bg_opa(ui.feedback_banner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui.feedback_banner, ui_color(cyan), 0);
    lv_obj_set_style_border_width(ui.feedback_banner, 2, 0);
    lv_obj_set_style_radius(ui.feedback_banner, 8, 0);
    ui.feedback_label = make_label(ui.feedback_banner, "", 4, 6, 164, cyan);
    lv_obj_set_hidden(ui.feedback_banner, true);
}


/* Initialize the official ESP LCD port with a small RGB565 partial buffer. */
void box0_ui_init(esp_lcd_panel_io_handle_t io, esp_lcd_panel_handle_t panel)
{
    init_font();
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = UI_WIDTH * UI_HEIGHT / 10,
        .double_buffer = true,
        .hres = UI_WIDTH,
        .vres = UI_HEIGHT,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {.buff_dma = true, .swap_bytes = true},
    };
    if (!lvgl_port_add_disp(&display_cfg)) abort();
    lvgl_port_lock(0);
    create_screens();
    ui.page = 0;
    ui.state = UINT8_MAX;
    ui.link_phase = 0;
    ui.battery_level = -1;
    ui.battery_charging = false;
    lv_screen_load(ui.screen[0]);
    update_indicators(0, false);
    lvgl_port_unlock();
}

/* Change the active page using a short movement in the button direction. */
void box0_ui_set_page(uint8_t page, bool forward)
{
    if (page >= NORMAL_PAGE_COUNT || !ui.screen[0]) return;
    lvgl_port_lock(0);
    if (page != ui.page) {
        ui.page = page;
        update_indicators(page, true);
        if (!ui.pairing_visible) {
            lv_screen_load_anim(ui.screen[page],
                                forward ? LV_SCREEN_LOAD_ANIM_MOVE_LEFT : LV_SCREEN_LOAD_ANIM_MOVE_RIGHT,
                                180, 0, false);
        }
    }
    lvgl_port_unlock();
}

/* Set the persisted feeding count and unlock residents at six and fifteen feeds. */
void box0_ui_set_fish_progress(uint16_t feed_count)
{
    if (!ui.fish_feed_label) return;
    lvgl_port_lock(0);
    ui.fish_feed_count = feed_count;
    lv_label_set_text_fmt(ui.fish_feed_label, "投喂 %u", (unsigned)feed_count);
    for (unsigned i = 1; i < FISH_COUNT; ++i) {
        bool visible = feed_count >= (i == 1 ? 6 : 15);
        lv_obj_set_hidden(ui.fish[i], !visible);
    }
    lvgl_port_unlock();
}

/* Refresh growth after a successful save, then drop a pellet into the tank. */
void box0_ui_feed_fish(uint16_t feed_count)
{
    box0_ui_set_fish_progress(feed_count);
    lvgl_port_lock(0);
    ui.fish_feeding_seconds = 8;
    lv_obj_set_pos(ui.fish_pellet, 118, 52);
    lv_obj_set_hidden(ui.fish_pellet, false);
    lvgl_port_unlock();
}

/* Update the top-left link badge without disturbing the active page. */
void box0_ui_set_link(uint8_t phase)
{
    if (!ui.link_label || phase > 2) return;
    lvgl_port_lock(0);
    if (phase != ui.link_phase) {
        ui.link_phase = phase;
        lv_label_set_text(ui.link_label, link_titles[phase]);
        lv_obj_set_style_text_color(ui.link_label, ui_color(link_colors[phase]), 0);
        for (unsigned i = 0; i < 3; ++i)
            lv_obj_set_style_line_color(ui.bt_segments[i], ui_color(link_colors[phase]), 0);
    }
    lvgl_port_unlock();
}

/* Pick a battery accent that stays readable on the dark top bar. */
static uint16_t battery_ink(int level)
{
    if (level < 0) return 0x7bef;
    if (level <= 20) return 0xf800;
    if (level <= 50) return 0xfd20;
    return 0x07e0;
}

/* Update the top-right battery cell, percentage, and charging bolt. */
void box0_ui_set_power(int level, bool charging)
{
    if (!ui.battery_body) return;
    if (level < -1) level = -1;
    if (level > 100) level = 100;
    lvgl_port_lock(0);
    if (level != ui.battery_level) {
        ui.battery_level = level;
        uint16_t ink = battery_ink(level);
        lv_obj_set_width(ui.battery_fill, level <= 0 ? 0 : 2 + 19 * level / 100);
        lv_obj_set_style_bg_color(ui.battery_fill, ui_color(ink), 0);
        lv_obj_set_style_border_color(ui.battery_body, ui_color(ink), 0);
        lv_obj_set_style_bg_color(ui.battery_nub, ui_color(ink), 0);
        lv_obj_set_style_text_color(ui.battery_percent, ui_color(ink), 0);
        char text[8];
        if (level < 0) snprintf(text, sizeof(text), "--");
        else snprintf(text, sizeof(text), "%d%%", level);
        lv_label_set_text(ui.battery_percent, text);
    }
    if (charging != ui.battery_charging) {
        ui.battery_charging = charging;
        lv_obj_set_hidden(ui.battery_bolt, !charging);
    }
    lvgl_port_unlock();
}

/* Slide the avatar ring while the expression and task title change. */
static void update_status(uint8_t state, uint16_t accent)
{
    if (state != ui.state) {
        set_label_animated(&ui.status_value_motion, state_titles[state]);
        set_label_animated(&ui.status_hint_motion, state_hints[state]);
        lv_obj_set_style_text_color(ui.status_value, ui_color(accent), 0);
        lv_obj_set_style_border_color(ui.face_ring, ui_color(accent), 0);
        int eye_height = state == 4 ? 4 : (state == 3 ? 17 : 13);
        animate_eye_height(ui.left_eye, eye_height);
        animate_eye_height(ui.right_eye, eye_height);
        lv_obj_set_style_bg_color(ui.face, ui_color(state == 3 || state == 7 ? 0x2905 : 0x10a5), 0);
        lv_anim_delete(ui.face_ring, halo_size_exec);
        lv_anim_t halo;
        lv_anim_init(&halo);
        lv_anim_set_var(&halo, ui.face_ring);
        lv_anim_set_exec_cb(&halo, halo_size_exec);
        lv_anim_set_values(&halo, 128, 140);
        lv_anim_set_duration(&halo, 220);
        lv_anim_set_reverse_duration(&halo, 260);
        lv_anim_set_repeat_count(&halo, state == 2 ? LV_ANIM_REPEAT_INFINITE : 1);
        lv_anim_set_path_cb(&halo, lv_anim_path_ease_in_out);
        lv_anim_start(&halo);
        animate_mouth(state);
    }
    lv_obj_set_style_bg_color(ui.left_eye, ui_color(accent), 0);
    lv_obj_set_style_bg_color(ui.right_eye, ui_color(accent), 0);
    lv_obj_set_style_bg_color(ui.mouth, ui_color(accent), 0);
}

/* Update the quota, local token total, and rotating provenance row. */
static void update_usage(uint8_t quota, uint32_t tokens, const uint8_t *window,
                         const uint8_t provenance[13], unsigned tick, uint16_t accent)
{
    uint8_t kind = window ? window[0] : 3;
    uint8_t percent = window ? window[1] : quota;
    const char *name = kind < 3 ? window_names[kind] : "剩余额度";
    set_label_animated(&ui.window_motion, name);
    lv_obj_set_style_text_color(ui.usage_title, ui_color(accent), 0);
    lv_obj_set_style_text_color(ui.usage_window, ui_color(accent), 0);
    for (unsigned i = 0; i < 3; ++i)
        lv_obj_set_style_bg_color(ui.usage_icon[i], ui_color(accent), 0);
    if (percent == UINT8_MAX) {
        lv_anim_delete(&ui.quota_number, number_motion_exec);
        set_label_animated(&ui.percent_motion, "--");
        ui.quota_number.initialized = false;
        if (ui.last_quota != UINT8_MAX) lv_bar_set_value(ui.usage_bar, 0, LV_ANIM_ON);
    } else {
        set_number_animated(&ui.quota_number, percent, 0,
                            ui.has_model && percent != ui.last_quota);
        /* Refresh data arrives every 250 ms; restart the bar only for a new quota. */
        if (percent != ui.last_quota) lv_bar_set_value(ui.usage_bar, percent, LV_ANIM_ON);
    }
    ui.last_quota = percent;
    lv_obj_set_style_bg_color(ui.usage_bar, ui_color(accent), LV_PART_INDICATOR);
    lv_obj_set_style_border_color(ui.usage_bar, ui_color(accent), LV_PART_MAIN);

    char token_text[16];
    char suffix = 0;
    int32_t token_units = 0;
    if (tokens == UINT32_MAX) {
        snprintf(token_text, sizeof(token_text), "--");
    } else if (tokens >= 1000000) {
        suffix = 'M';
        token_units = (int32_t)(tokens / 1000000);
        snprintf(token_text, sizeof(token_text), "%ldM", (long)token_units);
    } else if (tokens >= 1000) {
        suffix = 'K';
        token_units = (int32_t)(tokens / 1000);
        snprintf(token_text, sizeof(token_text), "%ldK", (long)token_units);
    } else {
        token_units = (int32_t)tokens;
        snprintf(token_text, sizeof(token_text), "%lu", (unsigned long)tokens);
    }
    if (tokens == UINT32_MAX) {
        lv_anim_delete(&ui.token_number, number_motion_exec);
        ui.token_number.initialized = false;
        set_label_animated(&ui.token_value_motion, token_text);
    }
    else set_number_animated(&ui.token_number, token_units, suffix,
                             ui.has_model && tokens != ui.last_tokens);
    lv_obj_set_style_text_color(ui.token_label, ui_color(accent), 0);
    lv_obj_set_style_text_color(ui.token_value, ui_color(accent), 0);

    unsigned view = (tick / 16) % 3;
    unsigned offset = view == 0 ? 1 : (view == 1 ? 5 : 9);
    uint32_t value = (uint32_t)provenance[offset] | ((uint32_t)provenance[offset + 1] << 8)
        | ((uint32_t)provenance[offset + 2] << 16) | ((uint32_t)provenance[offset + 3] << 24);
    char source_value[24] = "--";
    if (value && view == 0) {
        snprintf(source_value, sizeof(source_value), "%02u-%02u",
                 (unsigned)(value / 100 % 100), (unsigned)(value % 100));
    } else if (value) {
        snprintf(source_value, sizeof(source_value), "%02u:%02u:%02u",
                 (unsigned)((value / 3600 + 8) % 24), (unsigned)(value / 60 % 60),
                 (unsigned)(value % 60));
    }
    set_label_animated(&ui.source_label_motion,
                       view == 0 ? "日期" : (view == 1 ? "统计" : "额度"));
    set_label_animated(&ui.source_value_motion, source_value);
    lv_obj_set_style_text_color(ui.source_label, ui_color(accent), 0);
    lv_obj_set_style_text_color(ui.source_value, ui_color(accent), 0);
    ui.last_tokens = tokens;
}

/* Update the alert card and pulse it when a new request or read state arrives. */
static void update_reminder(uint8_t state, uint32_t reminder_id, bool read,
                            uint16_t accent)
{
    const char *title = state == 3 ? "Codex需要输入" :
                        state == 7 ? "Codex需要批准" :
                        state == 6 ? "未确认" : "暂无待处理";
    const char *body = state == 3 ? (read ? "已读仍待处理" : "请在电脑处理") :
                       state == 7 ? (read ? "已读仍待处理" : "请在电脑确认") :
                       state == 6 ? "状态待确认" : "等待新请求";
    set_label_animated(&ui.reminder_title_motion, title);
    set_label_animated(&ui.reminder_body_motion, body);
    set_label_animated(&ui.reminder_read_motion,
                       state == 3 || state == 7 ? (read ? "已读" : "待处理") : "");
    lv_obj_set_style_text_color(ui.reminder_title, ui_color(accent), 0);
    lv_obj_set_style_text_color(ui.reminder_header, ui_color(accent), 0);
    lv_obj_set_style_text_color(ui.reminder_body, ui_color(accent), 0);
    lv_obj_set_style_text_color(ui.reminder_read, ui_color(accent), 0);
    lv_obj_set_style_border_color(ui.reminder_card, ui_color(accent), 0);
    lv_obj_set_style_border_color(ui.reminder_icon_ring, ui_color(accent), 0);
    lv_obj_set_style_bg_color(ui.reminder_icon_bar, ui_color(accent), 0);
    lv_obj_set_style_bg_color(ui.reminder_icon_dot, ui_color(accent), 0);
    if (reminder_id != ui.last_reminder_id || read != ui.reminder_read_state) pulse_alert_card();
    ui.last_reminder_id = reminder_id;
    ui.reminder_read_state = read;
}

/* Animate window changes on captions without redrawing the rest of the page. */
static void update_captions(const uint8_t captions[2][426], uint32_t session_id,
                            uint32_t reminder_id, uint8_t state, uint16_t accent)
{
    uint16_t background = 0x0843;
    uint32_t project_session = (uint32_t)captions[0][2] | ((uint32_t)captions[0][3] << 8)
        | ((uint32_t)captions[0][4] << 16) | ((uint32_t)captions[0][5] << 24);
    bool project_visible = captions[0][0] == 2 && project_session == session_id;
    update_caption(&ui.captions[0], captions[0], project_visible, accent, background);
    uint32_t caption_session = (uint32_t)captions[1][2] | ((uint32_t)captions[1][3] << 8)
        | ((uint32_t)captions[1][4] << 16) | ((uint32_t)captions[1][5] << 24);
    uint32_t caption_reminder = (uint32_t)captions[1][6] | ((uint32_t)captions[1][7] << 8)
        | ((uint32_t)captions[1][8] << 16) | ((uint32_t)captions[1][9] << 24);
    bool reminder_visible = ui.page == 2 && captions[1][0] == 2
        && caption_session == session_id && caption_reminder != 0
        && caption_reminder == reminder_id && (state == 3 || state == 7);
    update_caption(&ui.captions[1], captions[1], reminder_visible, accent, background);
}

/* Push a newly selected status, quota, and reminder model into LVGL widgets. */
void box0_ui_update(uint8_t state, uint8_t quota, uint32_t tokens,
                    uint32_t reminder_id, uint32_t session_id,
                    const uint8_t windows[32], const uint8_t provenance[13],
                    const uint8_t captions[2][426], bool reminder_read,
                    unsigned tick)
{
    if (!ui.screen[0]) return;
    if (state >= 8) abort();
    lvgl_port_lock(0);
    const uint8_t *window = NULL;
    if (windows[1]) {
        unsigned index = (tick / 12) % windows[1];
        window = windows + 2 + 10 * index;
    }
    uint16_t accent = state_colors[state < 8 ? state : 6];
    if (!ui.has_model) {
        ui.last_quota = UINT8_MAX;
        ui.last_tokens = UINT32_MAX;
    }
    update_status(state, accent);
    update_usage(quota, tokens, window, provenance, tick, accent);
    update_reminder(state, reminder_id, reminder_read, accent);
    update_captions(captions, session_id, reminder_id, state, accent);
    ui.state = state;
    ui.has_model = true;
    lvgl_port_unlock();
}

/* Transition between the normal pages and the animated pairing screen. */
void box0_ui_show_pairing(bool visible, uint32_t passkey)
{
    if (!ui.screen[0]) return;
    lvgl_port_lock(0);
    if (visible != ui.pairing_visible) {
        ui.pairing_visible = visible;
        lv_screen_load_anim(visible ? ui.screen[4] : ui.screen[ui.page],
                            LV_SCREEN_LOAD_ANIM_FADE_IN, 180, 0, false);
    }
    if (visible) {
        char text[7];
        snprintf(text, sizeof(text), "%06lu", (unsigned long)passkey);
        set_label_animated(&ui.pairing_motion, text);
    }
    lvgl_port_unlock();
}

/* Animate a short banner for mute changes without blocking the display task. */
void box0_ui_set_feedback(uint8_t feedback)
{
    if (!ui.feedback_banner) return;
    if (feedback > 4) abort();
    lvgl_port_lock(0);
    if (feedback == ui.feedback_state) {
        lvgl_port_unlock();
        return;
    }
    ui.feedback_state = feedback;
    if (feedback == 0) {
        lv_anim_delete(ui.feedback_banner, feedback_y_exec);
        lv_anim_delete(ui.feedback_banner, feedback_opa_exec);
        lv_obj_set_hidden(ui.feedback_banner, true);
    } else {
        static const char *const feedback_text[] = {"", "调试禁声", "静音已开", "提示音已开", "正在关机"};
        lv_label_set_text(ui.feedback_label, feedback_text[feedback]);
        lv_obj_set_hidden(ui.feedback_banner, false);
        lv_obj_align(ui.feedback_banner, LV_ALIGN_TOP_MID, 0, -38);
        lv_obj_set_style_opa(ui.feedback_banner, LV_OPA_TRANSP, 0);
        lv_anim_t slide;
        lv_anim_init(&slide);
        lv_anim_set_var(&slide, ui.feedback_banner);
        lv_anim_set_exec_cb(&slide, feedback_y_exec);
        lv_anim_set_values(&slide, -38, 32);
        lv_anim_set_duration(&slide, 240);
        lv_anim_set_path_cb(&slide, lv_anim_path_overshoot);
        lv_anim_start(&slide);
        lv_anim_t fade;
        lv_anim_init(&fade);
        lv_anim_set_var(&fade, ui.feedback_banner);
        lv_anim_set_exec_cb(&fade, feedback_opa_exec);
        lv_anim_set_values(&fade, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_duration(&fade, 180);
        lv_anim_set_path_cb(&fade, lv_anim_path_ease_out);
        lv_anim_start(&fade);
    }
    lvgl_port_unlock();
}
