#!/usr/bin/env python3
"""验证 BOX0 BLE 连接、状态和扩展消息；流程不播放设备声音。

运行示例：python3 tools/check_ble_reconnect.py
扩展消息单次验证：python3 tools/check_ble_reconnect.py --content
要求先执行 bash mac/build-probe.sh，设备运行最新固件，并通过菜单栏完成首次配对。
测试用量和字幕为固定示例，不代表真实账户或 Codex 请求；内容模式会显示合成提醒并将其标记已读。
"""

import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    """默认连续十次验证状态链路；--content 单次核对字幕及提醒扩展正文。"""
    content_check = sys.argv[1:] == ["--content"]
    if sys.argv[1:] not in ([], ["--content"]):
        raise RuntimeError("用法：python3 tools/check_ble_reconnect.py [--content]")
    application = Path(__file__).resolve().parent.parent / "mac/BOX0Probe.app"
    attempts = range(1, 2) if content_check else range(1, 11)
    for attempt in attempts:
        with tempfile.TemporaryDirectory(prefix="box0-ble-") as directory:
            result_path = Path(directory) / "result.txt"
            timeout_seconds = 60 if content_check else 25
            try:
                result = subprocess.run(
                    ["/usr/bin/open", "-n", "-W", "--env", "BOX0_VERIFY_ONCE=1",
                     *( ["--env", "BOX0_VERIFY_CONTENT=1"] if content_check else []),
                     "--env", f"BOX0_VERIFY_RESULT={result_path}", str(application)],
                    capture_output=True, text=True, timeout=timeout_seconds, check=False,
                )
            except subprocess.TimeoutExpired as error:
                raise RuntimeError(f"第 {attempt} 次 BLE 验证超过 {timeout_seconds} 秒") from error
            if result.returncode != 0:
                detail = result.stderr.strip() or result.stdout.strip() or f"Launch Services 返回 {result.returncode}"
                raise RuntimeError(f"第 {attempt} 次 BLE 验证无法启动应用：{detail}")
            status = result_path.read_text(encoding="utf-8").strip() if result_path.exists() else ""
            if status != "ok":
                detail = status.removeprefix("failed: ") or result.stderr.strip() or result.stdout.strip()
                detail = detail or "应用退出前未回报验证结果"
                coverage = "字幕/来源/已读正文回读" if content_check else "状态、额度扩展回读和订阅"
                raise RuntimeError(f"第 {attempt} 次连接未完成{coverage}：{detail}")
            if content_check:
                print("BLE 内容验证成功：状态、额度、双字幕、来源时间、已读状态正文均已回读。", flush=True)
            else:
                print(f"蓝牙连接 {attempt}/10 成功", flush=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as error:
        print(f"蓝牙重连测试失败: {error}", file=sys.stderr)
        sys.exit(1)
