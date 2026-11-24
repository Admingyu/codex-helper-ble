/* 运行：cc -std=c11 -Wall -Wextra -Werror -Ifirmware/main firmware/main/box0_protocol.c firmware/tests/protocol_test.c -o /tmp/box0-protocol-test && /tmp/box0-protocol-test */
#include "box0_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 检查与设备共用的解析实现，覆盖边界、损坏及连接重置。 */
int main(void)
{
    box0_receiver_t receiver = {0};
    box0_snapshot_t snapshot;
    uint8_t packet[20] = {1, 255, 7, 80, 0x78, 0x56, 0x34, 0x12};
    assert(box0_decode(&receiver, packet, 19, &snapshot) == BOX0_PACKET_INVALID);
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_NEW);
    assert(snapshot.tokens == 0x12345678 && snapshot.state == 7);
    memcpy(receiver.packet, packet, 20);
    receiver.initialized = true;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_DUPLICATE);
    packet[2] = 2;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_INVALID);
    packet[1] = 0;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_NEW);
    packet[1] = 254;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_INVALID);
    receiver.initialized = false;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_NEW);
    packet[0] = 2;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_INVALID);
    packet[0] = 1; packet[3] = 101;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_INVALID);
    packet[3] = 255;
    assert(box0_decode(&receiver, packet, 20, &snapshot) == BOX0_PACKET_NEW);
    box0_assembly_t assembly = {0};
    // 将 UTF-8 “你”的三个字节拆成 2+1，只有完整组包后才交给消息层解码。
    uint8_t first[] = {1, 1, 0, 3, 0, 0, 0, 0xe4, 0xbd};
    uint8_t last[] = {1, 1, 0, 3, 0, 2, 0, 0xa0};
    assert(box0_assemble(&assembly, last, sizeof(last), 0) == -1);
    assert(box0_assemble(&assembly, first, sizeof(first), 1) == 0);
    assert(box0_assemble(&assembly, first, sizeof(first), 2) == 0);
    assert(box0_assemble(&assembly, last, sizeof(last), 3) == 1);
    assert(memcmp(assembly.bytes, "\xe4\xbd\xa0", 3) == 0);
    first[7] = 0xff;
    assert(box0_assemble(&assembly, first, sizeof(first), 4) == -1);
    assert(box0_assemble(&assembly, last, sizeof(last), 5002) == -1);
    first[7] = 0xe4;
    assert(box0_assemble(&assembly, first, sizeof(first), 5003) == 0);
    first[3] = 4;
    assert(box0_assemble(&assembly, first, sizeof(first), 5004) == -1);
    first[3] = 3;
    last[5] = 3;
    assert(box0_assemble(&assembly, last, sizeof(last), 5004) == -1);
    // 长字幕位图在默认 MTU 下拆为多个分片；完整重建后逐字节核对。
    assembly = (box0_assembly_t){0};
    for (unsigned offset = 0; offset < 426; offset += 13) {
        uint8_t fragment[20] = {1, 3, 0, 0xaa, 1, (uint8_t)offset, (uint8_t)(offset >> 8)};
        unsigned count = 426 - offset < 13 ? 426 - offset : 13;
        for (unsigned j = 0; j < count; ++j) fragment[7+j] = (uint8_t)(offset+j);
        int status = box0_assemble(&assembly, fragment, 7+count, offset);
        assert(status == (offset+count == 426 ? 1 : 0));
    }
    for (unsigned i = 0; i < 426; ++i) assert(assembly.bytes[i] == (uint8_t)i);
    uint8_t read_message[10] = {3, 1, 7, 0, 0, 0, 9, 0, 0, 0};
    bool is_read = false;
    assert(box0_decode_read_state(read_message, 10, 7, 9, &is_read) && is_read);
    assert(!box0_decode_read_state(read_message, 10, 8, 9, &is_read));
    assert(!box0_decode_read_state(read_message, 10, 7, 10, &is_read));
    read_message[1] = 0;
    assert(box0_decode_read_state(read_message, 10, 7, 9, &is_read) && !is_read);
    read_message[1] = 2;
    assert(!box0_decode_read_state(read_message, 10, 7, 9, &is_read));
    puts("BOX0 C protocol tests passed");
    return 0;
}
