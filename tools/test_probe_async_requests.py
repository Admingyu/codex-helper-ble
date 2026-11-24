"""验证异步问题的跨文件匹配和隐私输出。

执行示例：python3 -m unittest discover -s tools -p 'test_*.py'
"""

import contextlib
import io
import json
import sqlite3
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import probe_async_requests


class AsyncRequestTests(unittest.TestCase):
    """通过隔离日志模拟问题创建与用户回答。"""

    def test_accepted_questions_and_answer_across_chunks(self):
        """跨文件匹配已接受请求和回答，不输出问题或答案。"""
        thread = "01234567-89ab-cdef-0123-456789abcdef"
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp) / ".codex"
            sessions = base / "sessions"
            sessions.mkdir(parents=True)
            first = sessions / f"rollout-2026-11-23-{thread}.jsonl"
            second = sessions / f"rollout-2026-11-23-{thread}_next.jsonl"
            request = {"type": "response_item", "payload": {"type": "function_call", "name": "request_user_input_async", "call_id": "call1", "arguments": json.dumps({"questions": [{"title": "private", "options": ["hidden-option"]}, {"title": "private " + "长" * 200, "options": ["hidden-option"]}]})}}
            accepted = {"type": "response_item", "payload": {"type": "function_call_output", "call_id": "call1", "output": '{"accepted":true}'}}
            question_id = json.dumps(["request_user_input_async", "call1", 0], separators=(",", ":"))
            reply = {"questionItemId": question_id, "question": "private", "answer": "secret"}
            answer = {"type": "response_item", "payload": {"type": "message", "role": "user", "content": [{"type": "input_text", "text": "<send_user_message_question_reply>" + json.dumps(reply) + "</send_user_message_question_reply>"}]}}
            first.write_text(json.dumps(request) + "\n" + json.dumps(accepted) + "\n")
            second.write_text(json.dumps(answer) + "\n")
            with contextlib.closing(sqlite3.connect(base / "state_5.sqlite")) as db, db:
                db.execute("CREATE TABLE threads (id TEXT, rollout_path TEXT)")
                db.execute("INSERT INTO threads VALUES (?, ?)", (thread, str(second)))
            with patch.object(Path, "home", return_value=Path(tmp)):
                before = probe_async_requests.fingerprint(thread)
                with second.open("a", encoding="utf-8") as source:
                    source.write(json.dumps({"type": "event_msg"}) + "\n")
                self.assertNotEqual(before, probe_async_requests.fingerprint(thread))
            with patch.object(Path, "home", return_value=Path(tmp)):
                summary_result = probe_async_requests.scan(thread, include_summaries=True)
            self.assertEqual(len(summary_result["question_summaries"]), 1)
            self.assertNotIn(question_id, summary_result["question_summaries"])
            summary_text = next(iter(summary_result["question_summaries"].values()))
            self.assertEqual(len(summary_text), 160)
            self.assertTrue(summary_text.startswith("private "))
            self.assertNotIn("hidden-option", json.dumps(summary_result))
            self.assertNotIn("secret", json.dumps(summary_result))
            output = io.StringIO()
            with patch.object(Path, "home", return_value=Path(tmp)), patch.object(sys, "argv", ["probe", "--thread-id", thread]), contextlib.redirect_stdout(output):
                probe_async_requests.main()
            result = json.loads(output.getvalue())
            self.assertNotIn("question_summaries", result)
            self.assertEqual(result["source_files"], 2)
            self.assertEqual(result["accepted_requests"], 1)
            self.assertEqual(result["unanswered_candidates"], 1)
            self.assertEqual(result["ui_status"], "unverified")
            self.assertNotIn("secret", output.getvalue())
            self.assertNotIn("private", output.getvalue())

    def test_synchronous_summary_requires_unfinished_call(self):
        """同步摘要按调用 ID 匹配，完成记录到达后移除，不复制选项和回答。"""
        thread = "01234567-89ab-cdef-0123-456789abcdef"
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp) / ".codex"
            sessions = base / "sessions"
            sessions.mkdir(parents=True)
            path = sessions / f"rollout-{thread}.jsonl"
            request = {"type": "response_item", "payload": {
                "type": "function_call", "name": "request_user_input", "call_id": "sync1",
                "arguments": json.dumps({"questions": [{"question": "选择  设备\n连接方式", "options": [{"label": "secret-option"}]}]})}}
            unrelated = {"type": "response_item", "payload": {"type": "function_call_output", "name": "exec", "output": "metadata-only"}}
            path.write_text(json.dumps(unrelated) + "\n" + json.dumps(request) + "\n")
            with contextlib.closing(sqlite3.connect(base / "state_5.sqlite")) as db, db:
                db.execute("CREATE TABLE threads (id TEXT, rollout_path TEXT)")
                db.execute("INSERT INTO threads VALUES (?, ?)", (thread, str(path)))
            with patch.object(Path, "home", return_value=Path(tmp)):
                snapshot = probe_async_requests.scan(thread, include_summaries=True)
                self.assertEqual(snapshot["synchronous_summaries"], {"sync1": "选择 设备 连接方式"})
                self.assertNotIn("secret-option", json.dumps(snapshot))
                self.assertNotIn("synchronous_summaries", probe_async_requests.scan(thread))
                with path.open("a") as output:
                    output.write(json.dumps({"type": "response_item", "payload": {
                        "type": "function_call_output", "call_id": "sync1", "output": "secret-answer"}}) + "\n")
                snapshot = probe_async_requests.scan(thread, include_summaries=True)
                self.assertEqual(snapshot["synchronous_summaries"], {})
                self.assertNotIn("secret-answer", json.dumps(snapshot))


if __name__ == "__main__":
    unittest.main()
