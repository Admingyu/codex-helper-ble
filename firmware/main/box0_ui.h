/* LVGL UI adapter for the 240×240 BOX0 display. */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

/* Initialize LVGL and create the status, usage, reminder, aquarium, and pairing screens. */
void box0_ui_init(esp_lcd_panel_io_handle_t io, esp_lcd_panel_handle_t panel);

/* Load a normal page with a direction-aware screen transition. */
void box0_ui_set_page(uint8_t page, bool forward);

/* Update visible labels, bars, captions, and state-driven motion. */
void box0_ui_update(uint8_t state, uint8_t quota, uint32_t tokens,
                    uint32_t reminder_id, uint32_t session_id,
                    const uint8_t windows[32], const uint8_t provenance[13],
                    const uint8_t captions[2][426], bool reminder_read,
                    unsigned tick);

/* Update the top-left Bluetooth icon and label: 0 lost, 1 pairing, 2 linked. */
void box0_ui_set_link(uint8_t phase);

/* Update the top-right battery gauge; level -1 means the gauge is unknown. */
void box0_ui_set_power(int level, bool charging);

/* Show the temporary pairing screen and animate its passkey. */
void box0_ui_show_pairing(bool visible, uint32_t passkey);

/* Show short mute feedback above the current screen; zero hides it. */
void box0_ui_set_feedback(uint8_t feedback);

/* Restore persisted feeding progress and show the corresponding aquarium residents. */
void box0_ui_set_fish_progress(uint16_t feed_count);

/* Animate one feeding action after its progress has been saved to NVS. */
void box0_ui_feed_fish(uint16_t feed_count);
