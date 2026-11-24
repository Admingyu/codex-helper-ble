#!/usr/bin/env python3
"""检查本机 Codex 会话日志中的今日 Token 记录。

执行示例：python3 tools/probe_local_usage.py
只汇总本机可读取的会话文件，不读取或输出聊天内容。结果不能代表整个账户。
"""

import datetime
import json
import os
from pathlib import Path
from zoneinfo import ZoneInfo


def scan():
    """按上海时区统计本机当日用量；不完整记录直接报错。"""
    timezone = ZoneInfo("Asia/Shanghai")
    today = datetime.datetime.now(timezone).date()
    midnight = datetime.datetime.combine(today, datetime.time.min, timezone).timestamp()
    codex_dir = Path(os.environ.get("CODEX_HOME", str(Path.home() / ".codex")))
    records = {}
    file_count = 0
    bad_count = 0
    duplicate_count = 0
    for directory in (codex_dir / "sessions", codex_dir / "archived_sessions"):
        if not directory.exists():
            continue
        for path in directory.rglob("rollout-*.jsonl"):
            if path.stat().st_mtime < midnight:
                continue
            file_count += 1
            with path.open("rb") as source:
                for raw in source:
                    # 活跃日志的末尾可能正在写入；未完整落盘的内容不计入统计。
                    if not raw.endswith(b"\n"):
                        bad_count += 1
                        continue
                    try:
                        entry = json.loads(raw)
                        if entry.get("type") != "token_usage_record":
                            continue
                        moment = datetime.datetime.fromisoformat(entry["timestamp"].replace("Z", "+00:00"))
                        if moment.tzinfo is None:
                            raise ValueError("时间缺少时区")
                        if moment.astimezone(timezone).date() != today:
                            continue
                        payload = entry["payload"]
                        identity = payload["response_id"]
                        total = payload["usage"]["total_tokens"]
                        if not isinstance(identity, str) or not identity or type(total) is not int or total < 0:
                            raise ValueError("用量记录字段无效")
                        if identity in records:
                            duplicate_count += 1
                            if records[identity] != total:
                                raise ValueError("相同响应的用量不一致")
                        else:
                            records[identity] = total
                    except (json.JSONDecodeError, KeyError, TypeError, ValueError):
                        bad_count += 1
    if bad_count:
        raise RuntimeError("存在不完整或无效记录，统计不能视为完整")
    return {"date": str(today), "tokens": sum(records.values()), "responses": len(records),
            "files": file_count, "duplicates": duplicate_count}


def main():
    """打印本机统计及覆盖范围，不输出任何聊天内容。"""
    result = scan()
    print(f"统计日期: {result['date']} (Asia/Shanghai)")
    print(f"本机记录用量: {result['tokens']} tokens；响应数: {result['responses']}")
    print(f"检查的会话文件: {result['files']}；重复响应: {result['duplicates']}；不完整或无效记录: 0")
    print("范围: 仅本机可读日志；不包含未记录或其他设备上的用量。")


if __name__ == "__main__":
    main()
