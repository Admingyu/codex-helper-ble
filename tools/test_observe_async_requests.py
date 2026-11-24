"""验证异步问题提取、去重与敏感字段隔离。

运行示例：python3 -m unittest discover -s tools -p 'test_*.py'
"""

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import observe_async_requests


class AsyncRequestTests(unittest.TestCase):
    """使用隔离日志检查异步事件的可观察结果。"""

    def test_observe_without_exposing_question(self):
        """相同请求只输出一次，不暴露问题、选项或答案。"""
        thread = "01a206fe-bb97-7483-9c8d-5123f33faffd"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            directory = root / ".codex" / "sessions" / "2026"
            directory.mkdir(parents=True)
            event = {"timestamp": "2026-11-23T06:01:40Z", "type": "event_msg",
                     "payload": {"type": "item_completed", "item": {"type": "AgentMessage", "id": "call-a",
                                 "delivery": "async", "questions": [{"title": "secret question", "options": ["private"]}]}}}
            (directory / f"rollout-test-{thread}.jsonl").write_text((json.dumps(event) + "\n") * 2)
            output = io.StringIO()
            with patch.object(Path, "home", return_value=root), patch.object(sys, "argv", ["probe", "--thread-id", thread]), contextlib.redirect_stdout(output):
                observe_async_requests.main()
            lines = output.getvalue().splitlines()
            self.assertEqual(len(lines), 1)
            result = json.loads(lines[0])
            self.assertEqual(result["event"], "async_input_observed")
            self.assertEqual(result["resolution"], "unknown")
            self.assertNotIn("secret question", lines[0])
            self.assertNotIn("private", lines[0])


if __name__ == "__main__":
    unittest.main()
