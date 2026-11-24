#include "box0_protocol.h"
#include <string.h>

/* 显式移位读取小端字段，避免未对齐访问和主机字节序差异。 */
static uint32_t read_le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

/* 每连接使用 8 位序号半区间比较：前进 1..127 有效，0 冲突及后退均拒绝。 */
box0_packet_result_t box0_decode(const box0_receiver_t *receiver, const uint8_t *packet,
                                 size_t length, box0_snapshot_t *snapshot)
{
    if (!receiver || !packet || !snapshot || length != 20 || packet[0] != 1 || packet[2] > 7
        || (packet[3] > 100 && packet[3] != 255)) return BOX0_PACKET_INVALID;
    if (receiver->initialized) {
        if (memcmp(receiver->packet, packet, 20) == 0) return BOX0_PACKET_DUPLICATE;
        uint8_t delta = (uint8_t)(packet[1] - receiver->packet[1]);
        if (delta == 0 || delta >= 128) return BOX0_PACKET_INVALID;
    }
    *snapshot = (box0_snapshot_t){.sequence = packet[1], .state = packet[2], .quota = packet[3],
        .tokens = read_le32(packet + 4), .updated_at = read_le32(packet + 8),
        .session_id = read_le32(packet + 12), .reminder_id = read_le32(packet + 16)};
    return BOX0_PACKET_NEW;
}

/* 头部为版本、消息 ID、总长、偏移（后三项为小端 uint16）；每片必须携带数据。 */
int box0_assemble(box0_assembly_t *assembly, const uint8_t *packet, size_t length, uint32_t now_ms)
{
    if (!assembly || !packet || length <= 7 || length > 512 || packet[0] != 1) return -1;
    uint16_t id = packet[1] | ((uint16_t)packet[2] << 8);
    uint16_t total = packet[3] | ((uint16_t)packet[4] << 8);
    uint16_t offset = packet[5] | ((uint16_t)packet[6] << 8);
    size_t count = length - 7;
    if (total == 0 || total > sizeof(assembly->bytes) || offset > total || count > (size_t)(total - offset)) return -1;
    if (assembly->active && (uint32_t)(now_ms - assembly->started_ms) > 5000) assembly->active = false;
    if (!assembly->active || assembly->message_id != id) {
        if (offset != 0) return -1;
        *assembly = (box0_assembly_t){.message_id = id, .total = total, .started_ms = now_ms, .active = true};
    }
    if (total != assembly->total) return -1;
    if (offset < assembly->received) {
        // 已接收区间只接受完全相同的重试；部分重叠和内容冲突均拒绝。
        if (count > (size_t)(assembly->received - offset) || memcmp(assembly->bytes + offset, packet + 7, count)) return -1;
    } else {
        if (offset != assembly->received) return -1;
        memcpy(assembly->bytes + offset, packet + 7, count);
        assembly->received += (uint16_t)count;
    }
    return assembly->received == assembly->total ? 1 : 0;
}

/* 类型 3、已读布尔值、会话标签及提醒 ID；不允许将已读应用到其他事项。 */
bool box0_decode_read_state(const uint8_t *message, size_t length, uint32_t session_id,
                            uint32_t reminder_id, bool *is_read)
{
    if (!message || !is_read || length != 10 || message[0] != 3 || message[1] > 1
        || reminder_id == 0 || read_le32(message + 2) != session_id
        || read_le32(message + 6) != reminder_id) return false;
    *is_read = message[1] == 1;
    return true;
}
