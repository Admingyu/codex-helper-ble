#!/usr/bin/env python3
"""从 Noto Sans CJK 生成设备所需 16×20 单色字模。

运行示例：python3 firmware/generate_font.py /private/tmp/box0-font/NotoSansCJKsc-Regular.otf
字体：https://github.com/notofonts/noto-cjk，遵循附带的 SIL OFL 许可证。
"""

import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont


def main():
    """生成固定字符集合，避免将完整大字体打包进固件。"""
    if len(sys.argv) != 2:
        raise ValueError("请提供 Noto Sans CJK 字体路径")
    font = ImageFont.truetype(sys.argv[1], 16)
    chars = sorted(set("调试禁声静音已开提示统计日期蓝牙配对码独立主次重置北京时间同步: 本轮离线空闲工作中需要输入已完成未确认已中断需要批准状态用量提醒剩余额度今日本机左右上下页面切键标记读仍待处理请在电脑确认CodexToken暂无--0123456789.%KMB连接等新任务正回答有效账户求醒关"))
    lines = ["/* 由 generate_font.py 生成；Noto Sans CJK，SIL OFL 1.1。 */",
             "#pragma once", "#include <stdint.h>",
             "/* 一个 16×20 单色字模，每行两个字节。 */",
             "typedef struct { uint32_t codepoint; uint8_t rows[40]; } box0_glyph_t;",
             "static const box0_glyph_t box0_glyphs[] = {"]
    for char in chars:
        image = Image.new("1", (16, 20), 0)
        draw = ImageDraw.Draw(image)
        box = draw.textbbox((0, 0), char, font=font)
        draw.text(((16 - (box[2] - box[0])) // 2 - box[0], (20 - (box[3] - box[1])) // 2 - box[1]), char, font=font, fill=1)
        rows = []
        for y in range(20):
            bits = sum((1 << (15 - x)) for x in range(16) if image.getpixel((x, y)))
            rows.extend((bits >> 8, bits & 0xff))
        lines.append("    {0x%04x, {%s}}," % (ord(char), ",".join(f"0x{x:02x}" for x in rows)))
    lines.extend(["};", ""])
    (Path(__file__).parent / "main" / "box0_font.h").write_text("\n".join(lines), encoding="utf-8")


if __name__ == "__main__":
    main()
