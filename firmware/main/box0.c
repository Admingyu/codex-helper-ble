/* BOX0 静音屏幕和 BLE v1 快照固件。
 * 编译示例：idf.py set-target esp32s3 && idf.py build
 * 烧录示例：idf.py -p /dev/cu.usbmodem21301 flash
 * 实际烧录前须完成原始 Flash 备份和核验。
 */
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "nimble/nimble_opt.h"
#include "host/ble_sm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "box0_protocol.h"
#include "box0_audio.h"
#include "box0_power.h"
#include "box0_ui.h"

#define WIDTH 240
#define HEIGHT 240
#define TAG "box0_probe"

/* 展示 Codex 的离线、空闲、工作、输入、完成、中断、未知或审批状态。 */
typedef enum { STATE_OFFLINE, STATE_IDLE, STATE_WORKING, STATE_WAITING, STATE_DONE, STATE_STOPPED, STATE_UNKNOWN, STATE_APPROVAL, STATE_COUNT } display_state_t;

/* 用量未知时分别使用 255 和 UINT32_MAX，不能把缺失值显示成零。 */
typedef struct { display_state_t state; uint8_t quota; uint32_t tokens; uint32_t reminder_id; uint32_t session_id; uint32_t updated_at; } display_data_t;

/* 左右键在状态、用量、提醒和鱼缸间循环；配对页单独覆盖。 */
typedef enum { PAGE_STATUS, PAGE_USAGE, PAGE_REMINDERS, PAGE_FISH, PAGE_COUNT } display_page_t;

/* 与 Mac 共用的 BLE 服务、状态写入和按钮通知 UUID。 */
static const ble_uuid128_t service_uuid = BLE_UUID128_INIT(0xb0,0x7b,0x82,0x94,0xd5,0x45,0x8a,0xa9,0x3a,0x4e,0xf5,0xa5,0x01,0x00,0xe8,0xd9);
static const ble_uuid128_t state_uuid = BLE_UUID128_INIT(0xb0,0x7b,0x82,0x94,0xd5,0x45,0x8a,0xa9,0x3a,0x4e,0xf5,0xa5,0x02,0x00,0xe8,0xd9);
static const ble_uuid128_t button_uuid = BLE_UUID128_INIT(0xb0,0x7b,0x82,0x94,0xd5,0x45,0x8a,0xa9,0x3a,0x4e,0xf5,0xa5,0x03,0x00,0xe8,0xd9);
/* 扩展特征只承载用量元数据；当前尚不接受聊天正文。 */
static const ble_uuid128_t extension_uuid = BLE_UUID128_INIT(0xb0,0x7b,0x82,0x94,0xd5,0x45,0x8a,0xa9,0x3a,0x4e,0xf5,0xa5,0x04,0x00,0xe8,0xd9);
static box0_assembly_t extension_assembly;
/* 扩展回读不超过 ATT 属性 512 字节上限；位图正文固定为 426 字节。 */
static uint8_t quota_message[426];
static uint16_t quota_message_length;
static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t panel_io;
static QueueHandle_t state_queue;
/* 扩展消息由 BLE 写入、显示任务独占消费，避免跨任务直接读取变化中的缓冲。 */
static QueueHandle_t quota_queue;
/* 两个独立单槽队列：项目名称与提醒摘要，各含关联标识及 208×16 位图。 */
static QueueHandle_t caption_queues[2];
/* Token 日期和两类数据源的真实统计完成时间，与快照心跳时间独立。 */
static QueueHandle_t provenance_queue;
static uint8_t own_addr_type;
static uint16_t button_handle;
static atomic_uchar button_value;
/* 页面由按键任务修改、绘制任务读取；异步提醒已读状态仅作用于当前启动周期。 */
static atomic_uchar active_page;
static atomic_uchar latest_state;
static atomic_bool reminder_read;
static uint8_t last_packet[20] = {1, 0, STATE_OFFLINE, 255, 255, 255, 255, 255};
static atomic_uint reminder_id;
static atomic_uint read_reminder_id;
static atomic_uchar event_button;
/* 投喂次数只由按键任务修改，上限 999，避免无限增长。 */
static uint16_t fish_feed_count;
/* 记录当前 BLE 链路阶段，供顶部状态栏区分未连接、配对中和已连接。 */
static atomic_uchar link_phase;
/* 长按反馈只显示两秒，不改变页面或标记提醒已读。 */
/* 记录当前 BLE 连接是否完成过认证，避免失败的配对尝试覆盖 Codex 页面状态。 */
static atomic_uchar link_session_authenticated;
static atomic_uchar mute_feedback;
static atomic_uchar mute_feedback_frames;
/* 配对码只在设备屏幕展示，认证完成或断开即隐藏。 */
static atomic_bool pairing_visible;
static atomic_uint pairing_passkey;
static atomic_bool link_authenticated;
/* NimBLE 官方示例提供的 NVS 配对记录初始化入口。 */
void ble_store_config_init(void);
/* 仅 NimBLE host 任务访问游标；连接建立时重置。 */
static box0_receiver_t receiver;

/* 按设备接线初始化电源、SPI、ST7789 和背光。 */
static void init_display(void)
{
    gpio_config_t power = {.pin_bit_mask = (1ULL << 2) | (1ULL << 14) | (1ULL << 42), .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&power));
    ESP_ERROR_CHECK(gpio_set_level(2, 1));
    /* 板级 CODEC_PWR_PIN=14；该轨同时给电池分压供电，原厂固件长期保持为高。
     * 音频仍不初始化 I2S/I2C、功放不使能，调试禁声锁保持不变。
     * 原板参考：main/boards/alientek/atk-dnesp32s3-box0/config.h。
     */
    ESP_ERROR_CHECK(gpio_set_level(14, 1));
    /* CHG_CTRL (GPIO47) 由 box0_power 保持高阻，和原厂固件一致，避免干扰充电。 */
    ESP_ERROR_CHECK(gpio_set_level(42, 0));
    spi_bus_config_t bus = {.mosi_io_num = 40, .miso_io_num = -1, .sclk_io_num = 39,
                            .quadwp_io_num = -1, .quadhd_io_num = -1,
                            .max_transfer_sz = WIDTH * HEIGHT * sizeof(uint16_t)};
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_spi_config_t io_config = {.cs_gpio_num = 41, .dc_gpio_num = 38,
        .spi_mode = 0, .pclk_hz = 80 * 1000 * 1000, .trans_queue_depth = 2,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8};
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &panel_io));
    esp_lcd_panel_dev_config_t config = {.reset_gpio_num = -1, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
                                         .bits_per_pixel = 16, .data_endian = LCD_RGB_DATA_ENDIAN_BIG};
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &config, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    ESP_ERROR_CHECK(gpio_set_level(42, 1));
}

/* 屏幕只在此任务中更新；收到新输入请求时自动打开提醒页。 */
static void display_task(void *unused)
{
    display_data_t state = {.state = STATE_OFFLINE, .quota = UINT8_MAX, .tokens = UINT32_MAX};
    unsigned tick = 0;
    uint8_t windows[32] = {1, 0};
    uint8_t captions[2][426] = {{0}};
    uint8_t provenance[13] = {0};
    uint32_t presented_reminder = 0, presented_session = 0;
    TickType_t last_received = xTaskGetTickCount();
    for (;;) {
        display_data_t next;
        if (xQueueReceive(state_queue, &next, pdMS_TO_TICKS(250)) == pdTRUE) {
            last_received = xTaskGetTickCount();
            bool new_input_request = (next.state == STATE_WAITING || next.state == STATE_APPROVAL)
                                     && (next.reminder_id != presented_reminder || next.session_id != presented_session);
            state = next;
            if (state.state != STATE_WAITING && state.state != STATE_APPROVAL) box0_audio_cancel();
            atomic_store(&latest_state, (unsigned char)state.state);
            if (new_input_request) {
                presented_reminder = next.reminder_id;
                presented_session = next.session_id;
                atomic_store(&reminder_read, next.reminder_id != 0 && next.reminder_id == atomic_load(&read_reminder_id));
#ifndef BOX0_AQUARIUM_UI_BENCHMARK
                /* Automated UI replay stays on the measured page while model traffic continues. */
                if (atomic_load(&active_page) != PAGE_REMINDERS) {
                    atomic_store(&active_page, PAGE_REMINDERS);
                    box0_ui_set_page(PAGE_REMINDERS, true);
                }
#endif
                if (!atomic_load(&reminder_read)) box0_audio_notify();
            }
        }
        xQueueReceive(quota_queue, windows, 0);
        xQueueReceive(provenance_queue, provenance, 0);
        for (unsigned slot = 0; slot < 2; ++slot) xQueueReceive(caption_queues[slot], captions[slot], 0);
        if (state.state == STATE_OFFLINE) { windows[1] = 0; memset(provenance, 0, sizeof(provenance)); }
        /* 使用本机单调时钟检查传输存活，设备不依赖 Mac 与设备的墙钟同步。 */
        if (state.state != STATE_OFFLINE && xTaskGetTickCount() - last_received > pdMS_TO_TICKS(15000)) {
            memset(provenance, 0, sizeof(provenance));
            windows[1] = 0;
            state.updated_at = 0;
            state.state = STATE_UNKNOWN;
            state.quota = UINT8_MAX;
            state.tokens = UINT32_MAX;
            atomic_store(&latest_state, STATE_UNKNOWN);
        }
        box0_ui_update((uint8_t)state.state, state.quota, state.tokens,
                       state.reminder_id, state.session_id, windows, provenance,
                       (const uint8_t (*)[426])captions, atomic_load(&reminder_read), tick++);
        box0_ui_set_link(atomic_load(&link_phase));
        box0_ui_set_power(box0_power_level(), box0_power_charging());
        uint8_t pairing = atomic_load(&pairing_visible);
        box0_ui_show_pairing(pairing != 0, atomic_load(&pairing_passkey));
        unsigned feedback_frames = atomic_load(&mute_feedback_frames);
        box0_ui_set_feedback(feedback_frames ? atomic_load(&mute_feedback) : 0);
        if (feedback_frames) atomic_fetch_sub(&mute_feedback_frames, 1);
    }
}

/* 接收 v1 固定 20 字节快照；回读相同序号和完整内容即为应用层接收确认。 */
static int access_state(uint16_t connection, uint16_t handle, struct ble_gatt_access_ctxt *context, void *arg)
{
    if (context->op == BLE_GATT_ACCESS_OP_READ_CHR)
        return os_mbuf_append(context->om, last_packet, sizeof(last_packet)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    if (context->op != BLE_GATT_ACCESS_OP_WRITE_CHR || OS_MBUF_PKTLEN(context->om) != 20)
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    uint8_t value[20];
    if (ble_hs_mbuf_to_flat(context->om, value, sizeof(value), NULL) != 0)
        return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    box0_snapshot_t snapshot;
    box0_packet_result_t result = box0_decode(&receiver, value, sizeof(value), &snapshot);
    if (result == BOX0_PACKET_INVALID) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    if (result == BOX0_PACKET_DUPLICATE) return 0;
    display_data_t data = {.state = snapshot.state, .quota = snapshot.quota, .tokens = snapshot.tokens,
                           .reminder_id = snapshot.reminder_id, .session_id = snapshot.session_id, .updated_at = snapshot.updated_at};
    if (xQueueOverwrite(state_queue, &data) != pdPASS) return BLE_ATT_ERR_INSUFFICIENT_RES;
    memcpy(receiver.packet, value, sizeof(receiver.packet));
    receiver.initialized = true;
    memcpy(last_packet, value, sizeof(last_packet));
    atomic_store(&reminder_id, data.reminder_id);
    return 0;
}

/* 事件读回包含版本、事件类型、快照序号以及本次启动中最近已读的提醒编号。 */
static int access_button(uint16_t connection, uint16_t handle, struct ble_gatt_access_ctxt *context, void *arg)
{
    uint32_t id = atomic_load(&read_reminder_id);
    uint8_t value[8] = {1, id ? 2 : 0, last_packet[1], (uint8_t)id, (uint8_t)(id >> 8),
                        (uint8_t)(id >> 16), (uint8_t)(id >> 24), 0};
    uint8_t button = atomic_exchange(&event_button, 0);
    if (button) {
        uint32_t current_id = atomic_load(&reminder_id);
        value[1] = 3;
        value[3] = button;
        for (unsigned i = 0; i < 4; ++i) value[4 + i] = (uint8_t)(current_id >> (8 * i));
    }
    return os_mbuf_append(context->om, value, button ? 8 : 7) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

/* 组装用量扩展：类型 1、窗口数 0..3，每窗口为类型、百分比、重置秒和时长分钟。 */
static int access_extension(uint16_t connection, uint16_t handle, struct ble_gatt_access_ctxt *context, void *arg)
{
    if (context->op == BLE_GATT_ACCESS_OP_READ_CHR)
        return os_mbuf_append(context->om, quota_message, quota_message_length) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    unsigned length = OS_MBUF_PKTLEN(context->om);
    if (context->op != BLE_GATT_ACCESS_OP_WRITE_CHR || length <= 7 || length > 512)
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    uint8_t fragment[512];
    if (ble_hs_mbuf_to_flat(context->om, fragment, length, NULL) != 0) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    int result = box0_assemble(&extension_assembly, fragment, length, now_ms);
    if (result < 0) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    if (result == 0) return 0;
    const uint8_t *message = extension_assembly.bytes;
    unsigned total = extension_assembly.total;
    if (total == 13 && message[0] == 4) {
        if (xQueueOverwrite(provenance_queue, message) != pdPASS) return BLE_ATT_ERR_INSUFFICIENT_RES;
        memcpy(quota_message, message, total);
        quota_message_length = (uint16_t)total;
        return 0;
    }
    if (total == 10 && message[0] == 3) {
        box0_snapshot_t current;
        box0_receiver_t empty = {0};
        bool is_read;
        if (box0_decode(&empty, last_packet, sizeof(last_packet), &current) != BOX0_PACKET_NEW
            || !box0_decode_read_state(message, total, current.session_id, current.reminder_id, &is_read))
            return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
        atomic_store(&read_reminder_id, is_read ? current.reminder_id : 0);
        atomic_store(&reminder_read, is_read);
        if (is_read) box0_audio_cancel();
        memcpy(quota_message, message, total);
        quota_message_length = (uint16_t)total;
        return 0;
    }
    if (total == 426 && message[0] == 2 && message[1] < 2) {
        if (xQueueOverwrite(caption_queues[message[1]], message) != pdPASS) return BLE_ATT_ERR_INSUFFICIENT_RES;
        memcpy(quota_message, message, total);
        quota_message_length = (uint16_t)total;
        return 0;
    }
    if (total < 2 || message[0] != 1 || message[1] > 3 || total != 2U + 10U * message[1])
        return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    uint8_t seen = 0;
    for (unsigned i = 0; i < message[1]; ++i) {
        uint8_t kind = message[2 + i * 10], percent = message[3 + i * 10];
        if (kind > 2 || (seen & (1U << kind)) || (percent > 100 && percent != 255)) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
        seen |= 1U << kind;
    }
    uint8_t complete[32] = {0};
    memcpy(complete, message, total);
    if (xQueueOverwrite(quota_queue, complete) != pdPASS) return BLE_ATT_ERR_INSUFFICIENT_RES;
    memcpy(quota_message, message, total);
    quota_message_length = (uint16_t)total;
    return 0;
}

/* 验证服务包含一个可写状态和一个按钮通知特征。 */
static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &service_uuid.u,
     .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid = &state_uuid.u, .access_cb = access_state, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN},
        {.uuid = &extension_uuid.u, .access_cb = access_extension, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN},
        {.uuid = &button_uuid.u, .access_cb = access_button, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN, .val_handle = &button_handle},
        {0}}},
    {0}
};

static void advertise(void);

/* 断线时切换离线画面并重新广播。 */
static int gap_event(struct ble_gap_event *event, void *arg)
{
    if (event->type == BLE_GAP_EVENT_CONNECT) {
        atomic_store(&link_authenticated, false);
        atomic_store(&link_session_authenticated, false);
        atomic_store(&pairing_visible, false);
        receiver.initialized = false;
        extension_assembly.active = false;
        quota_message_length = 0;
        if (event->connect.status != 0) advertise();
        else {
            atomic_store(&link_phase, 1);
            ESP_LOGI(TAG, "BLE connected; requesting authenticated encryption");
            int security_result = ble_gap_security_initiate(event->connect.conn_handle);
            if (security_result != 0 && security_result != BLE_HS_EALREADY) {
                ESP_LOGE(TAG, "security initiation failed: %d", security_result);
                ble_gap_terminate(event->connect.conn_handle, BLE_ERR_AUTH_FAIL);
            }
        }
    } else if (event->type == BLE_GAP_EVENT_DISCONNECT) {
        bool was_authenticated = atomic_load(&link_session_authenticated);
        atomic_store(&link_phase, 0);
        atomic_store(&link_authenticated, false);
        atomic_store(&link_session_authenticated, false);
        atomic_store(&pairing_visible, false);
        ESP_LOGI(TAG, "BLE disconnected: %d", event->disconnect.reason);
        if (was_authenticated) {
            display_data_t state = {.state = STATE_OFFLINE, .quota = UINT8_MAX, .tokens = UINT32_MAX};
            last_packet[2] = STATE_OFFLINE;
            memset(last_packet + 3, 255, 5);
            xQueueOverwrite(state_queue, &state);
        }
        advertise();
    } else if (event->type == BLE_GAP_EVENT_PASSKEY_ACTION) {
        ESP_LOGI(TAG, "security IO action=%u", (unsigned)event->passkey.params.action);
        if (event->passkey.params.action != BLE_SM_IOACT_DISP) {
            ble_gap_terminate(event->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
            return 0;
        }
        /* 使用用户指定的固定配对码；显示格式仍为六位数字，且日志不记录码值。 */
        struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = 0};
        atomic_store(&pairing_passkey, io.passkey);
        atomic_store(&pairing_visible, true);
        int io_result = ble_sm_inject_io(event->passkey.conn_handle, &io);
        ESP_LOGI(TAG, "security IO injection result=%d", io_result);
        if (io_result != 0)
            ble_gap_terminate(event->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
    } else if (event->type == BLE_GAP_EVENT_ENC_CHANGE) {
        struct ble_gap_conn_desc descriptor = {0};
        bool valid = event->enc_change.status == 0
            && ble_gap_conn_find(event->enc_change.conn_handle, &descriptor) == 0
            && descriptor.sec_state.encrypted && descriptor.sec_state.authenticated;
        ESP_LOGI(TAG, "security status=%d encrypted=%u authenticated=%u", event->enc_change.status,
                 (unsigned)descriptor.sec_state.encrypted, (unsigned)descriptor.sec_state.authenticated);
        atomic_store(&link_authenticated, valid);
        if (valid) {
            atomic_store(&link_session_authenticated, true);
            atomic_store(&link_phase, 2);
        } else {
            atomic_store(&link_phase, 0);
        }
        atomic_store(&pairing_visible, false);
        atomic_store(&pairing_passkey, 0);
        if (!valid) ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
        else {
            /* 未认证的连接尝试不切换屏幕状态；认证完成后等待 Mac 首个快照时显示未确认。 */
            display_data_t state = {.state = STATE_UNKNOWN, .quota = UINT8_MAX, .tokens = UINT32_MAX};
            last_packet[2] = STATE_UNKNOWN;
            memset(last_packet + 3, 255, 5);
            xQueueOverwrite(state_queue, &state);
        }
    } else if (event->type == BLE_GAP_EVENT_ADV_COMPLETE) advertise();
    return 0;
}

/* 广播固定的设备名和服务 UUID，供 Mac 精确发现。 */
static void advertise(void)
{
    const char *name = ble_svc_gap_device_name();
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = (ble_uuid128_t *)&service_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) { ESP_LOGE(TAG, "advertisement fields failed: %d", rc); return; }
    struct ble_hs_adv_fields scan = {0};
    scan.name = (const uint8_t *)name;
    scan.name_len = strlen(name);
    scan.name_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&scan);
    if (rc != 0) { ESP_LOGE(TAG, "scan response failed: %d", rc); return; }
    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc != 0) ESP_LOGE(TAG, "advertisement start failed: %d", rc);
}

/* NimBLE 同步完成后取得本机地址并开始广播。 */
static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &own_addr_type);
    if (rc != 0) { ESP_LOGE(TAG, "BLE address setup failed: %d", rc); return; }
    advertise();
}

/* NimBLE 主循环运行在独立任务。 */
static void ble_task(void *unused)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* 长按 M 关机：电池供电时拉低 SYS_POW 锁存；USB 供电兜底进入深睡。 */
static void power_off(void)
{
    ESP_LOGI(TAG, "power off");
    /* 先灭背光，避免断电瞬间残留画面。 */
    gpio_set_level(GPIO_NUM_42, 0);
    gpio_set_level(GPIO_NUM_2, 0);
    vTaskDelay(pdMS_TO_TICKS(900));
    gpio_set_level(GPIO_NUM_2, 0);
    vTaskDelay(pdMS_TO_TICKS(300));
    /* USB 供电时锁存无法断掉整机，进入深睡；M 键高有效，按下唤醒。 */
    ESP_LOGI(TAG, "still powered, entering deep sleep");
    rtc_gpio_pulldown_en(GPIO_NUM_4);
    rtc_gpio_pullup_dis(GPIO_NUM_4);
    esp_sleep_enable_ext1_wakeup_io(1ULL << 4, ESP_EXT1_WAKEUP_ANY_HIGH);
    esp_deep_sleep_start();
}

/* 三键去抖后执行翻页、提醒已读或投喂，同时保留 BLE 按键通知。 */
static void button_task(void *unused)
{
    const gpio_num_t pins[] = {GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_0};
    bool stable[3] = {false, false, false};
    unsigned samples[3] = {0, 0, 0};
    TickType_t middle_pressed_at = 0;
    bool middle_long_used = false;
    bool middle_power_used = false;
    gpio_config_t low = {.pin_bit_mask = (1ULL << 3) | (1ULL << 0), .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config_t high = {.pin_bit_mask = (1ULL << 4), .mode = GPIO_MODE_INPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&low));
    ESP_ERROR_CHECK(gpio_config(&high));
    /* 若任务启动时 M 已被按住（例如用它开机），忽略本次长按，松开后重新计时。 */
    bool middle_started_pressed = gpio_get_level(GPIO_NUM_4) == 1;
    stable[1] = middle_started_pressed;
    middle_long_used = middle_started_pressed;
    middle_power_used = middle_started_pressed;
    for (;;) {
        for (unsigned i = 0; i < 3; ++i) {
            bool pressed = gpio_get_level(pins[i]) == (i == 1 ? 1 : 0);
            if (pressed == stable[i]) samples[i] = 0;
            else if (++samples[i] >= 3) {
                stable[i] = pressed;
                samples[i] = 0;
                if (i == 1 && pressed) {
                    middle_pressed_at = xTaskGetTickCount();
                    middle_long_used = false;
                    middle_power_used = false;
                }
                /* 中键短按延迟到释放，防止长按同时执行已读或进入页面。 */
                if ((pressed && i != 1) || (!pressed && i == 1 && !middle_long_used)) {
                    atomic_store(&button_value, (unsigned char)(i + 1));
                    atomic_store(&event_button, (unsigned char)(i + 1));
                    display_page_t page = (display_page_t)atomic_load(&active_page);
                    display_page_t next_page = page;
                    bool forward = i != 0;
                    if (i == 0) next_page = (display_page_t)((page + PAGE_COUNT - 1) % PAGE_COUNT);
                    else if (i == 2) next_page = (display_page_t)((page + 1) % PAGE_COUNT);
                    else if (page == PAGE_FISH) {
                        uint16_t next_count = fish_feed_count < 999 ? fish_feed_count + 1 : 999;
                        if (next_count != fish_feed_count) {
                            nvs_handle_t fish_store;
                            ESP_ERROR_CHECK(nvs_open("box0_fish", NVS_READWRITE, &fish_store));
                            ESP_ERROR_CHECK(nvs_set_u16(fish_store, "feeds", next_count));
                            ESP_ERROR_CHECK(nvs_commit(fish_store));
                            nvs_close(fish_store);
                            fish_feed_count = next_count;
                        }
                        box0_ui_feed_fish(fish_feed_count);
                    }
                    else if (page != PAGE_REMINDERS) next_page = PAGE_REMINDERS;
                    else if (atomic_load(&latest_state) == STATE_WAITING || atomic_load(&latest_state) == STATE_APPROVAL) { box0_audio_cancel(); atomic_store(&reminder_read, true); atomic_store(&read_reminder_id, atomic_load(&reminder_id)); atomic_store(&event_button, 0); }
                    if (next_page != page) {
                        atomic_store(&active_page, (unsigned char)next_page);
                        box0_ui_set_page((uint8_t)next_page, forward);
                    }
                    if (atomic_load(&link_authenticated)) ble_gatts_chr_updated(button_handle);
                    ESP_LOGI(TAG, "button %u", i + 1);
                }
            }
            if (i == 1 && pressed && stable[i] && !middle_long_used
                && xTaskGetTickCount() - middle_pressed_at >= pdMS_TO_TICKS(1000)) {
                bool muted = box0_audio_toggle_mute();
                atomic_store(&mute_feedback, box0_audio_is_debug_locked() ? 1 : (muted ? 2 : 3));
                atomic_store(&mute_feedback_frames, 8);
                middle_long_used = true;
            }
            if (i == 1 && pressed && stable[i] && !middle_power_used
                && xTaskGetTickCount() - middle_pressed_at >= pdMS_TO_TICKS(3000)) {
                middle_power_used = true;
                middle_long_used = true;
                atomic_store(&mute_feedback, 4);
                atomic_store(&mute_feedback_frames, 4);
                vTaskDelay(pdMS_TO_TICKS(800));
                power_off();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* 主入口先初始化硬件，再启动显示与 BLE；NVS 异常直接报告，不自动擦除。 */
void app_main(void)
{
#ifdef BOX0_AQUARIUM_BENCHMARK
    /* A benchmark build runs the exact renderer without unrelated peripherals or NVS writes. */
    extern void box0_aquarium_run_benchmark(void);
    box0_aquarium_run_benchmark();
    return;
#endif
    ESP_ERROR_CHECK(nvs_flash_init());
    nvs_handle_t fish_store;
    ESP_ERROR_CHECK(nvs_open("box0_fish", NVS_READWRITE, &fish_store));
    esp_err_t fish_result = nvs_get_u16(fish_store, "feeds", &fish_feed_count);
    nvs_close(fish_store);
    if (fish_result == ESP_ERR_NVS_NOT_FOUND) fish_feed_count = 0;
    else ESP_ERROR_CHECK(fish_result);
    if (fish_feed_count > 999) abort();
    state_queue = xQueueCreate(1, sizeof(display_data_t));
    quota_queue = xQueueCreate(1, 32);
    provenance_queue = xQueueCreate(1, 13);
    for (unsigned slot = 0; slot < 2; ++slot) {
        caption_queues[slot] = xQueueCreate(1, 426);
        if (!caption_queues[slot]) abort();
    }
    if (!state_queue || !quota_queue || !provenance_queue) abort();
    init_display();
    box0_ui_init(panel_io, panel);
    box0_ui_set_fish_progress(fish_feed_count);
#ifdef BOX0_AQUARIUM_UI_BENCHMARK
    /* Exercise all three residents in the UI only; never write benchmark progress to NVS. */
    box0_ui_set_fish_progress(15);
    atomic_store(&active_page, PAGE_FISH);
    box0_ui_set_page(PAGE_FISH, true);
#endif
    box0_power_init();
    box0_audio_init();
    if (xTaskCreate(display_task, "box0_display", 4096, NULL, 5, NULL) != pdPASS) abort();
    ESP_ERROR_CHECK(nimble_port_init());
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set("BOX0 Probe") != 0) abort();
    if (ble_gatts_count_cfg(services) != 0) abort();
    if (ble_gatts_add_svcs(services) != 0) abort();
    /* 只接受带 MITM 认证的 LE Secure Connections；不退回无认证的 Just Works。 */
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_sc_only = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(ble_task);
    if (xTaskCreate(button_task, "box0_buttons", 3072, NULL, 4, NULL) != pdPASS) abort();
}
