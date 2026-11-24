"""BOX0 BLE v1 固定快照协议；设备数据不包含会话正文或凭据。

执行示例：python3 -c 'from tools.box0_protocol import encode_snapshot; print(encode_snapshot(1, 2, 80, 1200, 1795450000, 7, 9).hex())'
"""

import struct

PROTOCOL_VERSION = 1
SNAPSHOT_SIZE = 20
UNKNOWN_QUOTA = 255
UNKNOWN_TOKENS = 0xFFFFFFFF
_SNAPSHOT = struct.Struct("<BBBBIIII")


def encode_snapshot(sequence, state, quota, tokens, updated_at, session_id, reminder_id):
    """按固定小端字段编码 20 字节快照；不合法值直接报错。"""
    if not 0 <= sequence <= 0xFF:
        raise ValueError("sequence 必须处于 0..255")
    if not 0 <= state <= 7:
        raise ValueError("state 必须处于 0..7")
    if quota != UNKNOWN_QUOTA and not 0 <= quota <= 100:
        raise ValueError("quota 必须处于 0..100 或为未知值 255")
    values = (tokens, updated_at, session_id, reminder_id)
    if any(not 0 <= value <= 0xFFFFFFFF for value in values):
        raise ValueError("快照中的 32 位字段超出范围")
    return _SNAPSHOT.pack(PROTOCOL_VERSION, sequence, state, quota, *values)


def decode_snapshot(data):
    """校验版本和字段范围后解析完整快照，拒绝短包、长包和未知版本。"""
    if len(data) != SNAPSHOT_SIZE:
        raise ValueError(f"快照长度必须为 {SNAPSHOT_SIZE} 字节")
    version, sequence, state, quota, tokens, updated_at, session_id, reminder_id = _SNAPSHOT.unpack(data)
    if version != PROTOCOL_VERSION:
        raise ValueError(f"不支持的协议版本：{version}")
    if state > 7:
        raise ValueError(f"未知状态编号：{state}")
    if quota != UNKNOWN_QUOTA and quota > 100:
        raise ValueError(f"无效额度百分比：{quota}")
    return {
        "version": version,
        "sequence": sequence,
        "state": state,
        "quota": quota,
        "tokens": tokens,
        "updated_at": updated_at,
        "session_id": session_id,
        "reminder_id": reminder_id,
    }
