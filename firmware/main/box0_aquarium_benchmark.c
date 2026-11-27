/* Device performance gate using the production renderer, independent of LVGL/LCD/BLE.
 * Build: idf.py -C firmware -DBOX0_AQUARIUM_BENCHMARK=ON build
 * Restore normal firmware: idf.py -C firmware -DBOX0_AQUARIUM_BENCHMARK=OFF build
 * Never format NVS or the TF card in this test image.
 */
#include "box0_aquarium.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Replay fixed seeds with one/all residents and emit measured microseconds for the CLI gate. */
void box0_aquarium_run_benchmark(void)
{
    static box0_aquarium_t scene;
    uint16_t *pixels = heap_caps_malloc(BOX0_AQUARIUM_PIXELS * sizeof(uint16_t), MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(pixels ? ESP_OK : ESP_ERR_NO_MEM);
    for (unsigned residents = 1; residents <= 3; residents += 2) {
        box0_aquarium_init(&scene);
        ESP_LOGI("AQPERF", "begin residents=%u", residents);
        for (unsigned frame = 0; frame < 5; ++frame) {
            int64_t start = esp_timer_get_time();
            box0_aquarium_render(&scene, pixels, .04f, residents == 1 ? 0 : 15);
            uint32_t elapsed = (uint32_t)(esp_timer_get_time() - start);
            ESP_LOGI("AQPERF", "residents=%u frame=%u render_us=%lu", residents, frame, (unsigned long)elapsed);
            vTaskDelay(1);
        }
    }
    free(pixels);
    ESP_LOGI("AQPERF", "done");
}
