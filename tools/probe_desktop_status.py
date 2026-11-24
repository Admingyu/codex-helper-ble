#!/usr/bin/env python3
"""只读验证 Codex 桌面内部工具通道，输出状态数量，不输出聊天内容。

运行示例：python3 tools/probe_desktop_status.py
需要在 Codex 启动的任务环境中运行；该通道属于内部实现，可能变化。
"""

import json
import os
import socket
import struct
import sys
import uuid


def main():
    """查询桌面工具的会话列表和当前聊天状态。"""
    pipe = os.environ.get("CODEX_APP_TOOLS_PIPE_PATH")
    thread_id = os.environ.get("CODEX_THREAD_ID")
    if not pipe or not thread_id:
        raise RuntimeError("缺少 Codex 任务提供的应用通道或聊天标识")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
        client.settimeout(10)
        client.connect(pipe)

        def receive_exact(length):
            """读取指定长度的数据帧，连接断开时立即报错。"""
            chunks = bytearray()
            while len(chunks) < length:
                chunk = client.recv(length - len(chunks))
                if not chunk:
                    raise ConnectionError("Codex 应用通道已断开")
                chunks.extend(chunk)
            return bytes(chunks)

        def request(request_id, method, params):
            """按照桌面插件的长度前缀协议发起一次只读请求。"""
            payload = json.dumps({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params}).encode()
            client.sendall(struct.pack("<I", len(payload)) + payload)
            length = struct.unpack("<I", receive_exact(4))[0]
            if length > 8 * 1024 * 1024:
                raise ValueError("Codex 应用响应过大")
            response = json.loads(receive_exact(length))
            if response.get("id") != request_id or "error" in response:
                raise RuntimeError(f"Codex 应用请求失败: {response.get('error', '响应编号不匹配')}")
            return response["result"]

        catalog = request(1, "tools/list", {"threadStartKind": "all"})
        entry = next((tool for tool in catalog["tools"] if tool["name"] == "list_threads"), None)
        if entry is None:
            raise RuntimeError("应用通道没有提供 list_threads")
        response = request(2, "tools/call", {
            "namespace": entry["namespace"], "tool": "list_threads", "arguments": {"limit": 50},
            "threadId": thread_id, "turnId": f"box0-probe-{uuid.uuid4()}",
            "callId": f"box0-probe-{uuid.uuid4()}", "callerSource": "codex", "hostId": "local",
        })
        if not response.get("success"):
            raise RuntimeError("桌面应用拒绝了会话状态查询")
        content = response.get("contentItems", [])
        item = next((item for item in content if item.get("type") == "inputText"), None)
        if item is None:
            raise RuntimeError("桌面应用未返回文本结果")
        result = json.loads(item["text"])
        entries = result.get("pinnedThreads", []) + result.get("threads", [])
        counts = {}
        for entry in entries:
            status = entry.get("status", "unknown")
            counts[status] = counts.get(status, 0) + 1
        current = [entry.get("status", "unknown") for entry in entries if entry.get("id") == thread_id]
        print("当前聊天状态:", current[0] if current else "未出现在列表中")
        print("会话状态计数:", json.dumps(counts, ensure_ascii=False))


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, KeyError, json.JSONDecodeError) as error:
        print(f"桌面状态探测失败: {error}", file=sys.stderr)
        sys.exit(1)
