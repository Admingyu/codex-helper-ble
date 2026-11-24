#!/bin/bash
# 编译并检查 Mac 实际字幕渲染；执行：bash tools/check_caption_render.sh /private/tmp/box0-captions
set -euo pipefail
project_dir="$(cd "$(dirname "$0")/.." && pwd)"
output_dir="${1:?请提供测试输出目录}"
mkdir -p "$output_dir"
xcrun swiftc -parse-as-library -module-cache-path "$project_dir/mac/.swift-cache" "$project_dir/mac/Box0CaptionMessage.swift" "$project_dir/mac/tests/CaptionRender.swift" -o "$output_dir/render"
"$output_dir/render" "$output_dir"
