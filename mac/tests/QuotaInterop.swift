import Foundation

/// 生成额度、字幕、已读和来源时间消息，供固件 C 组包器做跨语言字节验证。
@main struct QuotaInterop {
    /// 编译示例见 tools/check_quota_interop.sh；stdout 以正文长度和消息 ID 标记每组分片。
    static func main() throws {
        let quota = try Box0QuotaMessage.encode([
            ["kind": "primary", "remaining_percent": 65, "source": ["resetsAt": 0x12345678, "windowDurationMins": 300]],
            ["kind": "secondary", "remaining_percent": 20, "source": ["windowDurationMins": 10080]],
        ])
        do {
            _ = try Box0QuotaMessage.fragments(quota, id: 42, maximumLength: 7)
            fatalError("Invalid MTU accepted")
        } catch Box0QuotaMessage.EncodingError.invalidLength {}
        for invalidPercent: Any in [true, -1, 101, 2.5, Double.nan] {
            do {
                _ = try Box0QuotaMessage.encode([["kind": "primary", "remaining_percent": invalidPercent, "source": [:]]])
                fatalError("Invalid percentage accepted")
            } catch Box0QuotaMessage.EncodingError.invalidWindow {}
        }

        let sessionID: UInt32 = 0x12345678
        let reminderID: UInt32 = 0x23456789
        let project = try Box0CaptionMessage.encode(text: "测试项目：BOX0", slot: 0,
            sessionID: sessionID, reminderID: 0)
        let title = try Box0CaptionMessage.encode(text: "鱼缸动画调试", slot: 1,
            sessionID: sessionID, reminderID: 0)
        let prompt = try Box0CaptionMessage.encode(text: "BLE 验证：请查看 Codex", slot: 1,
            sessionID: sessionID, reminderID: reminderID)
        var readState = Data([3, 1])
        for field in [sessionID, reminderID] {
            var little = field.littleEndian
            withUnsafeBytes(of: &little) { readState.append(contentsOf: $0) }
        }
        let provenance = Data([4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0])

        for (index, message) in [quota, project, title, prompt, readState, provenance].enumerated() {
            let identifier = UInt16(42 + index)
            var total = UInt16(message.count).littleEndian
            var littleIdentifier = identifier.littleEndian
            var header = Data()
            withUnsafeBytes(of: &total) { header.append(contentsOf: $0) }
            withUnsafeBytes(of: &littleIdentifier) { header.append(contentsOf: $0) }
            FileHandle.standardOutput.write(header)
            for fragment in try Box0QuotaMessage.fragments(message, id: identifier, maximumLength: 20) {
                precondition(fragment.count <= 20)
                FileHandle.standardOutput.write(Data([UInt8(fragment.count)]))
                FileHandle.standardOutput.write(fragment)
            }
        }
    }
}
