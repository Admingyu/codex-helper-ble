#!/usr/bin/env python3
"""只读检查一个 Codex 本地会话中的异步输入请求候选。

执行示例：python3 tools/probe_async_requests.py --thread-id 01234567-89ab-cdef-0123-456789abcdef
持续监听：python3 tools/probe_async_requests.py --thread-id 01234567-89ab-cdef-0123-456789abcdef --follow
只输出请求计数，不输出问题、答案、聊天内容或凭据。该日志格式属于内部实现。
"""

import argparse
from contextlib import closing
import json
import sqlite3
import sys
import time
import uuid
from pathlib import Path


def fingerprint(thread_id):
    """返回会话日志文件的只读版本签名，避免无变化时反复扫描历史。"""
    base = Path.home() / ".codex"
    with closing(sqlite3.connect(f"file:{base / 'state_5.sqlite'}?mode=ro", uri=True)) as database:
        row = database.execute("SELECT rollout_path FROM threads WHERE id = ?", (thread_id,)).fetchone()
    if not row or not row[0]:
        raise ValueError("找不到该会话的本地记录")
    paths = set()
    for directory in (base / "sessions", base / "archived_sessions"):
        if directory.exists():
            paths.update(directory.rglob(f"rollout-*{thread_id}*.jsonl"))
    if not paths or Path(row[0]) not in paths:
        raise ValueError("会话记录文件不完整或无法找到")
    versions = []
    for path in sorted(paths):
        metadata = path.stat()
        versions.append((str(path), metadata.st_dev, metadata.st_ino, metadata.st_size, metadata.st_mtime_ns))
    return tuple(versions)


def scan(thread_id, *, include_summaries=False):
    """匹配一个会话的已接受提问及回答，返回尚未匹配的候选标识。"""
    base = Path.home() / ".codex"
    with closing(sqlite3.connect(f"file:{base / 'state_5.sqlite'}?mode=ro", uri=True)) as database:
        row = database.execute("SELECT rollout_path FROM threads WHERE id = ?", (thread_id,)).fetchone()
    if not row or not row[0]:
        raise ValueError("找不到该会话的本地记录")

    requests = {}
    question_titles = {}
    synchronous_questions = {}
    completed_calls = set()
    accepted = set()
    answers = set()
    unrecognized_replies = 0
    # 同一聊天可能拆分成多个 JSONL；仅查看与该会话 UUID 匹配的文件。
    paths = set()
    for directory in (base / "sessions", base / "archived_sessions"):
        if directory.exists():
            paths.update(directory.rglob(f"rollout-*{thread_id}*.jsonl"))
    if not paths or Path(row[0]) not in paths:
        raise ValueError("会话记录文件不完整或无法找到")
    for path in sorted(paths):
        with path.open(encoding="utf-8") as source:
            for line in source:
                if not line.endswith("\n"):
                    raise ValueError("会话记录末尾尚未完整写入")
                event = json.loads(line)
                if event.get("type") != "response_item":
                    continue
                payload = event.get("payload", {})
                kind = payload.get("type")
                if kind == "function_call" and payload.get("name") == "request_user_input_async":
                    args_json = json.loads(payload["arguments"])
                    questions = args_json.get("questions")
                    if not isinstance(questions, list):
                        raise ValueError("异步输入请求的题目格式无效")
                    requests[payload["call_id"]] = len(questions)
                    if include_summaries:
                        for index, question in enumerate(questions):
                            if not isinstance(question, dict) or not isinstance(question.get("title"), str):
                                raise ValueError("异步题目缺少标题")
                            question_id = json.dumps(["request_user_input_async", payload["call_id"], index], separators=(",", ":"))
                            # 仅保留题目；不复制 options 或用户回答。限制长度，避免无界传输。
                            question_titles[question_id] = " ".join(question["title"].split())[:160]
                elif include_summaries and kind == "function_call" and payload.get("name") == "request_user_input":
                    arguments = json.loads(payload["arguments"])
                    questions = arguments.get("questions")
                    if not isinstance(questions, list):
                        raise ValueError("同步输入请求的题目格式无效")
                    texts = []
                    for question in questions:
                        if not isinstance(question, dict) or not isinstance(question.get("question"), str):
                            raise ValueError("同步题目缺少问题正文")
                        texts.append(" ".join(question["question"].split()))
                    synchronous_questions[payload["call_id"]] = "；".join(texts)[:160]
                elif kind == "function_call_output":
                    call_id = payload.get("call_id")
                    if not isinstance(call_id, str):
                        # 新格式普通工具结果不一定携带 call_id；它们不能解决输入请求。
                        if isinstance(payload.get("name"), str) and payload["name"] not in (
                                "request_user_input", "request_user_input_async"):
                            continue
                        raise ValueError("输入请求结果缺少可关联的调用标识")
                    completed_calls.add(call_id)
                    try:
                        output = json.loads(payload["output"])
                    except (json.JSONDecodeError, TypeError):
                        continue  # 被拒绝或参数错误的调用不是已创建的提醒。
                    if isinstance(output, dict) and output.get("accepted") is True:
                        accepted.add(payload["call_id"])
                elif kind == "message" and payload.get("role") == "user":
                    for part in payload.get("content", []):
                        text = part.get("text", "").strip() if isinstance(part, dict) else ""
                        begin = "<send_user_message_question_reply>"
                        finish = "</send_user_message_question_reply>"
                        if begin not in text:
                            continue
                        if not text.startswith(begin) or not text.endswith(finish):
                            unrecognized_replies += 1
                            continue
                        replies = json.loads(text[len(begin):-len(finish)])
                        if isinstance(replies, dict):
                            replies = [replies]
                        if not isinstance(replies, list):
                            raise ValueError("异步回答格式无效")
                        for reply in replies:
                            answers.add(reply["questionItemId"])
    pending = []
    for call_id in accepted & requests.keys():
        for index in range(requests[call_id]):
            question_id = json.dumps(["request_user_input_async", call_id, index], separators=(",", ":"))
            if question_id not in answers:
                pending.append(question_id)
    result = {"source_files": len(paths), "accepted_requests": len(accepted & requests.keys()),
            "unanswered_candidates": len(pending), "candidate_ids": sorted(pending),
            "recorded_answer_ids": len(answers), "unrecognized_reply_encodings": unrecognized_replies,
            "ui_status": "unverified"}
    if include_summaries:
        result["question_summaries"] = {key: question_titles[key] for key in sorted(pending)}
        result["synchronous_summaries"] = {key: text for key, text in synchronous_questions.items()
                                           if key not in completed_calls}
    return result


def main():
    """读取快照；持续监听时仅在候选问题或回答发生变化后输出。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--thread-id", required=True, help="需要检查的 Codex 会话 ID")
    parser.add_argument("--follow", action="store_true", help="持续监听请求和回答")
    args = parser.parse_args()
    thread_id = str(uuid.UUID(args.thread_id))
    previous = None
    while True:
        snapshot = scan(thread_id)
        if snapshot != previous:
            if args.follow and previous is not None:
                previous_ids = set(previous["candidate_ids"])
                current_ids = set(snapshot["candidate_ids"])
                snapshot["new_candidates"] = sorted(current_ids - previous_ids)
                snapshot["removed_candidates"] = sorted(previous_ids - current_ids)
            print(json.dumps(snapshot, ensure_ascii=False), flush=True)
            snapshot.pop("new_candidates", None)
            snapshot.pop("removed_candidates", None)
            previous = snapshot
        if not args.follow:
            break
        time.sleep(1)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, sqlite3.Error) as error:
        print(f"异步请求探测失败: {error}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        pass
