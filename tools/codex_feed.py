#!/usr/bin/env python3
"""向 BOX0 Mac 蓝牙进程持续提供一个 Codex 会话的状态和用量。

执行示例：python3 tools/codex_feed.py --thread-id 01234567-89ab-cdef-0123-456789abcdef
stdout 为 JSON 行；启用 --include-question-summaries 后包含题目摘要，仅供本机桥接使用，不应重定向到日志。诊断写入 stderr。Token 为上海时区的本机记录，不是账户总量。
"""

import argparse
import datetime
import hashlib
import json
import os
import sqlite3
import subprocess
import sys
import threading
import time
import uuid
from pathlib import Path

import probe_async_requests
import probe_local_usage
from observe_hook_status import SessionState


class AsyncCandidates:
    """区分启动前已有的候选和本次监听期间新增的候选。"""

    def __init__(self):
        """初始快照未建立，不推断历史候选仍在屏幕上。"""
        self.previous = None
        self.observed_at = {}

    def update(self, candidates, now):
        """在答复无法确认超过 90 秒后返回未知，而不是永久显示等待。"""
        if self.previous is not None:
            for candidate in candidates - self.previous:
                self.observed_at[candidate] = now
        self.observed_at = {key: value for key, value in self.observed_at.items() if key in candidates}
        self.previous = candidates.copy()
        if any(0 <= now - value <= 90 for value in self.observed_at.values()):
            return 3
        return 6 if candidates else None


def state_code(state, elapsed):
    """只把未过期且明确观测到的状态编码为设备状态，其余标为未确认。"""
    if not 0 <= elapsed <= 90:
        return 6
    return {"idle": 1, "working": 2, "waiting_input": 3, "interrupted": 5,
            "waiting_approval": 7}.get(state, 6)


def stable_session_tag(thread_id):
    """用线程 UUID 生成固定 32 位显示标签，不把 UUID 明文发给设备。"""
    return int.from_bytes(hashlib.sha256(uuid.UUID(thread_id).bytes).digest()[:4], "little")


def stable_reminder_id(state_id, turn_id, last_event_at, pending_sync, pending_approval, async_candidates):
    """仅根据事件元数据生成稳定提醒编号；非待处理状态使用 0。"""
    if state_id not in (3, 7):
        return 0
    identity = {
        "state": state_id,
        "turn": turn_id,
        "event_at": None if pending_sync or async_candidates or pending_approval else last_event_at,
        "sync": sorted(pending_sync),
        "approval": sorted(pending_approval.items()),
        "async": sorted(async_candidates),
    }
    encoded = json.dumps(identity, sort_keys=True, separators=(",", ":")).encode()
    value = int.from_bytes(hashlib.sha256(encoded).digest()[:4], "little")
    return value or 1


def pending_reminders(thread_id, sync_calls, async_ids, sync_summaries, async_summaries,
                      approvals=None, unidentified_approvals=None):
    """每个待答项独立编号；去掉其他问题不改变保留项 ID，已读由 Mac 按该 ID 保存。"""
    entries = [(7, "approval:" + key, ("等待审批：" + tool)[:160])
               for key, tool in sorted((approvals or {}).items())]
    entries += [(7, "unidentified:" + tool + ":" + stamp, ("审批关联未确认：" + tool)[:160])
                for tool, stamp in sorted((unidentified_approvals or {}).items())]
    entries += [(3, "sync:" + key, sync_summaries.get(key)) for key in sorted(sync_calls)]
    entries += [(3, "async:" + key, async_summaries.get(key)) for key in sorted(async_ids)]
    if len(entries) > 64:
        raise ValueError("待处理提醒超过 64 项，无法完整同步")
    reminders = []
    used_ids = set()
    for state, key, summary in entries:
        identifier = stable_reminder_id(state, thread_id, None, {key}, {}, set())
        if identifier in used_ids:
            raise ValueError("提醒标签冲突，无法安全去重")
        used_ids.add(identifier)
        reminders.append({"id": identifier, "summary": summary, "state": state})
    return reminders


def quota_snapshot(result):
    """保留 Codex 返回的全部可用额度窗口；不捏造窗口名称、重置时间或缺失百分比。"""
    buckets = result.get("rateLimitsByLimitId")
    if not isinstance(buckets, dict) or not isinstance(buckets.get("codex"), dict):
        raise ValueError("账户未返回 Codex 额度分类")
    windows = []
    bucket = buckets["codex"]
    for kind in ("individualLimit", "primary", "secondary"):
        window = bucket.get(kind)
        if window is None:
            continue
        if not isinstance(window, dict):
            raise ValueError(f"额度窗口 {kind} 格式无效")
        value = window.get("remainingPercent") if kind == "individualLimit" else window.get("usedPercent")
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not 0 <= value <= 100:
            raise ValueError(f"额度窗口 {kind} 百分比无效")
        remaining = value if kind == "individualLimit" else 100 - value
        windows.append({"kind": kind, "remaining_percent": round(remaining), "source": window.copy()})
    if not windows:
        raise ValueError("账户没有可用额度窗口")
    return windows


def refresh_metrics(shared, lock, root):
    """每分钟读取账户额度和本机 Token；失败时显示未知并报告原因。"""
    while True:
        quota = None
        tokens = None
        quota_windows = []
        token_date = tokens_updated_at = quota_updated_at = 0
        try:
            result = subprocess.run([sys.executable, str(root / "tools/probe_codex.py"), "--rate-limits-json"], cwd=root,
                                    capture_output=True, text=True, timeout=40, check=True)
            quota_windows = quota_snapshot(json.loads(result.stdout))
            quota = quota_windows[0]["remaining_percent"]
            quota_updated_at = int(time.time())
            if quota is None or not 0 <= quota <= 100:
                raise ValueError("额度窗口不可用或百分比无效")
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            print(f"额度读取失败: {error}", file=sys.stderr, flush=True)
        try:
            result = probe_local_usage.scan()
            if result["tokens"] >= 0xffffffff:
                raise ValueError("本机 Token 超出设备协议范围")
            tokens = result["tokens"]
            token_date = int(result["date"].replace("-", ""))
            tokens_updated_at = int(time.time())
        except (OSError, ValueError, RuntimeError) as error:
            print(f"本机 Token 读取失败: {error}", file=sys.stderr, flush=True)
        with lock:
            shared["quota_windows"] = quota_windows
            shared["quota"] = quota
            shared["tokens"] = tokens
            shared["token_date"] = token_date
            shared["tokens_updated_at"] = tokens_updated_at
            shared["quota_updated_at"] = quota_updated_at
        time.sleep(60)


def dated_token_metrics(metrics, now):
    """只发布上海当天的 Token 缓存，跨日采集未完成时原子失效数值、日期和更新时间。"""
    if now.tzinfo is None:
        raise ValueError("统计比较时间必须带时区")
    today = int(now.astimezone(probe_local_usage.ZoneInfo("Asia/Shanghai")).strftime("%Y%m%d"))
    if metrics["token_date"] != today:
        return {"tokens": None, "token_date": 0, "tokens_updated_at": 0}
    return {key: metrics[key] for key in ("tokens", "token_date", "tokens_updated_at")}


def main():
    """每秒汇总项目 hook 与异步输入记录，不把历史候选误判为当前等待。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--thread-id", required=True, help="要观察的 Codex 会话 UUID")
    parser.add_argument("--include-question-summaries", action="store_true", help="将已接受题目的简短标题经 stdout 提供给本机桥接")
    args = parser.parse_args()
    thread_id = str(uuid.UUID(args.thread_id))
    session_tag = stable_session_tag(thread_id)
    root = Path(__file__).resolve().parent.parent
    hooks_path = root / "runtime/hook-events.jsonl"
    hook_source = hooks_path.open(encoding="utf-8")
    hook_identity = hooks_path.stat()
    shared = {"quota": None, "tokens": None, "quota_windows": [], "token_date": 0, "tokens_updated_at": 0, "quota_updated_at": 0}
    lock = threading.Lock()
    threading.Thread(target=refresh_metrics, args=(shared, lock, root), daemon=True).start()
    async_candidates = AsyncCandidates()
    async_fingerprint = None
    async_snapshot = None
    previous = None
    last_sent = 0.0
    last_error = None
    state = SessionState()
    parent = os.getppid()
    while True:
        if os.getppid() != parent:
            raise RuntimeError("蓝牙程序已退出，停止 Codex 数据源")
        candidates = set()
        question_summary = None
        reminders = []
        try:
            hook_metadata = hooks_path.stat()
            if ((hook_metadata.st_dev, hook_metadata.st_ino) != (hook_identity.st_dev, hook_identity.st_ino)
                    or hook_metadata.st_size < hook_source.tell()):
                raise RuntimeError("hook 事件日志已替换或截断，请重新启动蓝牙桥接")
            while True:
                offset = hook_source.tell()
                line = hook_source.readline()
                if not line:
                    break
                if not line.endswith("\n"):
                    hook_source.seek(offset)
                    break
                event = json.loads(line)
                if event.get("session_id") == thread_id:
                    state.apply(event)
            current_fingerprint = probe_async_requests.fingerprint(thread_id)
            if current_fingerprint != async_fingerprint:
                async_snapshot = probe_async_requests.scan(thread_id, include_summaries=args.include_question_summaries)
                async_fingerprint = current_fingerprint
            candidates = set(async_snapshot["candidate_ids"])
            async_state = async_candidates.update(candidates, time.monotonic())
            if state.last_event_at:
                elapsed = (datetime.datetime.now(datetime.timezone.utc) - datetime.datetime.fromisoformat(state.last_event_at)).total_seconds()
            else:
                elapsed = float("inf")
            # 超过 90 秒没有可观察事件时，不声称任务仍处于真实工作状态。
            state_id = state_code(state.state, elapsed)
            if async_snapshot["unrecognized_reply_encodings"]:
                state_id = 6
            elif async_state is not None:
                state_id = async_state
                if async_state == 3 and args.include_question_summaries:
                    now = time.monotonic()
                    active_ids = sorted(key for key, observed in async_candidates.observed_at.items()
                                        if 0 <= now - observed <= 90)
                    if active_ids:
                        question_summary = async_snapshot["question_summaries"][active_ids[0]]
            elif state_id == 3 and args.include_question_summaries:
                # 只展示 Hook 明确仍在等待的同步调用，不能由历史调用记录推断等待状态。
                matching = sorted(state.pending_sync & async_snapshot["synchronous_summaries"].keys())
                if matching:
                    question_summary = async_snapshot["synchronous_summaries"][matching[0]]
            if state_id in (3, 7):
                active_ids = {key for key, observed in async_candidates.observed_at.items()
                              if 0 <= time.monotonic() - observed <= 90}
                reminders = pending_reminders(thread_id, state.pending_sync if 0 <= elapsed <= 90 else set(),
                    active_ids, async_snapshot.get("synchronous_summaries", {}),
                    async_snapshot.get("question_summaries", {}),
                    state.pending_approval if 0 <= elapsed <= 90 else {},
                    state.unidentified_approval_tools if 0 <= elapsed <= 90 else {})
                if reminders:
                    question_summary = reminders[0]["summary"]
        except (OSError, ValueError, KeyError, RuntimeError, sqlite3.Error) as error:
            message = str(error)
            if message != last_error:
                print(f"会话状态读取失败: {message}", file=sys.stderr, flush=True)
            last_error = message
            state_id = 6
        else:
            last_error = None
        reminder_id = stable_reminder_id(state_id, state.turn_id, state.last_event_at,
                                         state.pending_sync, {**state.pending_approval,
                                             **{"unidentified:" + tool: stamp for tool, stamp in state.unidentified_approval_tools.items()}}, candidates)
        if reminders:
            reminder_id = reminders[0]["id"]
        with lock:
            current = {"state": state_id, "quota": shared["quota"],
                       **dated_token_metrics(shared, datetime.datetime.now(datetime.timezone.utc)),
                       "quota_updated_at": shared["quota_updated_at"],
                       "session_id": session_tag, "reminder_id": reminder_id,
                       "quota_windows": shared["quota_windows"], "question_summary": question_summary, "reminders": reminders}
        if current != previous or time.monotonic() - last_sent >= 5:
            print(json.dumps({**current, "updated_at": int(time.time())}), flush=True)
            previous = current
            last_sent = time.monotonic()
        time.sleep(1)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, KeyboardInterrupt) as error:
        if not isinstance(error, KeyboardInterrupt):
            print(f"BOX0 数据源退出: {error}", file=sys.stderr)
            sys.exit(1)
