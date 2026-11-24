"""验证本机 Token 汇总的日期筛选、去重与异常处理。

运行示例：python3 -m unittest discover -s tools -p 'test_*.py'
"""

import contextlib
import datetime
import io
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from zoneinfo import ZoneInfo

import probe_local_usage


class LocalUsageTests(unittest.TestCase):
    """用隔离的会话记录验证真实解析行为。"""

    def test_deduplicates_responses_and_excludes_previous_day(self):
        """同一响应只统计一次，前一天记录不计入当天。"""
        with tempfile.TemporaryDirectory() as directory:
            sessions = Path(directory) / "sessions"
            sessions.mkdir()
            now = datetime.datetime.now(ZoneInfo("Asia/Shanghai"))
            previous = now - datetime.timedelta(days=1)
            records = [("one", 100, now), ("one", 100, now), ("two", 50, previous)]
            lines = [json.dumps({"timestamp": moment.isoformat(), "type": "token_usage_record", "payload": {"response_id": identity, "usage": {"total_tokens": total}}}) for identity, total, moment in records]
            (sessions / "rollout-sample.jsonl").write_text("\n".join(lines) + "\n")
            output = io.StringIO()
            with patch.object(probe_local_usage.os.environ, "get", return_value=directory), contextlib.redirect_stdout(output):
                probe_local_usage.main()
            self.assertIn("本机记录用量: 100 tokens；响应数: 1", output.getvalue())
            self.assertIn("重复响应: 1；不完整或无效记录: 0", output.getvalue())

    def test_incomplete_record_is_reported(self):
        """未完整写入的日志不能被报告成完整统计。"""
        with tempfile.TemporaryDirectory() as directory:
            sessions = Path(directory) / "sessions"
            sessions.mkdir()
            (sessions / "rollout-sample.jsonl").write_text('{"type":')
            with patch.object(probe_local_usage.os.environ, "get", return_value=directory), contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(RuntimeError, "统计不能视为完整"):
                    probe_local_usage.main()


if __name__ == "__main__":
    unittest.main()
