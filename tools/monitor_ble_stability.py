#!/usr/bin/env python3
"""记录 BOX0 BLE 连续运行期间的链路和 Mac 进程 RSS。

完整验收示例：python3 tools/monitor_ble_stability.py --duration-hours 8 --interval-seconds 120
短时检查示例：python3 tools/monitor_ble_stability.py --duration-hours 0.003 --interval-seconds 2 --output /tmp/box0-stability-smoke.tsv
只读轮询 system_profiler 与 ps；不打开串口、不写设备、不记录 Codex 内容。
"""

import argparse
import datetime
import json
import subprocess
import time
from pathlib import Path


def collect_sample():
    """采集设备连接状态和观察/数据源进程 RSS；无法解析时明确报错。"""
    now = time.time()
    ps = subprocess.run(["ps", "-axo", "pid,rss,command"], capture_output=True,
                        text=True, timeout=20, check=True)
    bridge = []
    feed = []
    for line in ps.stdout.splitlines()[1:]:
        fields = line.strip().split(None, 2)
        if len(fields) != 3:
            continue
        pid, rss, command = fields
        if "/mac/BOX0Probe.app/Contents/MacOS/BOX0Probe --watch " in command:
            bridge.append((int(pid), int(rss)))
        elif "/tools/codex_feed.py --thread-id " in command:
            feed.append((int(pid), int(rss)))

    bluetooth = subprocess.run(["system_profiler", "SPBluetoothDataType"],
                               capture_output=True, text=True, timeout=30, check=True)
    start = bluetooth.stdout.find("Connected:")
    end = bluetooth.stdout.find("Not Connected:", start)
    if start < 0:
        raise RuntimeError("system_profiler 未返回 Connected 区段")
    connected_section = bluetooth.stdout[start:end if end >= 0 else None]
    if not bridge or not feed:
        raise RuntimeError("BOX0 桥接进程或数据源进程未运行")
    if len(bridge) != 1 or len(feed) != 1:
        raise RuntimeError("检测到多个 BOX0 桥接/数据源进程，无法唯一归因内存数据")

    return {
        "timestamp": datetime.datetime.fromtimestamp(now, datetime.timezone.utc).astimezone().isoformat(),
        "epoch": now,
        "ble_connected": "BOX0 Probe:" in connected_section,
        "bridge_pid": bridge[0][0],
        "bridge_rss_kb": bridge[0][1],
        "feed_pid": feed[0][0],
        "feed_rss_kb": feed[0][1],
    }


def main():
    """按固定间隔采样 8 小时或指定时长，并输出脱敏汇总。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--duration-hours", type=float, default=8.0)
    parser.add_argument("--interval-seconds", type=int, default=120)
    parser.add_argument("--output", type=Path,
                        default=Path("runtime") / f"box0-stability-{datetime.date.today():%Y%m%d}.tsv")
    args = parser.parse_args()
    if args.duration_hours <= 0 or args.interval_seconds < 1:
        raise ValueError("持续时长和采样间隔必须大于零")
    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    started = time.time()
    deadline = started + args.duration_hours * 3600
    keys = ("timestamp", "ble_connected", "bridge_pid", "bridge_rss_kb", "feed_pid", "feed_rss_kb")
    samples = []

    with output.open("w", encoding="utf-8") as log:
        log.write("\t".join(keys) + "\n")
        while True:
            sample = collect_sample()
            samples.append(sample)
            log.write("\t".join(str(sample[key]) for key in keys) + "\n")
            log.flush()
            remaining = deadline - time.time()
            if remaining <= 0:
                break
            time.sleep(min(args.interval_seconds, remaining))

    bridge_rss = [sample["bridge_rss_kb"] for sample in samples]
    feed_rss = [sample["feed_rss_kb"] for sample in samples]
    bridge_restarts = sum(a["bridge_pid"] != b["bridge_pid"] for a, b in zip(samples, samples[1:]))
    feed_restarts = sum(a["feed_pid"] != b["feed_pid"] for a, b in zip(samples, samples[1:]))
    print(json.dumps({
        "output": str(output),
        "samples": len(samples),
        "duration_seconds": round(samples[-1]["epoch"] - samples[0]["epoch"]),
        "disconnected_samples": sum(not sample["ble_connected"] for sample in samples),
        "bridge_rss_kb_min_max": [min(bridge_rss), max(bridge_rss)],
        "bridge_rss_kb_first_last_delta": bridge_rss[-1] - bridge_rss[0],
        "bridge_pid_changes": bridge_restarts,
        "feed_rss_kb_min_max": [min(feed_rss), max(feed_rss)],
        "feed_rss_kb_first_last_delta": feed_rss[-1] - feed_rss[0],
        "feed_pid_changes": feed_restarts,
    }, ensure_ascii=False))


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, subprocess.SubprocessError, ValueError) as error:
        raise SystemExit(f"BOX0 稳定性采样失败: {error}") from error
