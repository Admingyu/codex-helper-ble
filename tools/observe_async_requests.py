#!/usr/bin/env python3
"""观察本机单个 Codex 聊天记录中的异步提问事件。

示例：python3 tools/observe_async_requests.py --thread-id <聊天 UUID>
持续监听：python3 tools/observe_async_requests.py --thread-id <聊天 UUID> --follow
只输出聊天与请求标识，不输出问题、选项或答案。观察到事件不代表当前仍未回答。
"""

import argparse
import json
import sys
import time
import uuid
from pathlib import Path


def main():
    """读取指定聊天的本地事件，检测已投递的异步问题。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--thread-id", required=True, help="Codex 聊天 UUID")
    parser.add_argument("--follow", action="store_true", help="持续监听新事件")
    args = parser.parse_args()
    thread_id = str(uuid.UUID(args.thread_id))
    directory = Path.home() / ".codex" / "sessions"
    paths = list(directory.rglob(f"rollout-*-{thread_id}.jsonl"))
    if len(paths) != 1:
        raise RuntimeError(f"预期找到一个会话日志，实际找到 {len(paths)} 个")
    path = paths[0]
    seen = set()
    with path.open(encoding="utf-8") as source:
        original = path.stat()
        while True:
            offset = source.tell()
            line = source.readline()
            if not line or not line.endswith("\n"):
                source.seek(offset)
                if not args.follow:
                    if line:
                        raise ValueError("会话记录末尾未写入完整行")
                    break
                current = path.stat()
                if (current.st_dev, current.st_ino) != (original.st_dev, original.st_ino) or current.st_size < offset:
                    raise RuntimeError("会话记录已替换或截断，请重新启动监听")
                time.sleep(0.2)
                continue
            event = json.loads(line)
            payload = event.get("payload", {})
            item = payload.get("item", {})
            if (event.get("type") != "event_msg" or payload.get("type") != "item_completed"
                    or item.get("type") != "AgentMessage" or item.get("delivery") != "async"):
                continue
            questions = item.get("questions")
            item_id = item.get("id")
            if not isinstance(questions, list) or not questions or not isinstance(item_id, str) or not item_id:
                raise ValueError("异步提问事件缺少问题或请求标识")
            if item_id in seen:
                continue
            seen.add(item_id)
            # 未知用户是否已回答：只发出观察事件，绝不声称请求仍在等待。
            print(json.dumps({"event": "async_input_observed", "thread_id": thread_id,
                              "request_id": item_id, "observed_at": event.get("timestamp"),
                              "resolution": "unknown"}, ensure_ascii=False), flush=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, RuntimeError, AttributeError) as error:
        print(f"BOX0 异步输入观察失败: {error}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        pass
