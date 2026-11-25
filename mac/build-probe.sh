#!/bin/bash
# 编译 Mac 蓝牙测试应用；执行示例：bash mac/build-probe.sh
set -euo pipefail
task_dir="$(cd "$(dirname "$0")" && pwd)"
app_bundle="$task_dir/BOX0Probe.app"
mkdir -p "$app_bundle/Contents/MacOS" "$app_bundle/Contents/Resources"
cp "$task_dir/Info.plist" "$app_bundle/Contents/Info.plist"
printf 'APPL????' > "$app_bundle/Contents/PkgInfo"
mkdir -p "$task_dir/.swift-cache"
xcrun swiftc -parse-as-library -module-cache-path "$task_dir/.swift-cache" "$task_dir/Box0Probe.swift" "$task_dir/Box0QuotaMessage.swift" "$task_dir/Box0CaptionMessage.swift" "$task_dir/HookTail.swift" -o "$app_bundle/Contents/MacOS/BOX0Probe" -framework AppKit -framework CoreBluetooth -framework UserNotifications -framework ServiceManagement -lsqlite3
codesign --force --deep --sign - "$app_bundle"
