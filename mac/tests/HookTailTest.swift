import Foundation

/// 验证自动跟随只接受完整且带有效会话标识的事件行。
@main struct HookTailTest {
    /// 编译：xcrun swiftc -parse-as-library mac/HookTail.swift mac/tests/HookTailTest.swift -o /private/tmp/box0-hook-tail
    static func main() {
        let first = "11111111-1111-1111-1111-111111111111"
        let second = "22222222-2222-2222-2222-222222222222"
        let complete = """
        {"hook_event_name":"Stop","session_id":"\(first)"}
        {"hook_event_name":"UserPromptSubmit","session_id":"\(second)"}

        """
        let newest = HookTail.recentEvents(in: Data(complete.utf8))
        precondition(newest.map(\.threadID) == [second, first])
        precondition(newest.first?.kind == "UserPromptSubmit")

        // 末尾无换行代表仍在写入，不能当作完整事件。
        let partial = Data("{\"hook_event_name\":\"Stop\",\"session_id\":\"\(second)\"}".utf8)
        precondition(HookTail.recentEvents(in: partial).isEmpty)

        // 无标识、非法 UUID 或无效 JSON 的行不能驱动切换。
        let invalid = """
        {"hook_event_name":"Stop"}
        {"hook_event_name":"Stop","session_id":"not-a-uuid"}
        not-json
        {"hook_event_name":"Stop","session_id":"\(first)"}

        """
        precondition(HookTail.recentEvents(in: Data(invalid.utf8)).map(\.threadID) == [first])

        // 从文件中间截断的窗口只丢弃不完整的首行，后续完整事件仍可用。
        let cut = Data("略{\"hook_event_name\":\"Stop\",\"session_id\":\"\(second)\"}\n{\"hook_event_name\":\"Stop\",\"session_id\":\"\(first)\"}\n".utf8)
        precondition(HookTail.recentEvents(in: cut).map(\.threadID) == [first])

        // 增量读取只返回新追加的行；替换或截断时要求调用方重建基线。
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try! FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let url = directory.appendingPathComponent("hook-events.jsonl")
        let firstLine = "{\"hook_event_name\":\"Stop\",\"session_id\":\"\(first)\"}\n"
        let secondLine = "{\"hook_event_name\":\"UserPromptSubmit\",\"session_id\":\"\(second)\"}\n"
        try! Data(firstLine.utf8).write(to: url)
        var offset: UInt64 = 0
        var fileNumber: UInt64 = 0
        let initial = HookTail.newData(at: url, offset: &offset, fileNumber: &fileNumber, maxBytes: 1024)
        precondition(initial?.reset == true)
        precondition(initial.flatMap { HookTail.recentEvents(in: $0.data).map(\.threadID) } == [first])
        let writer = try! FileHandle(forWritingTo: url)
        writer.seekToEndOfFile()
        writer.write(Data(secondLine.utf8))
        try! writer.close()
        let appended = HookTail.newData(at: url, offset: &offset, fileNumber: &fileNumber, maxBytes: 1024)
        precondition(appended?.reset == false)
        precondition(appended.flatMap { HookTail.recentEvents(in: $0.data).map(\.threadID) } == [second])
        precondition(HookTail.newData(at: url, offset: &offset, fileNumber: &fileNumber, maxBytes: 1024) == nil)
        try! Data(firstLine.utf8).write(to: url)
        let truncated = HookTail.newData(at: url, offset: &offset, fileNumber: &fileNumber, maxBytes: 1024)
        precondition(truncated?.reset == true)
        precondition(truncated.flatMap { HookTail.recentEvents(in: $0.data).map(\.threadID) } == [first])

        print("HookTail 测试通过")
    }
}
