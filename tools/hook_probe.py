#!/usr/bin/env python3
"""记录 Codex hook 的事件元数据，用于验证状态和输入请求的覆盖范围。

手动测试：echo '{"hook_event_name":"Stop","session_id":"demo"}' | python3 tools/hook_probe.py
只保存事件类型及标识，不保存提示词、工具参数、命令、回答或聊天内容。
"""

import datetime
import json
import os
import sys
from pathlib import Path


def main():
    """只追加允许的字段，向 Codex 返回不影响审批与执行的空结果。"""
    event = json.load(sys.stdin)
    names = ("hook_event_name", "session_id", "turn_id", "tool_name", "tool_use_id")
    safe = {name: event[name] for name in names if isinstance(event.get(name), str)}
    if not safe.get("hook_event_name") or not safe.get("session_id"):
        raise ValueError("hook 缺少事件类型或会话标识")
    safe["observed_at"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    path = Path(__file__).resolve().parent.parent / "runtime" / "hook-events.jsonl"
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    # 单次写入短 JSON 行，避免记录任何可能含敏感信息的 hook 输入。
    data = (json.dumps(safe, ensure_ascii=False) + "\n").encode()
    if len(data) > 4096:
        raise ValueError("hook 元数据长度超限")
    fd = os.open(path, os.O_APPEND | os.O_CREAT | os.O_WRONLY | os.O_NOFOLLOW, 0o600)
    try:
        if os.write(fd, data) != len(data):
            raise OSError("hook 事件写入不完整")
    finally:
        os.close(fd)
    # 所有受支持事件都返回空对象，不改变原始工具调用和审批结果。
    print("{}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"BOX0 hook 探测失败: {error}", file=sys.stderr)
        sys.exit(1)
