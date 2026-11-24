"""验证 hook 状态转换和异步请求的未确认语义。

执行示例：python3 -m unittest discover -s tools -p 'test_*.py'
"""

import unittest

from observe_hook_status import SessionState


class HookStatusTests(unittest.TestCase):
    """覆盖输入前、回答后、中断和异步返回的状态。"""

    def event(self, kind, **fields):
        """构造没有聊天内容的事件。"""
        return {"hook_event_name": kind, "observed_at": "2026-11-23T00:00:00Z", **fields}

    def test_synchronous_input_lifecycle(self):
        """同步输入请求在收到匹配的结果前保持等待状态。"""
        state = SessionState()
        state.apply(self.event("UserPromptSubmit", turn_id="t"))
        state.apply(self.event("PreToolUse", turn_id="t", tool_name="request_user_input", tool_use_id="a"))
        self.assertEqual(state.state, "waiting_input")
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="request_user_input", tool_use_id="other"))
        self.assertEqual(state.state, "waiting_input")
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="request_user_input", tool_use_id="a"))
        self.assertEqual(state.state, "working")
        state.apply(self.event("Stop", turn_id="t"))
        self.assertEqual(state.state, "idle")

    def test_async_return_does_not_imply_answer(self):
        """异步工具返回不能被当作用户已经回答。"""
        state = SessionState()
        state.apply(self.event("UserPromptSubmit", turn_id="t"))
        state.apply(self.event("PreToolUse", turn_id="t", tool_name="request_user_input_async", tool_use_id="a"))
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="request_user_input_async", tool_use_id="a"))
        state.apply(self.event("Stop", turn_id="t"))
        self.assertEqual(state.snapshot()["unconfirmed_async_inputs"], 1)
        self.assertEqual(state.state, "idle")

    def test_stale_stop_cannot_close_current_turn(self):
        """旧轮次迟到的结束事件不能覆盖新轮次。"""
        state = SessionState()
        state.apply(self.event("UserPromptSubmit", turn_id="new"))
        current_time = state.last_event_at
        stale_stop = self.event("Stop", turn_id="old")
        stale_stop["observed_at"] = "2026-11-23T00:10:00Z"
        state.apply(stale_stop)
        self.assertEqual(state.state, "working")
        self.assertEqual(state.last_event_at, current_time)
        state.apply(self.event("Interrupt", turn_id="new"))
        self.assertEqual(state.state, "interrupted")

    def test_approval_request_is_cleared_by_matching_tool_completion(self):
        """权限请求保持等待，只有同调用同工具执行完成才恢复工作状态。"""
        state = SessionState()
        state.apply(self.event("UserPromptSubmit", turn_id="t"))
        state.apply(self.event("PermissionRequest", turn_id="t", tool_name="Bash", tool_use_id="a"))
        self.assertEqual(state.state, "waiting_approval")
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="apply_patch", tool_use_id="b"))
        self.assertEqual(state.state, "waiting_approval")
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="Bash", tool_use_id="a"))
        self.assertEqual(state.state, "working")
        self.assertEqual(state.snapshot()["pending_approvals"], 0)

    def test_concurrent_approvals_require_exact_call(self):
        """同名并发、重复事件及等待输入同时存在时不错误清除。"""
        state = SessionState()
        state.apply(self.event("UserPromptSubmit", turn_id="t"))
        for call in ("a", "a", "b"):
            state.apply(self.event("PermissionRequest", turn_id="t", tool_name="Bash", tool_use_id=call))
        self.assertEqual(state.snapshot()["pending_approvals"], 2)
        state.apply(self.event("PreToolUse", turn_id="t", tool_name="request_user_input", tool_use_id="q"))
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="Bash", tool_use_id="other"))
        self.assertEqual(state.state, "waiting_approval")
        for call in ("a", "b"):
            state.apply(self.event("PostToolUse", turn_id="t", tool_name="Bash", tool_use_id=call))
        self.assertEqual(state.state, "waiting_input")
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="request_user_input", tool_use_id="q"))
        self.assertEqual(state.state, "working")

    def test_unidentified_approval_cannot_be_cleared_by_same_tool(self):
        """缺少 ID 的审批不由同名完成猜测解决，直到明确轮次终止。"""
        state = SessionState()
        state.apply(self.event("UserPromptSubmit", turn_id="t"))
        state.apply(self.event("PermissionRequest", turn_id="t", tool_name="Bash"))
        state.apply(self.event("PostToolUse", turn_id="t", tool_name="Bash", tool_use_id="a"))
        self.assertEqual(state.state, "waiting_approval")
        self.assertEqual(state.snapshot()["unidentified_approval_tools"], 1)
        state.apply(self.event("Interrupt", turn_id="t"))
        self.assertEqual(state.snapshot()["unidentified_approval_tools"], 0)


if __name__ == "__main__":
    unittest.main()
