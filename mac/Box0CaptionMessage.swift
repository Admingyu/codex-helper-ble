import AppKit

/// 渲染设备的一行任意语言字幕，避免把整套中文字库存入固件。
enum Box0CaptionMessage {
    /// 固定 208×16 像素；过长文字尾部省略。槽位 1 用提醒 ID 0 表示会话标题。
    static func encode(text: String, slot: UInt8, sessionID: UInt32, reminderID: UInt32) throws -> Data {
        guard slot < 2,
              let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 208, pixelsHigh: 16,
                bitsPerSample: 8, samplesPerPixel: 1, hasAlpha: false, isPlanar: false,
                colorSpaceName: .deviceWhite, bytesPerRow: 208, bitsPerPixel: 8),
              let context = NSGraphicsContext(bitmapImageRep: bitmap), let pixels = bitmap.bitmapData
        else { throw RenderingError.unavailable }
        NSGraphicsContext.saveGraphicsState()
        defer { NSGraphicsContext.restoreGraphicsState() }
        NSGraphicsContext.current = context
        NSColor.white.setFill()
        NSRect(x: 0, y: 0, width: 208, height: 16).fill()
        let paragraph = NSMutableParagraphStyle()
        paragraph.lineBreakMode = .byTruncatingTail
        paragraph.alignment = .center
        let line = text.replacingOccurrences(of: "\n", with: " ")
        (line as NSString).draw(in: NSRect(x: 0, y: 0, width: 208, height: 16), withAttributes: [
            .font: NSFont.systemFont(ofSize: 13), .foregroundColor: NSColor.black,
            .paragraphStyle: paragraph,
        ])
        context.flushGraphics()
        var message = Data([2, slot])
        for value in [sessionID, reminderID] {
            var little = value.littleEndian
            withUnsafeBytes(of: &little) { message.append(contentsOf: $0) }
        }
        for y in 0..<16 {
            for byteX in 0..<26 {
                var packed: UInt8 = 0
                for bit in 0..<8 where pixels[y * bitmap.bytesPerRow + byteX * 8 + bit] < 128 {
                    packed |= 0x80 >> bit
                }
                message.append(packed)
            }
        }
        return message
    }

    /// 位图上下文不可创建时显式失败，不返回空白成功。
    enum RenderingError: Error { case unavailable }
}
