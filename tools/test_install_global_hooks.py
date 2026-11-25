"""验证用户级 hook 安装的内容、权限和幂等性。"""

import json
import stat
import tempfile
import unittest
from pathlib import Path

from install_global_hooks import (build_definition, copy_project_trust, install, status,
                                  trust_count, trusted_hashes)


class GlobalHooksInstallTest(unittest.TestCase):
    """安装只改命令路径并安全写入 ~/.codex/hooks.json。"""

    def setUp(self):
        """建立包含两个事件的临时项目模板和探测脚本。"""
        self.directory = tempfile.TemporaryDirectory()
        root = Path(self.directory.name)
        self.probe = root / "tools" / "hook_probe.py"
        self.probe.parent.mkdir(parents=True)
        self.probe.write_text("# probe\n", encoding="utf-8")
        self.template = root / "tools" / "hooks-probe.json"
        self.template.write_text(json.dumps({"hooks": {
            "UserPromptSubmit": [{"hooks": [{"type": "command", "command": "old", "timeout": 3}]}],
            "PreToolUse": [{"matcher": "request_user_input",
                            "hooks": [{"type": "command", "command": "old", "timeout": 3}]}],
        }}), encoding="utf-8")
        self.destination = root / "home" / ".codex" / "hooks.json"
        self.config = root / "home" / ".codex" / "config.toml"

    def tearDown(self):
        """删除临时目录。"""
        self.directory.cleanup()

    def test_command_is_rewritten_to_project_probe(self):
        """安装定义必须调用当前项目的只读探测脚本。"""
        definition = build_definition(self.template, self.probe)
        commands = [hook["command"] for groups in definition["hooks"].values()
                    for group in groups for hook in group["hooks"]]
        self.assertEqual(set(commands), {f"/usr/bin/python3 {self.probe}"})

    def test_install_is_private_and_idempotent(self):
        """首次写入 0600，第二次相同内容不重写。"""
        definition = build_definition(self.template, self.probe)
        self.assertTrue(install(definition, self.destination))
        self.assertEqual(stat.S_IMODE(self.destination.stat().st_mode), 0o600)
        self.assertFalse(install(definition, self.destination))

    def test_status_reports_installed_and_trusted(self):
        """信任项按用户级 hook 路径统计，其他路径不能冒充。"""
        definition = build_definition(self.template, self.probe)
        install(definition, self.destination)
        self.assertEqual(status(definition, self.destination, self.config)["trusted"], 0)
        self.config.parent.mkdir(parents=True, exist_ok=True)
        self.config.write_text(
            f'[hooks.state."{self.destination}:user_prompt_submit:0:0"]\ntrusted_hash = "sha256:x"\n'
            f'[hooks.state."/other/hooks.json:stop:0:0"]\ntrusted_hash = "sha256:y"\n',
            encoding="utf-8")
        self.assertEqual(trust_count(self.config, self.destination), 1)
        self.assertEqual(status(definition, self.destination, self.config)["trusted"], 1)

    def test_missing_probe_is_rejected(self):
        """探测脚本不存在时不能写入指向空路径的 hook。"""
        with self.assertRaises(ValueError):
            build_definition(self.template, self.probe.with_name("missing.py"))

    def test_project_trust_is_copied_to_user_level_path(self):
        """相同定义的项目信任可复用到用户级路径，并保留配置备份。"""
        source = Path("/project/.codex/hooks.json")
        self.config.parent.mkdir(parents=True, exist_ok=True)
        self.config.write_text(
            f'[hooks.state."{source}:user_prompt_submit:0:0"]\ntrusted_hash = "sha256:abc"\n'
            f'[hooks.state."{source}:stop:0:0"]\ntrusted_hash = "sha256:def"\n'
            f'[hooks.state."/other/hooks.json:stop:0:0"]\ntrusted_hash = "sha256:other"\n',
            encoding="utf-8")
        self.assertEqual(trusted_hashes(self.config, source),
                         {("user_prompt_submit", 0, 0): "sha256:abc", ("stop", 0, 0): "sha256:def"})
        self.assertEqual(copy_project_trust(self.config, source, self.destination), 2)
        self.assertEqual(trust_count(self.config, self.destination), 2)
        self.assertEqual(copy_project_trust(self.config, source, self.destination), 0)
        backups = list(self.config.parent.glob("config.toml.bak-box0-hooks-*"))
        self.assertEqual(len(backups), 1)
        self.assertEqual(stat.S_IMODE(backups[0].stat().st_mode), 0o600)

    def test_missing_project_trust_is_reported(self):
        """项目 hook 尚未信任时不能伪造 trusted_hash。"""
        self.config.parent.mkdir(parents=True, exist_ok=True)
        self.config.write_text("", encoding="utf-8")
        with self.assertRaises(ValueError):
            copy_project_trust(self.config, Path("/project/.codex/hooks.json"), self.destination)


if __name__ == "__main__":
    unittest.main()
