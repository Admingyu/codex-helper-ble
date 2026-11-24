/* ES8311 提示音；默认调试禁声。编译示例：idf.py -C firmware build。
 * GPIO/I2S 依据 BOX0 原板：无 MCLK、无 PA 控制；不初始化麦克风录音。
 */
#include "box0_audio.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <math.h>
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"

/* 用户设置与调试锁独立；硬件句柄仅由音频任务访问。 */
static atomic_bool muted = true;
static atomic_bool cancelled;
static QueueHandle_t reminders;
static esp_codec_dev_handle_t codec;

/* 构建时禁声优先于 NVS 设置和所有按键动作。 */
bool box0_audio_is_debug_locked(void)
{
#ifdef CONFIG_BOX0_DEBUG_SILENT
    return true;
#else
    return false;
#endif
}

/* 仅在非调试、用户已解除静音且首次需要播放时启动 codec。 */
static void initialize_hardware(void)
{
    ESP_ERROR_CHECK(gpio_set_level(GPIO_NUM_14, 1));
    vTaskDelay(pdMS_TO_TICKS(10));
    i2s_chan_handle_t tx;
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&channel, &tx, NULL));
    i2s_std_config_t standard = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = GPIO_NUM_NC, .bclk = GPIO_NUM_5, .ws = GPIO_NUM_10,
                     .dout = GPIO_NUM_9, .din = GPIO_NUM_NC},
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &standard));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t i2c = {.i2c_port = I2C_NUM_0, .sda_io_num = GPIO_NUM_11,
        .scl_io_num = GPIO_NUM_12, .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true};
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c, &bus));
    audio_codec_i2c_cfg_t control_config = {.port = I2C_NUM_0, .addr = ES8311_CODEC_DEFAULT_ADDR, .bus_handle = bus};
    const audio_codec_ctrl_if_t *control = audio_codec_new_i2c_ctrl(&control_config);
    audio_codec_i2s_cfg_t data_config = {.port = I2S_NUM_0, .tx_handle = tx};
    const audio_codec_data_if_t *data = audio_codec_new_i2s_data(&data_config);
    const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
    if (!control || !data || !gpio) abort();
    es8311_codec_cfg_t device = {.ctrl_if = control, .gpio_if = gpio,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC, .use_mclk = false, .pa_pin = GPIO_NUM_NC,
        .hw_gain = {.pa_voltage = 5.0, .codec_dac_voltage = 3.3}};
    const audio_codec_if_t *interface = es8311_codec_new(&device);
    if (!interface) abort();
    esp_codec_dev_cfg_t config = {.dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = interface, .data_if = data};
    codec = esp_codec_dev_new(&config);
    if (!codec) abort();
    esp_codec_dev_sample_info_t format = {.sample_rate = 16000, .channel = 1, .bits_per_sample = 16};
    ESP_ERROR_CHECK(esp_codec_dev_open(codec, &format));
    ESP_ERROR_CHECK(esp_codec_dev_set_out_vol(codec, 25));
}

/* 独立任务播放 160ms 低幅度 880Hz 提示音；10ms 一块检查静音，不占用 BLE/绘制任务。 */
static void audio_task(void *unused)
{
    uint8_t event;
    for (;;) {
        if (xQueueReceive(reminders, &event, portMAX_DELAY) != pdTRUE) continue;
        if (atomic_load(&muted) || atomic_load(&cancelled) || box0_audio_is_debug_locked()) continue;
        if (!codec) initialize_hardware();
        int16_t samples[160];
        for (unsigned block = 0; block < 16 && !atomic_load(&muted) && !atomic_load(&cancelled); ++block) {
            for (unsigned i = 0; i < 160; ++i) {
                unsigned index = block * 160 + i;
                float envelope = index < 160 ? index / 160.0f : (index > 2400 ? (2560 - index) / 160.0f : 1.0f);
                samples[i] = (int16_t)(1200 * envelope * sinf(6.28318530718f * 880 * index / 16000));
            }
            ESP_ERROR_CHECK(esp_codec_dev_write(codec, samples, sizeof(samples)));
        }
        /* 排空末尾样本，确保没有把最后一个非零值持续输出。 */
        for (unsigned i = 0; i < 160; ++i) samples[i] = 0;
        ESP_ERROR_CHECK(esp_codec_dev_write(codec, samples, sizeof(samples)));
    }
}

/* 只在允许音频的构建读取用户静音偏好；默认仍为静音。 */
void box0_audio_init(void)
{
    if (box0_audio_is_debug_locked()) return;
    nvs_handle_t settings;
    ESP_ERROR_CHECK(nvs_open("box0_audio", NVS_READWRITE, &settings));
    uint8_t saved = 1;
    esp_err_t result = nvs_get_u8(settings, "muted", &saved);
    if (result != ESP_OK && result != ESP_ERR_NVS_NOT_FOUND) ESP_ERROR_CHECK(result);
    if (saved > 1) abort();
    atomic_store(&muted, saved != 0);
    nvs_close(settings);
    reminders = xQueueCreate(1, 1);
    if (!reminders || xTaskCreate(audio_task, "box0_audio", 4096, NULL, 3, NULL) != pdPASS) abort();
}

/* 队列只保留一次最新提示，避免长队列在用户已读后持续发声。 */
void box0_audio_notify(void)
{
    if (box0_audio_is_debug_locked() || atomic_load(&muted)) return;
    atomic_store(&cancelled, false);
    uint8_t event = 1;
    if (xQueueOverwrite(reminders, &event) != pdPASS) abort();
}

/* 用户静音持久化，调试锁下既不修改偏好也不初始化音频。 */
bool box0_audio_toggle_mute(void)
{
    if (box0_audio_is_debug_locked()) return true;
    bool value = !atomic_load(&muted);
    atomic_store(&muted, value);
    nvs_handle_t settings;
    ESP_ERROR_CHECK(nvs_open("box0_audio", NVS_READWRITE, &settings));
    ESP_ERROR_CHECK(nvs_set_u8(settings, "muted", value));
    ESP_ERROR_CHECK(nvs_commit(settings));
    nvs_close(settings);
    return value;
}

/* 重置单槽提示队列，任务按 10ms 块检查取消状态。 */
void box0_audio_cancel(void)
{
    atomic_store(&cancelled, true);
    if (reminders) xQueueReset(reminders);
}
