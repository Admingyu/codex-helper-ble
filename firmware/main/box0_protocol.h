#ifndef BOX0_PROTOCOL_H
#define BOX0_PROTOCOL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* v1 固定快照的解码结果，不依赖 ESP-IDF，可由主机测试直接验证。 */
typedef struct {
    uint8_t sequence, state, quota;
    uint32_t tokens, updated_at, session_id, reminder_id;
} box0_snapshot_t;

/* 当前连接的收包游标；每次新连接清零，允许 Mac 重启后重新同步。 */
typedef struct {
    bool initialized;
    uint8_t packet[20];
} box0_receiver_t;

/* 接收结果：新包可入队；重复包仅回读确认，不重复触发 UI。 */
typedef enum { BOX0_PACKET_INVALID = -1, BOX0_PACKET_DUPLICATE = 0, BOX0_PACKET_NEW = 1 } box0_packet_result_t;

/* 只检查并解码；入队成功后由调用方提交游标，避免队列失败却吞掉重试。 */
box0_packet_result_t box0_decode(const box0_receiver_t *receiver, const uint8_t *packet,
                                 size_t length, box0_snapshot_t *snapshot);
/* 单个扩展消息最多 512 字节；偏移是字节偏移，允许 UTF-8 跨分片。 */
typedef struct {
    uint16_t message_id, total, received;
    uint32_t started_ms;
    uint8_t bytes[512];
    bool active;
} box0_assembly_t;

/* 返回 -1 表示拒绝，0 表示等待后续片段，1 表示完整；超时 5 秒按单调毫秒判断。 */
int box0_assemble(box0_assembly_t *assembly, const uint8_t *packet, size_t length, uint32_t now_ms);
/* 校验 Mac 下发的已读状态仅针对当前会话/提醒，拒绝迟到或无效状态。 */
bool box0_decode_read_state(const uint8_t *message, size_t length, uint32_t session_id,
                            uint32_t reminder_id, bool *is_read);
#endif
