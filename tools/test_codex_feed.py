"""验证异步候选的生命周期；运行：python3 -m unittest discover -s tools -p 'test_*.py'。"""

import unittest
import datetime

from codex_feed import AsyncCandidates, stable_reminder_id, stable_session_tag, state_code, quota_snapshot, pending_reminders, dated_token_metrics


class AsyncCandidatesTest(unittest.TestCase):
    """历史、实时和超时问题均不能被误判为空闲。"""

    def test_baseline_new_answer_and_timeout(self):
        """已有问题未知，新问题短暂提醒，超时未知，答复后移除。"""
        tracker = AsyncCandidates()
        self.assertEqual(tracker.update({"old"}, 0), 6)
        self.assertEqual(tracker.update({"old", "new"}, 1), 3)
        self.assertEqual(tracker.update({"old", "new"}, 91), 3)
        self.assertEqual(tracker.update({"old", "new"}, 92), 6)
        self.assertEqual(tracker.update({"old"}, 93), 6)
        self.assertIsNone(tracker.update(set(), 94))

    def test_reused_identifier_is_new_after_removal(self):
        """移除后再次出现的标识重新计时，旧时间不影响新问题。"""
        tracker = AsyncCandidates()
        self.assertIsNone(tracker.update(set(), 0))
        self.assertEqual(tracker.update({"id"}, 1), 3)
        self.assertIsNone(tracker.update(set(), 2))
        self.assertEqual(tracker.update({"id"}, 200), 3)


class StatusMappingTests(unittest.TestCase):
    """等待审批、明确中断和超期状态按设备协议映射。"""

    def test_approval_interrupt_and_stale_state(self):
        """审批提醒有独立编号，迟到事件不延长实时状态。"""
        self.assertEqual(state_code("waiting_approval", 1), 7)
        self.assertEqual(state_code("interrupted", 1), 5)
        self.assertEqual(state_code("working", 91), 6)


class ProtocolMetadataTests(unittest.TestCase):
    """协议标签只包含稳定标识，不需要向设备发送聊天 UUID 或正文。"""

    def test_session_tag_is_stable_and_scoped_to_thread(self):
        """同一会话在不同进程保持同一标签，其他会话得到不同标签。"""
        thread = "01234567-89ab-cdef-0123-456789abcdef"
        self.assertEqual(stable_session_tag(thread), stable_session_tag(thread))
        self.assertNotEqual(stable_session_tag(thread), stable_session_tag("11234567-89ab-cdef-0123-456789abcdef"))

    def test_reminder_id_is_stable_for_the_same_open_request(self):
        """同一输入请求的重连快照保持提醒 ID，解决后清零。"""
        args = (3, "turn", "2026-11-23T00:00:00Z", {"call"}, {}, set())
        reminder_id = stable_reminder_id(*args)
        self.assertNotEqual(reminder_id, 0)
        self.assertEqual(reminder_id, stable_reminder_id(*args))
        self.assertEqual(reminder_id, stable_reminder_id(3, "turn", "2026-11-23T00:01:00Z", {"call"}, {}, set()))
        self.assertNotEqual(reminder_id, stable_reminder_id(7, *args[1:]))
        self.assertEqual(stable_reminder_id(2, *args[1:]), 0)
        self.assertEqual(stable_reminder_id(7, "turn", "old", set(), {"call": "Bash"}, set()),
                         stable_reminder_id(7, "turn", "new", set(), {"call": "Bash"}, set()))


class QuotaWindowTests(unittest.TestCase):
    """额度多窗口、未知值和百分比范围的来源约束。"""

    def test_preserves_each_window_and_reset_fields(self):
        """主次窗口分别保留，重置时间原样留在来源字段。"""
        result = quota_snapshot({"rateLimitsByLimitId": {"codex": {
            "primary": {"usedPercent": 12.5, "resetsAt": 1795450000},
            "secondary": {"usedPercent": 70, "windowDurationMins": 10080},
        }}})
        self.assertEqual([window["kind"] for window in result], ["primary", "secondary"])
        self.assertEqual([window["remaining_percent"] for window in result], [88, 30])
        self.assertEqual(result[0]["source"]["resetsAt"], 1795450000)

    def test_individual_remaining_is_not_treated_as_used(self):
        """独立额度的 remainingPercent 已是剩余值，无需取补数。"""
        result = quota_snapshot({"rateLimitsByLimitId": {"codex": {
            "individualLimit": {"remainingPercent": 20}, "primary": None, "secondary": None,
        }}})
        self.assertEqual(result[0]["remaining_percent"], 20)

    def test_missing_or_invalid_values_raise(self):
        """缺失、布尔值、无穷数和范围错误不能伪装成有效百分比。"""
        for value in (None, True, float("nan"), float("inf"), -1, 101):
            with self.subTest(value=value), self.assertRaises(ValueError):
                quota_snapshot({"rateLimitsByLimitId": {"codex": {"primary": {"usedPercent": value}}}})
        with self.assertRaises(ValueError):
            quota_snapshot({"rateLimitsByLimitId": {"other": {}}})


class IndependentReminderTests(unittest.TestCase):
    """问题集合变化不能让保留项失去稳定标识。"""

    def test_ids_survive_other_questions_being_resolved(self):
        """移除其他题目后编号不变，同步和异步同名调用不混淆。"""
        both = pending_reminders("thread", {"a", "b"}, {"a"}, {"a": "同步题目"}, {"a": "异步题目"})
        self.assertEqual(len({item["id"] for item in both}), 3)
        remaining = pending_reminders("thread", {"b"}, set(), {}, {})
        self.assertEqual(remaining[0]["id"], both[1]["id"])
        self.assertIsNone(remaining[0]["summary"])
        self.assertEqual(both[0]["summary"], "同步题目")
        self.assertEqual(both[2]["summary"], "异步题目")
        self.assertNotEqual(both[0]["id"], pending_reminders("other", {"a"}, set(), {}, {})[0]["id"])

    def test_queue_overflow_is_explicit(self):
        """超过固定上限时显式失败，不丢弃问题后谎报完整同步。"""
        with self.assertRaises(ValueError):
            pending_reminders("thread", {str(i) for i in range(65)}, set(), {}, {})


class ApprovalReminderTests(unittest.TestCase):
    """审批与输入同池展示但保持独立 ID 和提醒类型。"""

    def test_approval_and_input_have_distinct_identity(self):
        """解决一个审批后输入身份保留，无 ID 审批明确标示关联不确定。"""
        reminders = pending_reminders("thread", {"same"}, set(), {"same": "问题"}, {},
                                      {"same": "Bash"}, {"other": "2026-11-24T00:00:00Z"})
        self.assertEqual([r["state"] for r in reminders], [7, 7, 3])
        self.assertEqual(len({r["id"] for r in reminders}), 3)
        self.assertIn("未确认", reminders[1]["summary"])
        self.assertEqual(reminders[2]["id"], pending_reminders("thread", {"same"}, set(), {}, {})[0]["id"])


class TokenDateTests(unittest.TestCase):
    """上海零点是 Token 缓存的失效边界，与主机默认时区无关。"""

    def test_midnight_expires_previous_day_as_one_unit(self):
        """零点前保留缓存，UTC 16 点进入次日后同时清除统计值及日期时间。"""
        metrics = {"tokens": 123, "token_date": 20261124, "tokens_updated_at": 10}
        before = datetime.datetime(2026, 11, 24, 15, 59, 59, tzinfo=datetime.timezone.utc)
        midnight = datetime.datetime(2026, 11, 24, 16, tzinfo=datetime.timezone.utc)
        self.assertEqual(dated_token_metrics(metrics, before), metrics)
        self.assertEqual(dated_token_metrics(metrics, midnight), {"tokens": None, "token_date": 0, "tokens_updated_at": 0})
        self.assertEqual(metrics["tokens"], 123)
        with self.assertRaises(ValueError):
            dated_token_metrics(metrics, datetime.datetime(2026, 11, 24))
