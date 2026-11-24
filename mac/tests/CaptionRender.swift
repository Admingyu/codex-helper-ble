import AppKit

/// 生成虚构字幕测试消息；执行方式见 tools/check_caption_render.sh。
@main struct CaptionRender {
    /// 核对线格式及非空文字确实产生像素，将消息保存供可视检查。
    static func main() throws {
        let texts = ["BOX0 · 中文项目助手", "请在 Codex 中查看并回答", "很长的项目名称会在这一行末尾自动省略以避免裁切"]
        for (index, text) in texts.enumerated() {
            let data = try Box0CaptionMessage.encode(text: text, slot: UInt8(index % 2),
                sessionID: 0x12345678, reminderID: 9)
            precondition(data.count == 426 && data[0] == 2 && data[2] == 0x78 && data[5] == 0x12)
            precondition(data.dropFirst(10).contains(where: { $0 != 0 }))
            try data.write(to: URL(fileURLWithPath: CommandLine.arguments[1]).appendingPathComponent("caption-\(index).bin"))
        }
    }
}
