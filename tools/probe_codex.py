#!/usr/bin/env python3
"""只读探测独立 Codex app-server 的数据范围。

运行示例：python3 tools/probe_codex.py
只输出额度字段、每日统计日期和会话状态，不输出凭据、聊天内容或账户标识。
"""

import argparse
import json
import os
import selectors
import shutil
import subprocess
import sys
import time


def main():
    """连接独立 app-server，验证其能读取的数据及会话运行状态。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rate-limits-json", action="store_true", help="只读取额度并输出结构化 JSON")
    args = parser.parse_args()
    executable = shutil.which("codex")
    if executable is None:
        candidate = "/Applications/ChatGPT.app/Contents/Resources/codex-cli/CodexCLI.app/Contents/MacOS/codex"
        if not os.path.isfile(candidate):
            raise RuntimeError("未找到 Codex 可执行文件")
        executable = candidate
    process = subprocess.Popen(
        [executable, "app-server"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL, bufsize=0,
    )
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)

    pending = b""

    def request(request_id, method, params=None):
        """发送一条只读请求，等待对应响应并忽略无关通知。"""
        nonlocal pending
        payload = {"id": request_id, "method": method}
        if params is not None:
            payload["params"] = params
        process.stdin.write((json.dumps(payload) + "\n").encode())
        process.stdin.flush()
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            if b"\n" not in pending:
                if not selector.select(max(0, deadline - time.monotonic())):
                    break
                chunk = os.read(process.stdout.fileno(), 65536)
                if not chunk:
                    raise RuntimeError("app-server 已退出；请检查本地账户和运行权限")
                pending += chunk
                continue
            line, pending = pending.split(b"\n", 1)
            message = json.loads(line)
            if message.get("id") == request_id:
                if "error" in message:
                    raise RuntimeError(f"{method} 失败: {message['error'].get('message', '未知错误')}")
                return message.get("result", {})
        raise TimeoutError(f"{method} 等待响应超时")

    try:
        request(1, "initialize", {"clientInfo": {"name": "box0_probe", "title": "BOX0 probe", "version": "0.1"}, "capabilities": None})
        process.stdin.write(b'{"method":"initialized"}\n')
        process.stdin.flush()
        if args.rate_limits_json:
            # 后台采集只依赖额度接口；示例：python3 tools/probe_codex.py --rate-limits-json
            print(json.dumps(request(2, "account/rateLimits/read"), ensure_ascii=False))
            return
        results = {}
        failures = []
        for request_id, method, params in [
            (2, "account/rateLimits/read", None),
            (3, "account/usage/read", None),
            (4, "thread/list", {"limit": 50, "cwd": os.getcwd()}),
            (5, "hooks/list", {"cwds": [os.getcwd()]}),
        ]:
            try:
                results[method] = request(request_id, method, params)
            except (RuntimeError, TimeoutError) as error:
                print(f"{method}: {error}")
                failures.append(method)

        limits = results.get("account/rateLimits/read")
        if limits is not None:
            buckets = limits.get("rateLimitsByLimitId") or {}
            for name, bucket in buckets.items():
                print(f"额度 {name}: " + json.dumps({key: bucket.get(key) for key in ("primary", "secondary", "individualLimit")}, ensure_ascii=False))
            if not buckets:
                print("额度: 未返回额度分类")

        usage = results.get("account/usage/read")
        if usage is not None:
            daily = usage.get("dailyUsageBuckets")
            print("每日 Token: " + ("未返回" if daily is None else json.dumps(daily[-3:], ensure_ascii=False)))

        listed = results.get("thread/list")
        if listed is not None:
            threads = listed.get("data", [])
            counts = {}
            for thread in threads:
                status = thread.get("status", {})
                name = status.get("type", "unknown") if isinstance(status, dict) else str(status)
                counts[name] = counts.get(name, 0) + 1
            print(f"当前项目会话数: {len(threads)}; 独立服务看到的状态: {json.dumps(counts)}")
            print(f"还有下一页: {listed.get('nextCursor') is not None}")
        hook_result = results.get("hooks/list")
        if hook_result is not None:
            for entry in hook_result.get("data", []):
                print("项目 hooks: " + json.dumps([
                    {"event": hook.get("eventName"), "trust": hook.get("trustStatus"), "enabled": hook.get("enabled")}
                    for hook in entry.get("hooks", []) if hook.get("sourcePath", "").startswith(os.getcwd() + "/")
                ], ensure_ascii=False))
                for error in entry.get("errors", []):
                    print("hook 配置错误:", error.get("message", "未知错误"))
                    failures.append("hooks/list 配置错误")
        if failures:
            raise RuntimeError("部分只读请求失败: " + ", ".join(failures))
    finally:
        selector.close()
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, TimeoutError, json.JSONDecodeError) as error:
        print(f"探测失败: {error}", file=sys.stderr)
        sys.exit(1)
