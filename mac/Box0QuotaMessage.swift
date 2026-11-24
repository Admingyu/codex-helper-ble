import Foundation
import CoreFoundation

/// 将用量窗口元数据编码为固件扩展消息；所有字段仅用于展示。
enum Box0QuotaMessage {
    /// 校验来源字段并编码类型、百分比、重置时间与窗口分钟数；缺失时间用协议未知值 0。
    static func encode(_ windows: [[String: Any]]) throws -> Data {
        guard windows.count <= 3 else { throw EncodingError.invalidWindow }
        var result = Data([1, UInt8(windows.count)])
        var seen = Set<UInt8>()
        let kinds: [String: UInt8] = ["individualLimit": 0, "primary": 1, "secondary": 2]
        for window in windows {
            guard let name = window["kind"] as? String, let kind = kinds[name], seen.insert(kind).inserted,
                  let percentNumber = window["remaining_percent"] as? NSNumber,
                  CFGetTypeID(percentNumber) != CFBooleanGetTypeID(),
                  percentNumber.doubleValue.isFinite,
                  percentNumber.doubleValue.rounded(.towardZero) == percentNumber.doubleValue,
                  (0...100).contains(percentNumber.doubleValue),
                  let source = window["source"] as? [String: Any] else { throw EncodingError.invalidWindow }
            result.append(contentsOf: [kind, percentNumber.uint8Value])
            for key in ["resetsAt", "windowDurationMins"] {
                var value: UInt32 = 0
                if let raw = source[key], !(raw is NSNull) {
                    guard let number = raw as? NSNumber, CFGetTypeID(number) != CFBooleanGetTypeID(),
                          number.doubleValue.isFinite, number.doubleValue.rounded(.towardZero) == number.doubleValue,
                          number.doubleValue >= 0, number.doubleValue <= Double(UInt32.max) else { throw EncodingError.invalidWindow }
                    value = number.uint32Value
                }
                var little = value.littleEndian
                withUnsafeBytes(of: &little) { result.append(contentsOf: $0) }
            }
        }
        return result
    }

    /// 按实际 withResponse 写入上限拆片，头部 7 字节；示例默认 20 字节上限每片携带 13 字节。
    static func fragments(_ message: Data, id: UInt16, maximumLength: Int) throws -> [Data] {
        guard !message.isEmpty, message.count <= 512, maximumLength > 7 else { throw EncodingError.invalidLength }
        var fragments: [Data] = []
        for offset in stride(from: 0, to: message.count, by: maximumLength - 7) {
            var packet = Data([1])
            for field in [id, UInt16(message.count), UInt16(offset)] {
                var little = field.littleEndian
                withUnsafeBytes(of: &little) { packet.append(contentsOf: $0) }
            }
            packet.append(message.subdata(in: offset..<min(message.count, offset + maximumLength - 7)))
            fragments.append(packet)
        }
        return fragments
    }

    /// 来源字段无效或传输长度不足时显式失败。
    enum EncodingError: Error { case invalidWindow, invalidLength }
}
