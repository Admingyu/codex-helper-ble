/* BOX0 battery gauge.
 *
 * The Alientek BOX0 routes the battery divider to GPIO1 (ADC1 channel 0) and
 * reports charging on GPIO48 (low while charging). The divider is powered from
 * the CODEC_PWR rail on GPIO14: with that rail low, GPIO1 always reads 0. The
 * stock firmware keeps CODEC_PWR high, so box0.c does the same; audio itself is
 * still never initialized and remains locked silent.
 *
 * The shipped BOX0 firmware reads the divider without driving CHG_CTRL
 * (GPIO47) at all: the pin stays high-Z and the charger keeps working.
 * xiaozhi's board code drives CHG_CTRL low only while sampling, but on this
 * unit every driven state read 0 V while high-Z matched the stock firmware, so
 * this module leaves GPIO47 alone.
 *
 * The percentage curve is copied from the board vendor reference firmware; it
 * has not been recalibrated on this unit. A divider that reads near zero (for
 * example, no battery or an open protection board) is reported as unknown
 * instead of 0% so the status bar does not invent an empty cell.
 */
#include "box0_power.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TAG "box0_power"
#define BAT_SENSE_ADC ADC_CHANNEL_0
#define BAT_GATE_GPIO GPIO_NUM_47
#define CHARGE_DETECT_GPIO GPIO_NUM_48
#define SAMPLE_PERIOD_MS (30 * 1000)
#define SAMPLE_COUNT 10
#define HISTORY_COUNT 3
#define PLAUSIBLE_RAW 1500

static adc_oneshot_unit_handle_t adc;
static atomic_int level = -1;
static atomic_bool charging;

/* Vendor curve: raw 12-bit ADC average against a nominal percentage. */
static const struct {
    uint16_t raw;
    uint8_t percent;
} curve[] = {
    {2951, 0}, {3019, 20}, {3037, 40}, {3091, 60}, {3124, 80}, {3231, 100},
};

static uint8_t raw_to_percent(uint32_t raw)
{
    if (raw < curve[0].raw) return 0;
    const size_t last = sizeof(curve) / sizeof(curve[0]) - 1;
    if (raw >= curve[last].raw) return 100;
    for (size_t i = 0; i < last; ++i) {
        if (raw >= curve[i].raw && raw < curve[i + 1].raw) {
            uint32_t span = curve[i + 1].raw - curve[i].raw;
            uint32_t offset = raw - curve[i].raw;
            return (uint8_t)(curve[i].percent + offset * (curve[i + 1].percent - curve[i].percent) / span);
        }
    }
    return 100;
}

/* Read one averaged ADC sample; -1 means every ADC read failed. */
static int sample_raw(void)
{
    int total = 0;
    int count = 0;
    for (int i = 0; i < SAMPLE_COUNT; ++i) {
        int value = 0;
        if (adc_oneshot_read(adc, BAT_SENSE_ADC, &value) == ESP_OK) {
            total += value;
            ++count;
        }
    }
    return count ? total / count : -1;
}

/* Keep a short history so the icon does not twitch on a single bad sample. */
static void power_task(void *unused)
{
    uint16_t history[HISTORY_COUNT] = {0};
    unsigned filled = 0;
    unsigned cursor = 0;
    bool first = true;
    for (;;) {
        atomic_store(&charging, gpio_get_level(CHARGE_DETECT_GPIO) == 0);
        int raw = sample_raw();
        if (raw >= PLAUSIBLE_RAW) {
            history[cursor] = (uint16_t)raw;
            cursor = (cursor + 1) % HISTORY_COUNT;
            if (filled < HISTORY_COUNT) ++filled;
            uint32_t total = 0;
            for (unsigned i = 0; i < filled; ++i) total += history[i];
            int percent = raw_to_percent(total / filled);
            if (percent != atomic_load(&level))
                ESP_LOGI(TAG, "battery %d%% (raw %d)", percent, raw);
            atomic_store(&level, percent);
        } else {
            if (first || atomic_load(&level) != -1)
                ESP_LOGI(TAG, "battery gauge unavailable (raw %d)", raw);
            atomic_store(&level, -1);
            filled = 0;
            cursor = 0;
        }
        if (first) {
            ESP_LOGI(TAG, "gauge first raw=%d charging=%d", raw,
                     (int)atomic_load(&charging));
            first = false;
        }
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_PERIOD_MS));
    }
}

void box0_power_init(void)
{
    /* Match the stock firmware: CHG_CTRL stays high-Z, so the charger is not
     * disturbed by the gauge. GPIO48 is the open-drain charge indicator. */
    gpio_set_direction(BAT_GATE_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BAT_GATE_GPIO, GPIO_FLOATING);

    const gpio_config_t detect = {
        .pin_bit_mask = 1ULL << 48,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&detect));

    const adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_config, &adc));
    const adc_oneshot_chan_cfg_t channel_config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, BAT_SENSE_ADC, &channel_config));

    if (xTaskCreate(power_task, "box0_power", 3072, NULL, 2, NULL) != pdPASS) abort();
}

int box0_power_level(void)
{
    return atomic_load(&level);
}

bool box0_power_charging(void)
{
    return atomic_load(&charging);
}
