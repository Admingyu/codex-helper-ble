import Foundation

/// 解析本机 hook 事件日志末尾，供菜单栏自动跟随最近活跃聊天。
enum HookTail {
    /// 一条有效事件的元数据；不包含提示词、命令或聊天正文。
    struct Event {
        let threadID: String
        let kind: String?
    }

    /// 增量读取结果；`reset` 表示日志被替换或截断，调用方应重新建立基线。
    struct Slice {
        let data: Data
        let reset: Bool
    }

    /// 读取自上次调用后新增的字节。首次调用只取末尾窗口，避免历史事件触发切换。
    static func newData(at url: URL, offset: inout UInt64, fileNumber: inout UInt64,
                        maxBytes: Int = 128 * 1024) -> Slice? {
        guard let attributes = try? FileManager.default.attributesOfItem(atPath: url.path),
              let size = (attributes[.size] as? NSNumber)?.uint64Value,
              let number = (attributes[.systemFileNumber] as? NSNumber)?.uint64Value else { return nil }
        let limit = UInt64(max(1, maxBytes))
        var reset = false
        if number != fileNumber {
            fileNumber = number
            offset = 0
            reset = true
        }
        if size < offset {
            offset = 0
            reset = true
        }
        if offset == 0, size > limit { offset = size - limit }
        guard size > offset else { return nil }
        let start = max(offset, size > limit ? size - limit : 0)
        guard let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        do {
            try handle.seek(toOffset: start)
            guard let data = try handle.readToEnd() else { return nil }
            offset = size
            return Slice(data: data, reset: reset)
        } catch { return nil }
    }

    /// 从新到旧返回事件。日志末尾未写完的行会被忽略；窗口前缀截断的行按无效 JSON 跳过。
    static func recentEvents(in data: Data) -> [Event] {
        guard !data.isEmpty else { return [] }
        var bytes = [UInt8](data)
        if bytes.last != 0x0A {
            while let last = bytes.last, last != 0x0A { bytes.removeLast() }
        }
        guard !bytes.isEmpty else { return [] }
        let text = String(decoding: bytes, as: UTF8.self)
        var events: [Event] = []
        for line in text.split(separator: "\n", omittingEmptySubsequences: true).reversed() {
            guard let lineData = line.data(using: .utf8),
                  let object = try? JSONSerialization.jsonObject(with: lineData) as? [String: Any],
                  let identifier = object["session_id"] as? String,
                  UUID(uuidString: identifier) != nil else { continue }
            events.append(Event(threadID: identifier, kind: object["hook_event_name"] as? String))
        }
        return events
    }
}
