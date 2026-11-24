"""验证 BLE 快照编码、边界和回读；运行：python3 -m unittest discover -s tools -p 'test_*.py'。"""

import unittest

from box0_protocol import SNAPSHOT_SIZE, UNKNOWN_QUOTA, UNKNOWN_TOKENS, decode_snapshot, encode_snapshot


class SnapshotProtocolTests(unittest.TestCase):
    """覆盖固定字段布局、未知值和损坏包拒绝。"""

    def test_round_trip_preserves_little_endian_fields(self):
        """Token、时间和标识的 32 位小端字段可无损回读。"""
        packet = encode_snapshot(255, 7, 62, 0x12345678, 0x10203040, 0xAABBCCDD, 0x01020304)
        self.assertEqual(len(packet), SNAPSHOT_SIZE)
        self.assertEqual(packet[4:8], b"\x78\x56\x34\x12")
        self.assertEqual(decode_snapshot(packet), {
            "version": 1, "sequence": 255, "state": 7, "quota": 62,
            "tokens": 0x12345678, "updated_at": 0x10203040,
            "session_id": 0xAABBCCDD, "reminder_id": 0x01020304,
        })

    def test_unknown_usage_is_not_encoded_as_zero(self):
        """未知用量保留专用哨兵值，不会变成实际的零额度或零 Token。"""
        decoded = decode_snapshot(encode_snapshot(0, 6, UNKNOWN_QUOTA, UNKNOWN_TOKENS, 0, 0, 0))
        self.assertEqual(decoded["quota"], UNKNOWN_QUOTA)
        self.assertEqual(decoded["tokens"], UNKNOWN_TOKENS)

    def test_rejects_invalid_size_version_and_ranges(self):
        """长度、协议版本、状态、额度及超范围字段错误均显式失败。"""
        packet = encode_snapshot(0, 1, 100, 0, 1, 0, 0)
        with self.assertRaises(ValueError):
            decode_snapshot(packet[:-1])
        with self.assertRaises(ValueError):
            decode_snapshot(bytes([2]) + packet[1:])
        with self.assertRaises(ValueError):
            decode_snapshot(packet[:2] + bytes([8]) + packet[3:])
        with self.assertRaises(ValueError):
            encode_snapshot(0, 1, 101, 0, 1, 0, 0)
        with self.assertRaises(ValueError):
            encode_snapshot(0, 1, 100, 0x100000000, 1, 0, 0)


if __name__ == "__main__":
    unittest.main()
