#!/usr/bin/env python3
"""把 BOX0 的 Codex hook 安装到用户级 ~/.codex/hooks.json。

安装只复制事件定义和只读探测命令，不记录聊天内容。Codex 仍需在 /hooks
中信任用户级 hook；未信任时不会执行，其他项目也不会产生状态事件。

执行示例：python3 tools/install_global_hooks.py
检查状态：python3 tools/install_global_hooks.py --check
"""

import argparse
import datetime
import json
import os
import re
import shutil
import sys
from pathlib import Path

DESCRIPTION = "BOX0 状态事件覆盖：用户级安装，只记录事件元数据，不记录提示词、命令或回答。"

EVENT_KEYS = {
    "UserPromptSubmit": "user_prompt_submit",
    "Stop": "stop",
    "Interrupt": "interrupt",
    "PermissionRequest": "permission_request",
    "PreToolUse": "pre_tool_use",
    "PostToolUse": "post_tool_use",
}
TRUST_SECTION = re.compile(r'^\[hooks\.state\."(?P<path>.+):(?P<event>[a-z_]+):(?P<group>\d+):(?P<index>\d+)"\]$')


def build_definition(template_path, probe_path):
    """从项目模板生成用户级定义，并把命令固定到当前项目路径。"""
    if not probe_path.is_file():
        raise ValueError(f"找不到 hook 探测脚本：{probe_path}")
    data = json.loads(template_path.read_text(encoding="utf-8"))
    hooks = data.get("hooks")
    if not isinstance(hooks, dict) or not hooks:
        raise ValueError("hook 配置缺少 hooks 对象")
    command = f"/usr/bin/python3 {probe_path}"
    for event, groups in hooks.items():
        if not isinstance(groups, list) or not groups:
            raise ValueError(f"{event} 的 hook 列表无效")
        for group in groups:
            if not isinstance(group, dict):
                raise ValueError(f"{event} 的 hook 分组无效")
            for hook in group.get("hooks", []):
                if not isinstance(hook, dict) or hook.get("type") != "command":
                    raise ValueError("只支持 command 类型 hook")
                hook["command"] = command
                if not isinstance(hook.get("timeout"), int) or hook["timeout"] <= 0:
                    raise ValueError(f"{event} 的 hook 超时无效")
    data["description"] = DESCRIPTION
    return data


def encode_definition(definition):
    """输出稳定 UTF-8 JSON；末尾保留换行，便于人工查看。"""
    return (json.dumps(definition, ensure_ascii=False, indent=2) + "\n").encode()


def install(definition, destination):
    """原子写入用户级 hook 配置；内容相同时不重写，返回是否发生变化。"""
    encoded = encode_definition(definition)
    destination.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    if destination.exists() and destination.read_bytes() == encoded:
        return False
    temporary = destination.with_name(destination.name + ".tmp")
    try:
        descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        try:
            if os.write(descriptor, encoded) != len(encoded):
                raise OSError("hook 配置写入不完整")
        finally:
            os.close(descriptor)
        os.replace(temporary, destination)
    finally:
        if temporary.exists():
            temporary.unlink()
    return True


def trust_count(config_path, hooks_path):
    """统计 Codex 已记录的信任项；按事件路径前缀匹配，不解析其余配置。"""
    if not config_path.exists():
        return 0
    marker = f'[hooks.state."{hooks_path}:'
    return sum(1 for line in config_path.read_text(encoding="utf-8").splitlines()
               if line.startswith(marker))


def trusted_hashes(config_path, hooks_path):
    """读取某个 hooks.json 已记录的 (事件, 组, 序号) → trusted_hash。"""
    if not config_path.exists():
        return {}
    hashes = {}
    pending = None
    for line in config_path.read_text(encoding="utf-8").splitlines():
        stripped = line.strip()
        if stripped.startswith("["):
            match = TRUST_SECTION.match(stripped)
            pending = None
            if match and match.group("path") == str(hooks_path):
                pending = (match.group("event"), int(match.group("group")), int(match.group("index")))
            continue
        if pending and stripped.startswith("trusted_hash"):
            value = stripped.split("=", 1)[1].strip().strip('"')
            if value:
                hashes[pending] = value
            pending = None
    return hashes


def copy_project_trust(config_path, source_hooks_path, global_hooks_path):
    """把项目已信任的相同定义复制到用户级路径。

    Codex 的 trusted_hash 按 hook 内容计算，同一命令、超时和匹配器可复用；
    桌面版 /hooks 目前没有写入信任的入口，复制项目信任可避免只能在 TUI 完成。
    """
    source = trusted_hashes(config_path, source_hooks_path)
    if not source:
        raise ValueError("未找到项目 hook 的已信任记录，请先在 Codex /hooks 中信任项目 hook")
    existing = trusted_hashes(config_path, global_hooks_path)
    missing = {key: value for key, value in source.items() if key not in existing}
    if not missing:
        return 0
    text = config_path.read_text(encoding="utf-8")
    stamp = datetime.datetime.now().strftime("%Y%m%d%H%M%S")
    backup = config_path.with_name(f"{config_path.name}.bak-box0-hooks-{stamp}")
    shutil.copy2(config_path, backup)
    os.chmod(backup, 0o600)
    block = [] if text.endswith("\n") else ["\n"]
    for (event, group, index), value in sorted(missing.items()):
        block.append(f'\n[hooks.state."{global_hooks_path}:{event}:{group}:{index}"]')
        block.append(f'trusted_hash = "{value}"')
    with config_path.open("a", encoding="utf-8") as target:
        target.write("\n".join(block) + "\n")
    return len(missing)


def status(definition, destination, config_path):
    """返回安装、内容和信任状态，供 --check 与测试复用。"""
    encoded = encode_definition(definition)
    installed = destination.exists() and destination.read_bytes() == encoded
    trusted = trust_count(config_path, destination)
    return {"installed": installed, "trusted": trusted}


def main():
    """安装用户级 hook 并报告仍需在 Codex 中完成的信任步骤。"""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="只检查安装和信任状态，不写文件")
    parser.add_argument("--trust", action="store_true",
                        help="复用项目已信任的相同 hook 定义，写入用户级 hooks.state")
    parser.add_argument("--home", type=Path, default=Path.home(), help=argparse.SUPPRESS)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    definition = build_definition(root / "tools" / "hooks-probe.json", root / "tools" / "hook_probe.py")
    destination = args.home / ".codex" / "hooks.json"
    config_path = args.home / ".codex" / "config.toml"
    if not args.check:
        changed = install(definition, destination)
        print(("已写入 " if changed else "已是当前配置 ") + str(destination))
        if args.trust:
            copied = copy_project_trust(config_path, root / ".codex" / "hooks.json", destination)
            print(f"已复用项目信任：{copied} 项" if copied else "项目信任已复制，无需重复写入")
    state = status(definition, destination, config_path)
    print(f"安装状态：{'已安装' if state['installed'] else '未安装'}；信任状态：{state['trusted']}/6")
    if state["trusted"] < 6:
        print("请在 Codex 中打开 /hooks 审核并信任 ~/.codex/hooks.json；"
              "未信任时其他项目的聊天不会产生状态事件。也可加 --trust 复用项目已信任的相同定义。")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as error:
        print(f"全局 Hook 安装失败: {error}", file=sys.stderr)
        sys.exit(1)
