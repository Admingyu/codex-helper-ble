#include "box0_protocol.h"
#include <assert.h>
#include <stdio.h>

/* 运行 bash tools/check_quota_interop.sh，由固件组包器重组并核对 Swift 的实际分片。 */
int main(void)
{
    box0_assembly_t assembly = {0};
    unsigned char header[4], packet[255];
    unsigned checked = 0;
    for (;;) {
        size_t header_length = fread(header, 1, sizeof(header), stdin);
        if (header_length == 0) {
            assert(feof(stdin));
            break;
        }
        assert(header_length == sizeof(header));
        uint16_t expected_length = (uint16_t)(header[0] | ((uint16_t)header[1] << 8));
        uint16_t expected_id = (uint16_t)(header[2] | ((uint16_t)header[3] << 8));
        int result = 0;
        assert(expected_length > 0 && expected_length <= 512);
        assembly = (box0_assembly_t){0};
        while (result == 0) {
            unsigned char length;
            assert(fread(&length, 1, 1, stdin) == 1);
            assert(length > 7 && length <= 20);
            assert(fread(packet, 1, length, stdin) == length);
            result = box0_assemble(&assembly, packet, length, 100);
            assert(result >= 0);
        }
        assert(assembly.total == expected_length && assembly.message_id == expected_id);
        if (checked == 0) {
            const unsigned char *bytes = assembly.bytes;
            assert(expected_length == 22 && bytes[0] == 1 && bytes[1] == 2);
            assert(bytes[2] == 1 && bytes[3] == 65);
            assert(bytes[4] == 0x78 && bytes[7] == 0x12);
            assert(bytes[8] == 0x2c && bytes[9] == 1);
            assert(bytes[12] == 2 && bytes[13] == 20);
            assert(bytes[14] == 0 && bytes[17] == 0);
            assert(bytes[18] == 0x60 && bytes[19] == 0x27);
        } else if (checked >= 1 && checked <= 3) {
            const unsigned char *bytes = assembly.bytes;
            uint32_t session = (uint32_t)bytes[2] | ((uint32_t)bytes[3] << 8)
                | ((uint32_t)bytes[4] << 16) | ((uint32_t)bytes[5] << 24);
            assert(expected_length == 426 && bytes[0] == 2 && bytes[1] == (checked == 1 ? 0 : 1));
            assert(session == 0x12345678);
            if (checked < 3) assert(bytes[6] == 0 && bytes[7] == 0 && bytes[8] == 0 && bytes[9] == 0);
            else assert(bytes[6] == 0x89 && bytes[7] == 0x67 && bytes[8] == 0x45 && bytes[9] == 0x23);
            bool has_ink = false;
            for (unsigned i = 10; i < expected_length; ++i) has_ink |= bytes[i] != 0;
            assert(has_ink);
        } else if (checked == 4) {
            bool is_read = false;
            assert(expected_length == 10 && box0_decode_read_state(assembly.bytes, expected_length,
                0x12345678, 0x23456789, &is_read) && is_read);
            assert(!box0_decode_read_state(assembly.bytes, expected_length, 1, 2, &is_read));
        } else if (checked == 5) {
            assert(expected_length == 13 && assembly.bytes[0] == 4);
        } else {
            assert(!"unexpected extra message");
        }
        ++checked;
    }
    assert(checked == 6);
    puts("Swift to firmware quota and extension interoperability passed");
    return 0;
}
