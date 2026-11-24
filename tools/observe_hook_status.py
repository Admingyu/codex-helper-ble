#!/usr/bin/env python3
"""读取 BOX0 hook 元数据并报告可验证的会话状态。

查看当前快照：python3 tools/observe_hook_status.py
持续输出更新：python3 tools/observe_hook_status.py --follow
只覆盖加载了本项目 hook 的会话。异步提问返回不等于用户已回复。
"""

import argparse
import json
import sys
import time
from pathlib import Path


class SessionState:
    """保存一个会话的最近一轮状态和尚未确认的输入请求。"""

    def __init__(self):
        """新发现的会话初始状态未知。"""
        self.state = "unknown"
        self.turn_id = None
        self.pending_sync = set()
        # 可关联审批按调用 ID 去重；无 ID 的审批单独保留，不能由同名工具推断解决。
        self.pending_approval = {}
        self.unidentified_approval_tools = {}
        self.unconfirmed_async = set()
        self.last_event_at = None

    def apply(self, event):
        """根据明确事件更新状态；异步请求没有解决事件时保持未确认。"""
        kind = event["hook_event_name"]
        turn = event.get("turn_id")
        tool = event.get("tool_name", "")
        call = event.get("tool_use_id")
        # 旧轮次事件既不能覆盖状态，也不能刷新当前轮次的 90 秒存活窗口。
        if kind != "UserPromptSubmit" and turn != self.turn_id:
            return
        self.last_event_at = event["observed_at"]
        if kind == "UserPromptSubmit":
            self.state = "working"
            self.turn_id = turn
            self.pending_sync.clear()
            self.pending_approval.clear()
            self.unidentified_approval_tools.clear()
        elif kind == "Stop" and turn == self.turn_id:
            self.state = "idle"
            self.pending_sync.clear()
            self.pending_approval.clear()
            self.unidentified_approval_tools.clear()
        elif kind == "Interrupt" and turn == self.turn_id:
            self.state = "interrupted"
            self.pending_sync.clear()
            self.pending_approval.clear()
            self.unidentified_approval_tools.clear()
        elif kind == "PermissionRequest" and turn == self.turn_id and tool:
            if call:
                if call in self.pending_approval and self.pending_approval[call] != tool:
                    raise ValueError("同一审批调用标识对应不同工具")
                self.pending_approval[call] = tool
            else:
                self.unidentified_approval_tools.setdefault(tool, event["observed_at"])
            self.state = "waiting_approval"
        elif kind == "PreToolUse" and turn == self.turn_id and call:
            if tool == "request_user_input":
                self.pending_sync.add(call)
                self.state = "waiting_input"
            elif tool == "request_user_input_async":
                self.unconfirmed_async.add(call)
        elif kind == "PostToolUse" and turn == self.turn_id:
            if tool == "request_user_input" and call in self.pending_sync:
                self.pending_sync.remove(call)
                self.state = "waiting_input" if self.pending_sync else "working"
            if call and self.pending_approval.get(call) == tool:
                del self.pending_approval[call]
        # 任一已完成工具都不能覆盖其他未解决的输入或审批，审批优先展示。
        if self.state in ("working", "waiting_input", "waiting_approval"):
            if self.pending_approval or self.unidentified_approval_tools:
                self.state = "waiting_approval"
            elif self.pending_sync:
                self.state = "waiting_input"
            else:
                self.state = "working"

    def snapshot(self):
        """返回不包含会话内容的状态快照。"""
        return {"last_observed_state": self.state, "liveness": "unknown", "turn_id": self.turn_id,
                "unconfirmed_async_inputs": len(self.unconfirmed_async),
                "pending_approvals": len(self.pending_approval),
                "unidentified_approval_tools": len(self.unidentified_approval_tools),
                "last_event_at": self.last_event_at}


def main():
    """重放日志并可持续监听新事件；文件变化或无效记录会显式报错。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--follow", action="store_true", help="持续监听新事件")
    args = parser.parse_args()
    path = Path(__file__).resolve().parent.parent / "runtime" / "hook-events.jsonl"
    states = {}
    with path.open(encoding="utf-8") as source:
        original = path.stat()
        while True:
            offset = source.tell()
            line = source.readline()
            if not line or not line.endswith("\n"):
                source.seek(offset)
                if not args.follow:
                    if line:
                        raise ValueError("事件日志末尾未写入完整行")
                    break
                current = path.stat()
                if (current.st_dev, current.st_ino) != (original.st_dev, original.st_ino) or current.st_size < offset:
                    raise RuntimeError("事件日志被替换或截断，请重新启动监听")
                time.sleep(0.2)
                continue
            event = json.loads(line)
            session = event["session_id"]
            if not isinstance(session, str) or not session:
                raise ValueError("事件缺少会话标识")
            state = states.setdefault(session, SessionState())
            state.apply(event)
            if args.follow:
                print(json.dumps({"session_id": session, **state.snapshot()}, ensure_ascii=False), flush=True)
    if not args.follow:
        print(json.dumps({session: state.snapshot() for session, state in states.items()}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, RuntimeError) as error:
        print(f"BOX0 状态读取失败: {error}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        pass
