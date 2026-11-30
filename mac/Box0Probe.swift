// BOX0 菜单栏助手和 BLE 联通程序。
// 编译与打开示例：bash mac/build-probe.sh && open mac/BOX0Probe.app
import AppKit
import CoreBluetooth
import Foundation
import SQLite3
import ServiceManagement
import UserNotifications

/// Swift 侧没有导出 SQLITE_TRANSIENT，绑定文本时显式复制参数。
private let sqliteTransient = unsafeBitCast(-1, to: sqlite3_destructor_type.self)

/// 管理菜单栏、蓝牙连接、状态同步和当前 Codex 会话观察。
final class Box0Probe: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate, NSMenuDelegate {
    private let serviceID = CBUUID(string: "D9E80001-A5F5-4E3A-A98A-45D594827BB0")
    private let stateID = CBUUID(string: "D9E80002-A5F5-4E3A-A98A-45D594827BB0")
    private let buttonID = CBUUID(string: "D9E80003-A5F5-4E3A-A98A-45D594827BB0")
    private let extensionID = CBUUID(string: "D9E80004-A5F5-4E3A-A98A-45D594827BB0")
    private let menuEnabled: Bool
    private let verifyOnce: Bool
    /// 单次内容验证会发送合成字幕、来源时间和已读回执，并要求全部正文读回。
    private let verifyContent: Bool
    private var payload: Data
    private var sequence: UInt8 = 0
    private var currentSessionID: UInt32 = 0
    private var currentReminderID: UInt32 = 0
    // 缓存有效快照供已读后切换下一条；仅驻留内存，不写入日志。
    private var latestFeedLine: Data?
    private var activeReminderIDs: [UInt32] = []
    private var watchedCaption = UserDefaults.standard.string(forKey: "box0.threadCaption") ?? ""
    private var watchedTitle = ""
    private var nextTitleRefresh: TimeInterval = 0
    private var auxiliaryMessages: [Data?] = [nil, nil, nil, nil]
    private var confirmedAuxiliary: [Data?] = [nil, nil, nil, nil]
    private var captionKey = ""
    private var watchedThread: String?
    private var manager: CBCentralManager!
    private var statusItem: NSStatusItem!
    private var statusMenuItem: NSMenuItem!
    private var connectionMenuItem: NSMenuItem!
    private var retryPairingMenuItem: NSMenuItem?
    private var loginMenuItem: NSMenuItem!
    // CoreBluetooth 标识只用于记住本机选择，不代替 BLE 配对认证。
    private var selectedDeviceID = UserDefaults.standard.string(forKey: "box0.deviceID")
    private var discoveredDevices: [UUID: CBPeripheral] = [:]
    private var peripheral: CBPeripheral?
    private var stateCharacteristic: CBCharacteristic?
    private var extensionCharacteristic: CBCharacteristic?
    private var quotaMessage = Data([1, 0])
    private var confirmedQuotaMessage: Data?
    private var sendingExtensionMessage: Data?
    private var extensionFragments: [Data] = []
    private var extensionMessageID: UInt16 = 0
    private var buttonCharacteristic: CBCharacteristic?
    private var writeFinished = false
    private var notificationsEnabled = false
    private var authenticationStartedAt: Date?
    private var pairingRetryAvailable = false
    private var writeInFlight = false
    private var readInFlight = false
    private var reportedReady = false
    private var pendingWrite: Data?
    private var feed: Process?
    private var feedBuffer = Data()
    private var autoFollowEnabled: Bool
    private var autoFollowMenu: NSMenuItem?
    private var hookStatusMenuItem: NSMenuItem!
    private var autoFollowTimer: Timer?
    private var autoFollowPrimed = false
    private var hookReadOffset: UInt64 = 0
    private var hookFileNumber: UInt64 = 0
    private var selectingThread = false
    private var threadLookups: [String: (title: String, caption: String, observable: Bool)] = [:]
    private var notificationAuthorizationRequested = false
    private var lastReminderState: Int?
    private var lastReminderID: UInt32?
    private var acknowledgedReminderIDs = Set<UInt32>()
    private var latestFeedState: Int?
    private let verificationResultPath = ProcessInfo.processInfo.environment["BOX0_VERIFY_RESULT"]
    /// 单次内容验证使用固定且非零标识，保证固件可以校验提醒关联关系。
    static let verificationSessionID: UInt32 = 0x12345678
    static let verificationReminderID: UInt32 = 0x23456789

    /// 创建菜单栏应用并保持蓝牙管理器存活。
    init(payload: Data, watchedThread: String? = nil, menuEnabled: Bool,
         verifyOnce: Bool = false, verifyContent: Bool = false) {
        self.payload = payload
        self.watchedThread = watchedThread ?? (menuEnabled ? UserDefaults.standard.string(forKey: "box0.threadID") : nil)
        self.menuEnabled = menuEnabled
        self.verifyOnce = verifyOnce
        self.verifyContent = verifyContent
        // 单次测试实例（--watch）不自动切换聊天；菜单栏模式默认跟随最近活跃聊天。
        self.autoFollowEnabled = menuEnabled
            && (UserDefaults.standard.object(forKey: "box0.autoFollow") as? Bool ?? true)
        super.init()
        if menuEnabled { configureMenu() }
        manager = CBCentralManager(delegate: self, queue: nil)
        if verifyOnce {
            do {
                // 确定性测试用量；22 字节正文在测试模式强制按 20 字节上限分片。
                quotaMessage = try Box0QuotaMessage.encode([
                    ["kind": "primary", "remaining_percent": 65,
                     "source": ["resetsAt": 0x12345678, "windowDurationMins": 300]],
                    ["kind": "secondary", "remaining_percent": 20,
                     "source": ["windowDurationMins": 10080]],
                ])
            } catch { fail("无法编码 BLE 验证用量。") }
            if verifyContent {
                do {
                    auxiliaryMessages = [
                        try Box0CaptionMessage.encode(text: "测试项目：BOX0", slot: 0,
                            sessionID: Self.verificationSessionID, reminderID: 0),
                        try Box0CaptionMessage.encode(text: "BLE 验证：请查看 Codex", slot: 1,
                            sessionID: Self.verificationSessionID, reminderID: Self.verificationReminderID),
                        Self.readStateMessage(isRead: true, sessionID: Self.verificationSessionID,
                            reminderID: Self.verificationReminderID),
                        Data([4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]),
                    ]
                } catch { fail("无法渲染 BLE 验证字幕。") }
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + (verifyContent ? 60 : 20)) {
                let seconds = verifyContent ? 60 : 20
                self.fail("\(seconds) 秒内未完成预期 BLE 验证；首次配对请先通过菜单栏完成。")
            }
        }
    }

    /// 编码与当前验证快照关联的已读状态；示例：readStateMessage(isRead: true, sessionID: 1, reminderID: 2)。
    private static func readStateMessage(isRead: Bool, sessionID: UInt32, reminderID: UInt32) -> Data {
        var message = Data([3, isRead ? 1 : 0])
        for field in [sessionID, reminderID] {
            var little = field.littleEndian
            withUnsafeBytes(of: &little) { message.append(contentsOf: $0) }
        }
        return message
    }

    /// 编码协议 v1 的 20 字节快照；固定长度适配 BLE 默认 20 字节写入上限。
    static func encodeSnapshot(sequence: UInt8, state: UInt8, quota: UInt8, tokens: UInt32,
                               updatedAt: UInt32, sessionID: UInt32, reminderID: UInt32) -> Data {
        var data = Data([1, sequence, state, quota])
        for value in [tokens, updatedAt, sessionID, reminderID] {
            var littleEndianValue = value.littleEndian
            withUnsafeBytes(of: &littleEndianValue) { data.append(contentsOf: $0) }
        }
        return data
    }

    /// 从快照指定偏移读取小端 32 位字段；调用前须先验证完整包长。
    private static func readUInt32LE(_ data: Data, at offset: Int) -> UInt32 {
        UInt32(data[offset]) | (UInt32(data[offset + 1]) << 8)
            | (UInt32(data[offset + 2]) << 16) | (UInt32(data[offset + 3]) << 24)
    }

    /// 创建 Finder 可启动的菜单栏入口，可选择或停止观察一个会话。
    private func configureMenu() {
        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        statusItem.button?.title = "BOX0"
        let menu = NSMenu()
        menu.delegate = self
        statusMenuItem = NSMenuItem(title: "Codex：尚未观察", action: nil, keyEquivalent: "")
        statusMenuItem.isEnabled = false
        connectionMenuItem = NSMenuItem(title: "蓝牙：正在启动", action: nil, keyEquivalent: "")
        connectionMenuItem.isEnabled = false
        menu.addItem(connectionMenuItem)
        menu.addItem(statusMenuItem)
        menu.addItem(NSMenuItem.separator())
        let device = NSMenuItem(title: "选择 BOX0 设备…", action: #selector(selectDevice), keyEquivalent: "")
        device.target = self
        menu.addItem(device)
        let retryPairing = NSMenuItem(title: "重试蓝牙配对", action: #selector(retryPairing), keyEquivalent: "")
        retryPairing.target = self
        retryPairing.isEnabled = false
        retryPairingMenuItem = retryPairing
        menu.addItem(retryPairing)
        let forget = NSMenuItem(title: "断开并忘记设备", action: #selector(forgetDevice), keyEquivalent: "")
        forget.target = self
        menu.addItem(forget)
        let select = NSMenuItem(title: "选择 Codex 会话…", action: #selector(selectThread), keyEquivalent: "")
        select.target = self
        menu.addItem(select)
        let auto = NSMenuItem(title: "自动跟随最近活跃聊天", action: #selector(toggleAutoFollow), keyEquivalent: "")
        auto.target = self
        auto.state = autoFollowEnabled ? .on : .off
        autoFollowMenu = auto
        menu.addItem(auto)
        let hookStatus = NSMenuItem(title: "全局 Hook：检查中", action: nil, keyEquivalent: "")
        hookStatus.isEnabled = false
        hookStatusMenuItem = hookStatus
        menu.addItem(hookStatus)
        let stop = NSMenuItem(title: "停止观察", action: #selector(stopWatching), keyEquivalent: "")
        stop.target = self
        menu.addItem(stop)
        let nextReminder = NSMenuItem(title: "下一条待处理提醒", action: #selector(nextReminder), keyEquivalent: "")
        nextReminder.target = self
        menu.addItem(nextReminder)
        menu.addItem(NSMenuItem.separator())
        loginMenuItem = NSMenuItem(title: "登录时启动", action: #selector(toggleLoginStartup), keyEquivalent: "")
        loginMenuItem.target = self
        menu.addItem(loginMenuItem)
        let quit = NSMenuItem(title: "退出 BOX0", action: #selector(quit), keyEquivalent: "q")
        quit.target = self
        menu.addItem(quit)
        statusItem.menu = menu
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in self?.pollAutoFollow() }
        RunLoop.main.add(timer, forMode: .common)
        autoFollowTimer = timer
    }

    /// 菜单打开时读取系统真实注册状态，不把本地偏好当作已启用。
    func menuWillOpen(_ menu: NSMenu) {
        autoFollowMenu?.state = autoFollowEnabled ? .on : .off
        updateHookStatus()
        if #available(macOS 13.0, *) {
            switch SMAppService.mainApp.status {
            case .enabled:
                loginMenuItem.state = .on
                loginMenuItem.title = "登录时启动"
            case .requiresApproval:
                loginMenuItem.state = .mixed
                loginMenuItem.title = "登录时启动（等待系统批准）"
            case .notRegistered, .notFound:
                loginMenuItem.state = .off
                loginMenuItem.title = "登录时启动"
            @unknown default:
                loginMenuItem.state = .mixed
                loginMenuItem.title = "登录启动状态未知"
            }
        } else {
            loginMenuItem.isEnabled = false
            loginMenuItem.title = "登录启动需要 macOS 13 或更新版本"
        }
    }

    /// 仅响应用户点击注册或注销主应用；需要批准时打开系统登录项设置。
    @objc private func toggleLoginStartup() {
        guard #available(macOS 13.0, *) else { return }
        do {
            switch SMAppService.mainApp.status {
            case .enabled:
                try SMAppService.mainApp.unregister()
            case .requiresApproval:
                SMAppService.openSystemSettingsLoginItems()
            case .notRegistered, .notFound:
                try SMAppService.mainApp.register()
                if SMAppService.mainApp.status == .requiresApproval {
                    SMAppService.openSystemSettingsLoginItems()
                }
            @unknown default:
                setStatus("无法确认登录启动状态")
            }
        } catch {
            let alert = NSAlert()
            alert.messageText = "无法更改登录启动"
            alert.informativeText = error.localizedDescription
            alert.runModal()
        }
    }

    /// 显示扫描发现的设备；用户明确选择后保存本机 CoreBluetooth 标识。
    @objc private func selectDevice() {
        guard manager.state == .poweredOn else { setConnectionStatus("请先开启蓝牙并允许访问"); return }
        guard peripheral == nil else { setConnectionStatus("请先断开并忘记当前设备"); return }
        let candidates = discoveredDevices.values.sorted { $0.identifier.uuidString < $1.identifier.uuidString }
        guard !candidates.isEmpty else {
            setConnectionStatus("尚未发现设备，正在继续扫描")
            manager.scanForPeripherals(withServices: [serviceID])
            return
        }
        let alert = NSAlert()
        alert.messageText = "选择 BOX0 设备"
        alert.informativeText = "请选择桌面上的设备。设备标识用于重连，不代表已经配对认证。"
        let picker = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 380, height: 26))
        picker.addItems(withTitles: candidates.map { "\($0.name ?? "BOX0") · \($0.identifier.uuidString)" })
        alert.accessoryView = picker
        alert.addButton(withTitle: "连接")
        alert.addButton(withTitle: "取消")
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        let selected = candidates[picker.indexOfSelectedItem]
        selectedDeviceID = selected.identifier.uuidString
        UserDefaults.standard.set(selectedDeviceID, forKey: "box0.deviceID")
        pairingRetryAvailable = false
        retryPairingMenuItem?.isEnabled = false
        peripheral = selected
        selected.delegate = self
        manager.stopScan()
        manager.connect(selected)
        setConnectionStatus("正在连接所选设备")
    }

    /// 用户手动重试一次配对；认证失败后不自动弹出下一轮系统密码框。
    @objc private func retryPairing() {
        guard menuEnabled, pairingRetryAvailable, manager.state == .poweredOn else { return }
        pairingRetryAvailable = false
        retryPairingMenuItem?.isEnabled = false
        if let selectedDeviceID, let identifier = UUID(uuidString: selectedDeviceID),
           let selected = discoveredDevices[identifier] {
            peripheral = selected
            selected.delegate = self
            manager.stopScan()
            manager.connect(selected)
            setConnectionStatus("正在重试蓝牙配对")
        } else {
            setConnectionStatus("正在查找设备以重试配对")
            manager.scanForPeripherals(withServices: [serviceID])
        }
    }

    /// 清除自动重连目标并断开 BLE；不会清除 Codex 数据或设备内容。
    @objc private func forgetDevice() {
        selectedDeviceID = nil
        pairingRetryAvailable = false
        retryPairingMenuItem?.isEnabled = false
        UserDefaults.standard.removeObject(forKey: "box0.deviceID")
        discoveredDevices.removeAll()
        if let peripheral {
            manager.cancelPeripheralConnection(peripheral)
        } else if manager.state == .poweredOn {
            manager.scanForPeripherals(withServices: [serviceID])
        }
        setConnectionStatus("设备已忘记，请重新选择")
    }

    /// 从本机只读索引列出最近 50 个未归档聊天，选中的聊天才同步字幕。
    @objc private func selectThread() {
        let databaseURL = URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent(".codex/state_5.sqlite")
        var database: OpaquePointer?
        guard sqlite3_open_v2(databaseURL.path, &database, SQLITE_OPEN_READONLY, nil) == SQLITE_OK else {
            if let database { sqlite3_close(database) }
            setStatus("无法读取本机聊天索引")
            return
        }
        defer { sqlite3_close(database) }
        sqlite3_busy_timeout(database, 1000)
        var statement: OpaquePointer?
        let query = "SELECT id, title, cwd FROM threads WHERE archived = 0 ORDER BY updated_at DESC, id LIMIT 50"
        guard sqlite3_prepare_v2(database, query, -1, &statement, nil) == SQLITE_OK else {
            setStatus("聊天索引格式不兼容")
            return
        }
        defer { sqlite3_finalize(statement) }
        var choices: [(id: String, label: String, caption: String)] = []
        var result = sqlite3_step(statement)
        while result == SQLITE_ROW {
            guard let idBytes = sqlite3_column_text(statement, 0),
                  let titleBytes = sqlite3_column_text(statement, 1),
                  let cwdBytes = sqlite3_column_text(statement, 2) else {
                setStatus("聊天索引缺少必要字段")
                return
            }
            let id = String(cString: idBytes)
            guard UUID(uuidString: id) != nil else { setStatus("聊天索引包含无效标识"); return }
            let title = String(cString: titleBytes).replacingOccurrences(of: "\n", with: " ")
            let project = URL(fileURLWithPath: String(cString: cwdBytes)).lastPathComponent
            choices.append((id, "[\(project)] \(title.prefix(60)) · \(id.prefix(8))", "\(project) · \(title)"))
            result = sqlite3_step(statement)
        }
        guard result == SQLITE_DONE else { setStatus("读取聊天索引失败"); return }
        guard !choices.isEmpty else { setStatus("没有可选择的未归档聊天"); return }

        let alert = NSAlert()
        alert.messageText = "选择要显示的 Codex 聊天"
        alert.informativeText = "最近 50 个未归档聊天。仅加载并信任项目 Hook 的聊天可观察；状态过期时显示“未确认”。"
        alert.addButton(withTitle: "观察")
        alert.addButton(withTitle: "取消")
        let picker = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 560, height: 26))
        picker.addItems(withTitles: choices.map { $0.label })
        if let index = choices.firstIndex(where: { $0.id == watchedThread }) { picker.selectItem(at: index) }
        alert.accessoryView = picker
        selectingThread = true
        let response = alert.runModal()
        selectingThread = false
        guard response == .alertFirstButtonReturn else { return }
        let threadID = choices[picker.indexOfSelectedItem].id
        // 手动选择表示用户要固定观察这个聊天，自动跟随随之关闭。
        if autoFollowEnabled {
            autoFollowEnabled = false
            autoFollowMenu?.state = .off
            UserDefaults.standard.set(false, forKey: "box0.autoFollow")
        }
        if let previousThread = watchedThread, let previousReminder = lastReminderID {
            let identifier = "box0-\(previousThread)-\(previousReminder)"
            UNUserNotificationCenter.current().removePendingNotificationRequests(withIdentifiers: [identifier])
            UNUserNotificationCenter.current().removeDeliveredNotifications(withIdentifiers: [identifier])
        }
        lastReminderID = nil
        acknowledgedReminderIDs.removeAll()
        watchedCaption = choices[picker.indexOfSelectedItem].caption
        UserDefaults.standard.set(watchedCaption, forKey: "box0.threadCaption")
        captionKey = ""
        auxiliaryMessages = [nil, nil, nil, nil]
        watchedThread = threadID
        UserDefaults.standard.set(threadID, forKey: "box0.threadID")
        startFeed(threadID: threadID)
        setStatus("正在观察所选聊天")
    }

    /// 循环回看仍待处理的输入或审批提醒，已读项不会被当作已经回答而删除。
    @objc private func nextReminder() {
        guard (latestFeedState == 3 || latestFeedState == 7), !activeReminderIDs.isEmpty, let latestFeedLine else { setStatus("没有可切换的提醒"); return }
        let current = activeReminderIDs.firstIndex(of: currentReminderID) ?? -1
        currentReminderID = activeReminderIDs[(current + 1) % activeReminderIDs.count]
        receiveFeed(latestFeedLine)
    }

    /// 停止会话观察并将设备状态设为未确认，不影响 Codex 会话本身。
    @objc private func stopWatching() {
        // 主动停止时同时关闭自动跟随，否则下一轮事件会立刻恢复观察。
        autoFollowEnabled = false
        autoFollowMenu?.state = .off
        UserDefaults.standard.set(false, forKey: "box0.autoFollow")
        latestFeedLine = nil
        latestFeedState = nil
        activeReminderIDs = []
        watchedThread = nil
        watchedTitle = ""
        auxiliaryMessages = [nil, nil, nil, nil]
        captionKey = ""
        UserDefaults.standard.removeObject(forKey: "box0.threadCaption")
        UserDefaults.standard.removeObject(forKey: "box0.threadID")
        quotaMessage = Data([1, 0])
        if let process = feed {
            process.terminationHandler = nil
            process.terminate()
            feed = nil
        }
        pendingWrite = Self.encodeSnapshot(sequence: sequence, state: 6, quota: 255, tokens: UInt32.max,
                                            updatedAt: UInt32(Date().timeIntervalSince1970),
                                            sessionID: 0, reminderID: 0)
        writePending()
        setStatus("已停止观察")
    }

    /// 切换是否自动跟随最近一次用户提交提示的聊天；关闭后保留当前选择。
    @objc private func toggleAutoFollow() {
        autoFollowEnabled.toggle()
        autoFollowMenu?.state = autoFollowEnabled ? .on : .off
        UserDefaults.standard.set(autoFollowEnabled, forKey: "box0.autoFollow")
        if autoFollowEnabled {
            // 重新开启时立即接受最近一条事件，之后只跟随新的用户提示。
            autoFollowPrimed = false
            pollAutoFollow()
            setStatus("自动跟随已开启")
        } else {
            setStatus("自动跟随已关闭")
        }
    }

    /// 读取 hook 日志新增部分；首次接受最近事件，之后只在新一轮用户提示时切换聊天。
    private func pollAutoFollow() {
        guard menuEnabled, autoFollowEnabled, !selectingThread, let slice = newHookData() else { return }
        if slice.reset { autoFollowPrimed = false }
        let events = HookTail.recentEvents(in: slice.data)
        var candidate: (id: String, caption: String)?
        for event in events {
            if autoFollowPrimed && event.kind != "UserPromptSubmit" { continue }
            guard let lookup = lookupThread(event.threadID), lookup.observable else { continue }
            candidate = (event.threadID, lookup.caption)
            break
        }
        autoFollowPrimed = true
        guard let candidate, candidate.id != watchedThread else { return }
        followThread(candidate.id, caption: candidate.caption)
    }

    private func newHookData() -> HookTail.Slice? {
        HookTail.newData(at: projectRoot.appendingPathComponent("runtime/hook-events.jsonl"),
                         offset: &hookReadOffset, fileNumber: &hookFileNumber)
    }

    private var projectRoot: URL {
        Bundle.main.bundleURL.deletingLastPathComponent().deletingLastPathComponent()
    }

    /// 查询聊天的独立标题和项目字幕；刷新读取会从索引获取改名后的标题。
    private func lookupThread(_ id: String, refresh: Bool = false) -> (title: String, caption: String, observable: Bool)? {
        if !refresh, let cached = threadLookups[id] { return cached }
        let databaseURL = URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent(".codex/state_5.sqlite")
        var database: OpaquePointer?
        guard sqlite3_open_v2(databaseURL.path, &database, SQLITE_OPEN_READONLY, nil) == SQLITE_OK else {
            if let database { sqlite3_close(database) }
            return nil
        }
        defer { sqlite3_close(database) }
        sqlite3_busy_timeout(database, 500)
        var statement: OpaquePointer?
        defer { sqlite3_finalize(statement) }
        let query = "SELECT title, cwd, thread_source, archived FROM threads WHERE id = ?"
        guard sqlite3_prepare_v2(database, query, -1, &statement, nil) == SQLITE_OK else { return nil }
        sqlite3_bind_text(statement, 1, id, -1, sqliteTransient)
        guard sqlite3_step(statement) == SQLITE_ROW,
              let titleBytes = sqlite3_column_text(statement, 0),
              let cwdBytes = sqlite3_column_text(statement, 1) else { return nil }
        let title = String(cString: titleBytes).replacingOccurrences(of: "\n", with: " ")
        let cwd = String(cString: cwdBytes)
        let project = URL(fileURLWithPath: cwd).lastPathComponent
        let source = sqlite3_column_text(statement, 2).map { String(cString: $0) } ?? ""
        let archived = sqlite3_column_int(statement, 3) != 0
        // 临时目录里的测试会话不参与自动跟随，避免设备停留在验证任务上。
        let ephemeral = cwd.hasPrefix("/private/tmp/") || cwd.hasPrefix("/tmp/")
        let observable = !archived && !ephemeral && (source.isEmpty || source == "user")
        let lookup = (title: title, caption: "\(project) · \(title)", observable: observable)
        if threadLookups.count > 512 { threadLookups.removeAll() }
        threadLookups[id] = lookup
        return lookup
    }

    /// 切换数据源到指定聊天，并清理旧聊天的提醒状态。
    private func followThread(_ id: String, caption: String) {
        if let previous = watchedThread, let previousReminder = lastReminderID {
            let identifier = "box0-\(previous)-\(previousReminder)"
            UNUserNotificationCenter.current().removePendingNotificationRequests(withIdentifiers: [identifier])
            UNUserNotificationCenter.current().removeDeliveredNotifications(withIdentifiers: [identifier])
        }
        lastReminderID = nil
        lastReminderState = nil
        acknowledgedReminderIDs.removeAll()
        watchedThread = id
        watchedCaption = caption
        UserDefaults.standard.set(id, forKey: "box0.threadID")
        UserDefaults.standard.set(caption, forKey: "box0.threadCaption")
        captionKey = ""
        auxiliaryMessages = [nil, nil, nil, nil]
        currentSessionID = 0
        currentReminderID = 0
        startFeed(threadID: id)
        setStatus("自动跟随：\(caption)")
    }

    /// 显示用户级 hook 的安装与信任状态；信任由 Codex 的 /hooks 流程记录。
    private func updateHookStatus() {
        let globalHooks = URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent(".codex/hooks.json")
        guard FileManager.default.fileExists(atPath: globalHooks.path) else {
            hookStatusMenuItem.title = "全局 Hook：未安装"
            return
        }
        let configPath = URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent(".codex/config.toml")
        let config = (try? String(contentsOf: configPath, encoding: .utf8)) ?? ""
        let trusted = config.components(separatedBy: "\(globalHooks.path):").count - 1
        if trusted >= 6 {
            hookStatusMenuItem.title = "全局 Hook：已安装并信任"
        } else if trusted > 0 {
            hookStatusMenuItem.title = "全局 Hook：部分待信任（Codex /hooks）"
        } else {
            hookStatusMenuItem.title = "全局 Hook：待信任（Codex /hooks）"
        }
    }

    /// 退出菜单栏程序并结束其只读数据源进程。
    @objc private func quit() {
        // 正常退出保留用户选择，供下次登录启动；主动“停止观察”才清除该偏好。
        feed?.terminationHandler = nil
        feed?.terminate()
        if let peripheral { manager.cancelPeripheralConnection(peripheral) }
        NSApp.terminate(nil)
    }

    /// 更新菜单栏当前状态，避免将蓝牙连接和 Codex 状态混为一谈。
    private func setStatus(_ value: String) {
        statusMenuItem?.title = "Codex：\(value)"
    }

    /// 独立维护蓝牙链路状态，Codex 数据源更新不能覆盖连接故障提示。
    private func setConnectionStatus(_ value: String) {
        connectionMenuItem?.title = "蓝牙：\(value)"
    }

    /// 等待蓝牙可用，然后只扫描 BOX0 服务。
    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        switch central.state {
        case .poweredOn:
            print("蓝牙已开启，正在扫描 BOX0 Probe…")
            discoveredDevices.removeAll()
            setConnectionStatus(selectedDeviceID == nil && menuEnabled ? "扫描设备，请从菜单选择" : "寻找已选设备")
            central.scanForPeripherals(withServices: [serviceID])
        case .unauthorized:
            setConnectionStatus("蓝牙权限被拒绝")
            fail("蓝牙权限被拒绝，请在系统设置中允许 BOX0Probe 使用蓝牙。")
        case .poweredOff:
            print("蓝牙未开启，等待恢复。")
            setConnectionStatus("蓝牙关闭")
            peripheral = nil
            extensionCharacteristic = nil
            confirmedQuotaMessage = nil
            confirmedAuxiliary = [nil, nil, nil, nil]
            sendingExtensionMessage = nil
            extensionFragments.removeAll()
            stateCharacteristic = nil
            buttonCharacteristic = nil
            writeInFlight = false
            readInFlight = false
            writeFinished = false
            notificationsEnabled = false
            reportedReady = false
        case .unsupported:
            fail("本机不支持蓝牙低功耗。")
        case .resetting, .unknown:
            setConnectionStatus("蓝牙状态暂不可用")
        @unknown default:
            fail("蓝牙进入未知状态。")
        }
    }

    /// 发现指定名称的设备后建立连接。
    func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        let name = advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? peripheral.name
        guard name == "BOX0 Probe" else { return }
        discoveredDevices[peripheral.identifier] = peripheral
        guard self.peripheral == nil else { return }
        if menuEnabled && selectedDeviceID != peripheral.identifier.uuidString {
            // 尚未保存设备时自动连接唯一发现的 BOX0；更换设备仍走“断开并忘记设备”。
            guard selectedDeviceID == nil else { return }
            selectedDeviceID = peripheral.identifier.uuidString
            UserDefaults.standard.set(selectedDeviceID, forKey: "box0.deviceID")
            setConnectionStatus("已发现设备，正在自动连接")
        }
        self.peripheral = peripheral
        peripheral.delegate = self
        central.stopScan()
        print("已发现设备，正在连接。")
        setConnectionStatus("正在连接设备")
        central.connect(peripheral)
    }

    /// 连接后查询设备服务。
    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        print("蓝牙已连接，正在读取服务。")
        setConnectionStatus("蓝牙已连接")
        authenticationStartedAt = nil
        pairingRetryAvailable = false
        retryPairingMenuItem?.isEnabled = false
        peripheral.discoverServices([serviceID])
    }

    /// 连接失败时报告原因并继续扫描，避免把未知状态当作成功。
    func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        print("连接失败：\(error?.localizedDescription ?? "未知错误")，重新扫描。")
        setConnectionStatus("连接失败，重试扫描")
        self.peripheral = nil
        central.scanForPeripherals(withServices: [serviceID])
    }

    /// 断线后报告原因，测试程序不伪装为仍然连接。
    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        let pairingFailed = authenticationStartedAt != nil
        authenticationStartedAt = nil
        self.peripheral = nil
        extensionCharacteristic = nil
        confirmedQuotaMessage = nil
        confirmedAuxiliary = [nil, nil, nil, nil]
        sendingExtensionMessage = nil
        extensionFragments.removeAll()
        stateCharacteristic = nil
        buttonCharacteristic = nil
        writeInFlight = false
        readInFlight = false
        writeFinished = false
        notificationsEnabled = false
        reportedReady = false
        if pairingFailed {
            pairingRetryAvailable = true
            retryPairingMenuItem?.isEnabled = true
            print("配对未完成；已停止自动重连，请检查设备上的 000000 并从菜单手动重试。")
            setConnectionStatus("配对未完成，点击“重试蓝牙配对”")
            return
        }
        print("蓝牙已断开，等待重新连接。")
        setConnectionStatus("蓝牙断开，正在重连")
        if central.state == .poweredOn { central.scanForPeripherals(withServices: [serviceID]) }
    }

    /// 找到测试服务后查询状态与按键特征。
    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        if let error { fail("读取服务失败：\(error.localizedDescription)") }
        guard let service = peripheral.services?.first(where: { $0.uuid == serviceID }) else { fail("设备未提供测试服务。") }
        peripheral.discoverCharacteristics([stateID, buttonID, extensionID], for: service)
    }

    /// 订阅设备事件并以带响应的写入方式发送完整协议快照。
    func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        if let error { fail("读取特征失败：\(error.localizedDescription)") }
        stateCharacteristic = service.characteristics?.first(where: { $0.uuid == stateID })
        buttonCharacteristic = service.characteristics?.first(where: { $0.uuid == buttonID })
        extensionCharacteristic = service.characteristics?.first(where: { $0.uuid == extensionID })
        guard extensionCharacteristic != nil, stateCharacteristic != nil, let buttonCharacteristic else { fail("设备缺少 v1 状态、按键或额度扩展特征。") }
        peripheral.setNotifyValue(true, for: buttonCharacteristic)
        pendingWrite = pendingWrite ?? payload
        writePending()
        // 先按自动跟随选择聊天，再启动数据源；没有可跟随事件时保留已保存的选择。
        if autoFollowEnabled { pollAutoFollow() }
        if let watchedThread, feed == nil { startFeed(threadID: watchedThread) }
    }

    /// 仅当设备确认写入成功时报告状态发送成功。
    func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?) {
        if let error {
            let nsError = error as NSError
            if characteristic.uuid == stateID && nsError.domain == CBATTErrorDomain
                && (nsError.code == CBATTError.insufficientAuthentication.rawValue
                    || nsError.code == CBATTError.insufficientEncryption.rawValue) {
                let started = authenticationStartedAt ?? Date()
                authenticationStartedAt = started
                guard Date().timeIntervalSince(started) < 60 else { fail("认证配对超过 60 秒，请检查系统配对框。") }
                writeInFlight = false
                pendingWrite = pendingWrite ?? payload
                setConnectionStatus("等待认证配对，请查看设备配对码")
                print("正在等待认证配对；请在 Mac 系统提示中输入设备屏幕上的代码。")
                fflush(stdout)
                DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [weak self] in
                    guard let self, self.peripheral === peripheral, peripheral.state == .connected else { return }
                    self.writePending()
                }
                return
            }
            fail("状态写入失败：\(error.localizedDescription)")
        }
        authenticationStartedAt = nil
        pairingRetryAvailable = false
        retryPairingMenuItem?.isEnabled = false
        if characteristic.uuid == extensionID {
            if !extensionFragments.isEmpty {
                peripheral.writeValue(extensionFragments.removeFirst(), for: characteristic, type: .withResponse)
            } else {
                peripheral.readValue(for: characteristic)
            }
            return
        }
        guard characteristic.uuid == stateID else { return }
        writeInFlight = false
        readInFlight = true
        peripheral.readValue(for: characteristic)
    }

    /// 订阅成功后允许用户测试设备上的三颗按键。
    func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic, error: Error?) {
        if let error { fail("订阅按键失败：\(error.localizedDescription)") }
        guard characteristic.uuid == buttonID, characteristic.isNotifying else { return }
        notificationsEnabled = true
        peripheral.readValue(for: characteristic)
        reportReady()
    }

    /// 输出按钮编号，不输出设备内部数据。
    func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        if let error { fail("读取蓝牙数据失败：\(error.localizedDescription)") }
        guard let data = characteristic.value else { fail("设备未返回蓝牙数据。") }
        if characteristic.uuid == extensionID {
            guard let expected = sendingExtensionMessage, data == expected else { fail("扩展消息回读不一致。") }
            if expected[0] == 1 { confirmedQuotaMessage = expected }
            else if expected[0] == 2 { confirmedAuxiliary[Int(expected[1])] = expected }
            else if expected[0] == 3 { confirmedAuxiliary[2] = expected }
            else if expected[0] == 4 { confirmedAuxiliary[3] = expected }
            sendingExtensionMessage = nil
            reportReady()
            writePending()
            return
        }
        if characteristic.uuid == stateID {
            guard data.count == 20, data == payload else { fail("设备状态回读与发送快照不一致。") }
            readInFlight = false
            writeFinished = true
            let deviceQuota = data[3] == 255 ? "未知" : String(data[3]) + "%"
            let deviceTokens = Self.readUInt32LE(data, at: 4)
            let deviceTokenText = deviceTokens == UInt32.max ? "未知" : String(deviceTokens)
            print("设备回读一致：序号 \(data[1])、状态 \(data[2])、额度 \(deviceQuota)、本机 Token \(deviceTokenText)。")
            fflush(stdout)
            reportReady()
            writePending()
            return
        }
        guard characteristic.uuid == buttonID, data.count >= 3, data[0] == 1 else { fail("设备事件格式无效。") }
        if data[1] == 0, data.count == 7 { return }
        if data[1] == 2, data.count == 7 {
            let reminderID = Self.readUInt32LE(data, at: 3)
            acknowledgedReminderIDs.insert(reminderID)
            if let watchedThread {
                let identifier = "box0-\(watchedThread)-\(reminderID)"
                UNUserNotificationCenter.current().removePendingNotificationRequests(withIdentifiers: [identifier])
                UNUserNotificationCenter.current().removeDeliveredNotifications(withIdentifiers: [identifier])
            }
            setStatus("提醒已读")
            if let next = activeReminderIDs.first(where: { !acknowledgedReminderIDs.contains($0) }) {
                currentReminderID = next
            }
            if (latestFeedState == 3 || latestFeedState == 7), let latestFeedLine { receiveFeed(latestFeedLine) }
            print("设备已确认提醒已读：\(reminderID)")
        } else if data[1] == 3, data.count == 8 {
            print("收到设备按键：\(data[3])")
        } else {
            fail("设备事件类型或长度无效。")
        }
        fflush(stdout)
    }

    /// 状态写入及订阅均成功后提示测试者。
    private func reportReady() {
        let contentExtensionsConfirmed = !verifyContent || (0..<4).allSatisfy {
            auxiliaryMessages[$0] != nil && auxiliaryMessages[$0] == confirmedAuxiliary[$0]
        }
        if writeFinished && notificationsEnabled && confirmedQuotaMessage == quotaMessage
            && contentExtensionsConfirmed && !reportedReady {
            reportedReady = true
            setConnectionStatus("已连接并同步")
            let success = verifyContent
                ? "BLE 内容验证成功（状态、额度、双字幕、来源时间、已读状态正文回读及按键订阅）。"
                : (verifyOnce ? "单次 BLE 验证成功（状态、双窗口分片、回读、按键订阅）。"
                    : "屏幕状态已发送，按设备按键可查看通知；按 Ctrl-C 结束。")
            print(success)
            fflush(stdout)
            if verifyOnce {
                writeVerificationResult("ok")
                exit(0)
            }
        }
    }

    /// 串行发送最新快照，避免上一笔带响应写入尚未结束时覆盖它。
    private func writePending() {
        guard !writeInFlight, !readInFlight, sendingExtensionMessage == nil,
              let peripheral, let stateCharacteristic else { return }
        guard let pendingWrite else {
            guard let extensionCharacteristic else { return }
            let nextMessage: Data?
            if quotaMessage != confirmedQuotaMessage { nextMessage = quotaMessage }
            else { nextMessage = (0..<4).first(where: { auxiliaryMessages[$0] != confirmedAuxiliary[$0]
                && auxiliaryMessages[$0] != nil }).flatMap { auxiliaryMessages[$0] } }
            guard let nextMessage else { return }
            do {
                extensionMessageID &+= 1
                extensionFragments = try Box0QuotaMessage.fragments(nextMessage, id: extensionMessageID,
                    maximumLength: verifyOnce ? min(20, peripheral.maximumWriteValueLength(for: .withResponse))
                        : peripheral.maximumWriteValueLength(for: .withResponse))
                sendingExtensionMessage = nextMessage
                let sendingID = extensionMessageID
                DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak self] in
                    guard let self, self.extensionMessageID == sendingID, self.sendingExtensionMessage != nil else { return }
                    self.fail("扩展消息同步超过 5 秒，未确认设备接收。")
                }
                peripheral.writeValue(extensionFragments.removeFirst(), for: extensionCharacteristic, type: .withResponse)
            } catch { fail("扩展消息分包失败。") }
            return
        }
        self.pendingWrite = nil
        // 序号只按实际写入递增，合并掉的候选快照不消耗序号。
        sequence &+= 1
        var packet = pendingWrite
        packet[1] = sequence
        payload = packet
        writeInFlight = true
        peripheral.writeValue(payload, for: stateCharacteristic, type: .withResponse)
    }

    /// 启动只观察指定聊天的本机数据源，历史候选和旧状态以未确认显示。
    private func startFeed(threadID: String) {
        if let current = feed, current.isRunning {
            current.terminationHandler = nil
            current.terminate()
        }
        latestFeedState = nil
        latestFeedLine = nil
        activeReminderIDs = []
        lastReminderState = nil
        feedBuffer.removeAll()
        watchedTitle = ""
        nextTitleRefresh = 0
        let root = projectRoot
        let process = Process()
        let output = Pipe()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/python3")
        process.arguments = [root.appendingPathComponent("tools/codex_feed.py").path, "--thread-id", threadID, "--include-question-summaries"]
        process.currentDirectoryURL = root
        var environment = ProcessInfo.processInfo.environment
        environment["HOME"] = NSHomeDirectory()
        process.environment = environment
        process.standardOutput = output
        process.standardError = FileHandle.standardError
        output.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let bytes = handle.availableData
            if bytes.isEmpty { handle.readabilityHandler = nil; return }
            DispatchQueue.main.async {
                // 切换会话后忽略旧进程已经排入主队列的数据，避免覆盖新会话快照。
                guard let self, self.feed === process else { return }
                self.receiveFeed(bytes)
            }
        }
        process.terminationHandler = { [weak self] process in
            DispatchQueue.main.async {
                guard let self, self.feed === process else { return }
                self.feed = nil
                self.latestFeedState = nil
                self.latestFeedLine = nil
                self.activeReminderIDs = []
                self.quotaMessage = Data([1, 0])
                fputs("Codex 数据源已退出，状态无法确认。\n", stderr)
                self.pendingWrite = Self.encodeSnapshot(sequence: self.sequence, state: 6, quota: 255,
                    tokens: UInt32.max, updatedAt: UInt32(Date().timeIntervalSince1970),
                    sessionID: self.currentSessionID, reminderID: 0)
                self.setStatus("数据源已退出，状态未确认")
                self.writePending()
            }
        }
        do { try process.run() } catch { fail("无法启动 Codex 数据源：\(error.localizedDescription)") }
        feed = process
        setStatus("正在启动 Codex 数据源")
    }

    /// 解析数据源的 JSON 行并发送版本、序号、更新时间、会话标签和提醒编号。
    private func receiveFeed(_ bytes: Data) {
        feedBuffer.append(bytes)
        while let end = feedBuffer.firstIndex(of: 10) {
            let line = feedBuffer.prefix(upTo: end)
            feedBuffer.removeSubrange(...end)
            do {
                guard let object = try JSONSerialization.jsonObject(with: Data(line)) as? [String: Any],
                      let sourceState = object["state"] as? Int, (0...7).contains(sourceState) else { throw FeedError.invalid }
                var state = sourceState
                let quota: UInt8
                if object["quota"] is NSNull { quota = 255 }
                else if let value = object["quota"] as? Int, (0...100).contains(value) { quota = UInt8(value) }
                else { throw FeedError.invalid }
                let tokens: UInt32
                if object["tokens"] is NSNull { tokens = UInt32.max }
                else if let value = object["tokens"] as? UInt64, value < UInt32.max { tokens = UInt32(value) }
                else { throw FeedError.invalid }
                guard let sessionIDValue = object["session_id"] as? UInt64, sessionIDValue <= UInt32.max,
                      let reminderIDValue = object["reminder_id"] as? UInt64, reminderIDValue <= UInt32.max,
                      let updatedAtValue = object["updated_at"] as? UInt64, updatedAtValue > 0,
                      updatedAtValue <= UInt32.max else { throw FeedError.invalid }
                let sessionID = UInt32(sessionIDValue)
                var reminderID = UInt32(reminderIDValue)
                var selectedSummary = object["question_summary"] as? String
                guard let reminders = object["reminders"] as? [[String: Any]], reminders.count <= 64 else { throw FeedError.invalid }
                var ids: [UInt32] = []
                for item in reminders {
                    guard let id = item["id"] as? UInt64, id > 0, id <= UInt32.max,
                          !ids.contains(UInt32(id)), let itemState = item["state"] as? Int,
                          itemState == 3 || itemState == 7 else { throw FeedError.invalid }
                    ids.append(UInt32(id))
                }
                if (state == 3 || state == 7), !ids.isEmpty {
                    reminderID = ids.contains(currentReminderID) ? currentReminderID : ids[0]
                    let selected = reminders[ids.firstIndex(of: reminderID)!]
                    selectedSummary = selected["summary"] as? String
                    guard let selectedState = selected["state"] as? Int else { throw FeedError.invalid }
                    state = selectedState
                }
                activeReminderIDs = (sourceState == 3 || sourceState == 7) ? ids : []
                let updatedAt = UInt32(updatedAtValue)
                guard let windows = object["quota_windows"] as? [[String: Any]] else { throw FeedError.invalid }
                let encodedQuota = try Box0QuotaMessage.encode(windows)
                let quotaText = quota == 255 ? "未知" : String(quota) + "%"
                let tokenText = tokens == UInt32.max ? "未知" : String(tokens)
                print("数据源更新：状态 \(state)，额度 \(quotaText)，本机 Token \(tokenText)。")
                fflush(stdout)
                setStatus("\(stateLabel(state))，额度 \(quotaText)")
                let summary: String
                if let text = selectedSummary, !text.isEmpty {
                    guard text.count <= 160 else { throw FeedError.invalid }
                    summary = text
                } else { summary = state == 3 ? "请在 Codex 中查看并回答" : "请在 Codex 中检查审批请求" }
                let hasReminder = state == 3 || state == 7
                if !hasReminder, let watchedThread {
                    let now = ProcessInfo.processInfo.systemUptime
                    if now >= nextTitleRefresh {
                        // 仅在标题可见时刷新，避免频繁打开本机索引，也能收到聊天改名。
                        watchedTitle = lookupThread(watchedThread, refresh: true)?.title ?? ""
                        nextTitleRefresh = now + 5
                    }
                }
                // 槽位 1 用非零提醒 ID 区分摘要，用 ID 0 表示当前会话标题。
                let content = hasReminder ? summary : watchedTitle
                let nextCaptionKey = "\(sessionID):\(reminderID):\(state):\(watchedCaption):\(content)"
                if nextCaptionKey != captionKey {
                    let project = try Box0CaptionMessage.encode(text: watchedCaption, slot: 0,
                        sessionID: sessionID, reminderID: 0)
                    let detail = try Box0CaptionMessage.encode(text: content, slot: 1,
                        sessionID: sessionID, reminderID: hasReminder ? reminderID : 0)
                    auxiliaryMessages = [project, detail, nil, nil]
                    captionKey = nextCaptionKey
                }
                if (state == 3 || state == 7) && reminderID != 0 {
                    var readMessage = Data([3, acknowledgedReminderIDs.contains(reminderID) ? 1 : 0])
                    for field in [sessionID, reminderID] {
                        var little = field.littleEndian
                        withUnsafeBytes(of: &little) { readMessage.append(contentsOf: $0) }
                    }
                    auxiliaryMessages[2] = readMessage
                } else { auxiliaryMessages[2] = nil }
                var provenance = Data([4])
                for field in ["token_date", "tokens_updated_at", "quota_updated_at"] {
                    guard let value = object[field] as? UInt64, value <= UInt32.max else { throw FeedError.invalid }
                    var little = UInt32(value).littleEndian
                    withUnsafeBytes(of: &little) { provenance.append(contentsOf: $0) }
                }
                auxiliaryMessages[3] = provenance
                latestFeedLine = Data(line) + Data([10])
                quotaMessage = encodedQuota
                latestFeedState = state
                currentSessionID = sessionID
                currentReminderID = reminderID
                updateReminderNotification(state: state, reminderID: reminderID)
                pendingWrite = Self.encodeSnapshot(sequence: sequence, state: UInt8(state), quota: quota,
                                                   tokens: tokens, updatedAt: updatedAt,
                                                   sessionID: sessionID, reminderID: reminderID)
                writePending()
            } catch {
                latestFeedState = nil
                latestFeedLine = nil
                activeReminderIDs = []
                quotaMessage = Data([1, 0])
                fputs("Codex 数据格式无效，屏幕状态设为未确认。\n", stderr)
                pendingWrite = Self.encodeSnapshot(sequence: sequence, state: 6, quota: 255, tokens: UInt32.max,
                                                   updatedAt: UInt32(Date().timeIntervalSince1970),
                                                   sessionID: currentSessionID, reminderID: 0)
                writePending()
            }
        }
    }

    /// 将设备协议状态转换为菜单栏可读文字。
    private func stateLabel(_ state: Int) -> String {
        switch state {
        case 1: return "空闲"
        case 2: return "工作中"
        case 3: return "等待输入"
        case 4: return "本轮完成"
        case 5: return "已中断"
        case 7: return "等待审批"
        default: return "未确认"
        }
    }

    /// 对等待输入或审批发布无声音横幅；设备确认已读后移除对应横幅。
    private func updateReminderNotification(state: Int, reminderID: UInt32) {
        guard menuEnabled, let watchedThread else { return }
        let center = UNUserNotificationCenter.current()
        let identifier = "box0-\(watchedThread)-\(reminderID)"
        if state != 3 && state != 7 {
            // 数据源失联或过期时不假定请求已解决，不删除可能仍有效的提醒。
            if state != 0 && state != 6 {
                if let previousID = lastReminderID {
                    let previousIdentifier = "box0-\(watchedThread)-\(previousID)"
                    center.removePendingNotificationRequests(withIdentifiers: [previousIdentifier])
                    center.removeDeliveredNotifications(withIdentifiers: [previousIdentifier])
                }
                lastReminderState = nil
                lastReminderID = nil
                acknowledgedReminderIDs.removeAll()
            }
            return
        }
        guard reminderID != 0 else { return }
        guard lastReminderState != state || lastReminderID != reminderID else { return }
        if let previousID = lastReminderID, previousID != reminderID {
            let previousIdentifier = "box0-\(watchedThread)-\(previousID)"
            center.removePendingNotificationRequests(withIdentifiers: [previousIdentifier])
            center.removeDeliveredNotifications(withIdentifiers: [previousIdentifier])
        }
        lastReminderState = state
        lastReminderID = reminderID
        guard !acknowledgedReminderIDs.contains(reminderID) else { return }

        let deliver: (Bool) -> Void = { [weak self] granted in
            guard let self, self.watchedThread == watchedThread, self.latestFeedState == state,
                  self.lastReminderID == reminderID, !self.acknowledgedReminderIDs.contains(reminderID) else { return }
            guard granted else {
                fputs("系统通知未获允许；设备屏幕仍会显示提醒。\n", stderr)
                return
            }
            let content = UNMutableNotificationContent()
            content.title = state == 3 ? "Codex 需要你输入" : "Codex 需要批准"
            content.body = state == 3 ? "请查看 Mac 上的 Codex 会话并完成选择。" : "请在 Codex 中检查并处理审批请求。"
            content.sound = nil
            let request = UNNotificationRequest(identifier: identifier, content: content, trigger: nil)
            center.add(request) { error in
                if let error { fputs("发布 BOX0 提醒失败：\(error.localizedDescription)\n", stderr) }
            }
        }

        if notificationAuthorizationRequested {
            center.getNotificationSettings { settings in
                deliver(settings.authorizationStatus == .authorized || settings.authorizationStatus == .provisional)
            }
        } else {
            notificationAuthorizationRequested = true
            center.requestAuthorization(options: [.alert]) { granted, error in
                if let error { fputs("申请系统通知权限失败：\(error.localizedDescription)\n", stderr) }
                deliver(granted)
            }
        }
    }

    /// 表示 Codex 数据源发出的消息字段不符合协议。
    private enum FeedError: Error { case invalid }

    /// 将一次性 BLE 验证结果写入私有临时路径，供启动脚本在 Launch Services 返回后核对。
    private func writeVerificationResult(_ value: String) {
        guard verifyOnce, let verificationResultPath else { return }
        let data = Data((value + "\n").utf8)
        let attributes: [FileAttributeKey: Any] = [.posixPermissions: 0o600]
        guard FileManager.default.createFile(atPath: verificationResultPath, contents: data, attributes: attributes) else {
            fputs("无法写入 BLE 验证结果文件。\n", stderr)
            return
        }
    }

    /// 报告错误并结束测试进程。
    private func fail(_ message: String) -> Never {
        writeVerificationResult("failed: \(message)")
        fputs("\(message)\n", stderr)
        exit(1)
    }
}

/// 解析启动参数并持有助手实例；示例：open mac/BOX0Probe.app 或 BOX0Probe --watch <聊天 UUID>。
final class Box0ProbeApplication: NSObject, NSApplicationDelegate {
    private var probe: Box0Probe?

    /// 在 AppKit 完成应用启动后初始化菜单栏和蓝牙功能。
    func applicationDidFinishLaunching(_ notification: Notification) {
        let arguments = CommandLine.arguments
        let isWatch = arguments.count == 3 && arguments[1] == "--watch"
        let verifyContent = ProcessInfo.processInfo.environment["BOX0_VERIFY_CONTENT"] == "1"
        let verifyOnce = verifyContent || ProcessInfo.processInfo.environment["BOX0_VERIFY_ONCE"] == "1"
            || (arguments.count == 2 && arguments[1] == "--verify-once")
        let value: UInt8
        if verifyContent { value = 3 }
        else if verifyOnce { value = 2 }
        else if arguments.count == 1 { value = 6 }
        else if isWatch, UUID(uuidString: arguments[2]) != nil { value = 6 }
        else if (arguments.count == 2 || arguments.count == 4),
                let state = UInt8(arguments[1]), state < 8 { value = state }
        else {
            fputs("用法：BOX0Probe <状态 0–7> [额度 本机今日 Token]；或 BOX0Probe --watch <聊天 UUID>\n", stderr)
            exit(2)
        }

        var quota = UInt8.max
        var tokens = UInt32.max
        if arguments.count == 4 {
            guard let parsedQuota = UInt8(arguments[2]), parsedQuota <= 100,
                  let parsedTokens = UInt32(arguments[3]), parsedTokens < UInt32.max else {
                fputs("额度或 Token 参数无效。\n", stderr)
                exit(2)
            }
            quota = parsedQuota
            tokens = parsedTokens
        }

        let menuEnabled = arguments.count == 1 && !verifyOnce
        NSApp.setActivationPolicy(.accessory)
        let payload = Box0Probe.encodeSnapshot(sequence: 0, state: value, quota: quota, tokens: tokens,
                                               updatedAt: UInt32(Date().timeIntervalSince1970),
                                               sessionID: verifyContent ? Box0Probe.verificationSessionID : 0,
                                               reminderID: verifyContent ? Box0Probe.verificationReminderID : 0)
        probe = Box0Probe(payload: payload, watchedThread: isWatch ? arguments[2] : nil,
                          menuEnabled: menuEnabled, verifyOnce: verifyOnce, verifyContent: verifyContent)
    }
}

/// 无 nib/storyboard 的应用显式绑定 delegate，确保启动回调真正执行。
@main
struct Box0Main {
    /// 启动示例：open mac/BOX0Probe.app；delegate 在整个事件循环期间保持存活。
    static func main() {
        let application = NSApplication.shared
        let delegate = Box0ProbeApplication()
        application.delegate = delegate
        withExtendedLifetime(delegate) { application.run() }
    }
}
