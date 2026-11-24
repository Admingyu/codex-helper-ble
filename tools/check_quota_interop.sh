#!/bin/bash
# 验证 Swift 编码和固件 C 组包的字节互通；执行：bash tools/check_quota_interop.sh
set -euo pipefail
project_dir="$(cd "$(dirname "$0")/.." && pwd)"
work_dir="$(mktemp -d /private/tmp/box0-interop.XXXXXX)"
trap 'rm -rf "$work_dir"' EXIT
xcrun swiftc -parse-as-library -module-cache-path "$project_dir/mac/.swift-cache" "$project_dir/mac/Box0QuotaMessage.swift" "$project_dir/mac/Box0CaptionMessage.swift" "$project_dir/mac/tests/QuotaInterop.swift" -framework AppKit -o "$work_dir/encode"
cc -std=c11 -Wall -Wextra -Werror -I"$project_dir/firmware/main" "$project_dir/firmware/main/box0_protocol.c" "$project_dir/firmware/tests/quota_interop_test.c" -o "$work_dir/decode"
"$work_dir/encode" | "$work_dir/decode"
