import Foundation

struct PublicServerConfig: Equatable, Sendable {
    var enabled: Bool = false
    var serverURL: String = ""
    var serverKey: String = ""
    var password: String = ""
    var insecureTLS: Bool = false

    var dictionary: [String: Any] {
        [
            "enabled": enabled,
            "serverURL": serverURL,
            "serverKey": serverKey,
            "password": password,
            "insecureTLS": insecureTLS
        ]
    }

    init(
        enabled: Bool = false,
        serverURL: String = "",
        serverKey: String = "",
        password: String = "",
        insecureTLS: Bool = false
    ) {
        self.enabled = enabled
        self.serverURL = serverURL
        self.serverKey = serverKey
        self.password = password
        self.insecureTLS = insecureTLS
    }

    init?(dictionary dict: [String: Any]) {
        guard let enabled = JSONObject.bool(dict, "enabled") else { return nil }
        self.enabled = enabled
        self.serverURL = (dict["serverURL"] as? String) ?? ""
        self.serverKey = (dict["serverKey"] as? String) ?? ""
        self.password = (dict["password"] as? String) ?? ""
        self.insecureTLS = JSONObject.bool(dict, "insecureTLS") ?? false
    }
}

enum PublicServerStatus: Equatable, Sendable {
    case stopped
    case connecting
    case online
    case error(String)
}

struct PublicServerIdentity: Equatable, Sendable {
    let deviceID: String
    let password: String

    static var defaultURL: URL {
        SettingsStore.defaultURL.deletingLastPathComponent().appendingPathComponent("public.json")
    }

    static func load(from url: URL = defaultURL) -> PublicServerIdentity? {
        guard let data = try? Data(contentsOf: url),
              let dict = try? JSONObject.decode(data),
              let deviceID = dict["deviceId"] as? String, !deviceID.isEmpty else {
            return nil
        }
        let password = (dict["password"] as? String) ?? ""
        return PublicServerIdentity(deviceID: deviceID, password: password)
    }
}

extension SettingsStore {
    static func loadPublicServer(from url: URL = defaultURL) -> PublicServerConfig {
        let root = readDictionary(from: url)
        if let sub = root["publicServer"] as? [String: Any],
           let decoded = PublicServerConfig(dictionary: sub) {
            return decoded
        }
        return PublicServerConfig()
    }

    static func savePublicServer(_ config: PublicServerConfig, to url: URL = defaultURL) throws {
        try update(at: url) { root in
            root["publicServer"] = config.dictionary
        }
    }
}

@MainActor
final class PublicServerManager {
    private(set) var status: PublicServerStatus = .stopped
    private(set) var deviceID: String = ""
    private(set) var effectivePassword: String = ""
    var onChange: (() -> Void)?

    private var process: Process?
    private var outputPipe: Pipe?
    private var generation: UInt64 = 0
    private var lineBuffer = ""

    init() {
        reloadIdentity(customPassword: "")
    }

    func reloadIdentity(customPassword: String) {
        let id = PublicServerIdentity.load()
        deviceID = id?.deviceID ?? ""
        let trimmed = customPassword.trimmingCharacters(in: .whitespacesAndNewlines)
        effectivePassword = trimmed.isEmpty ? (id?.password ?? "") : trimmed
    }

    static func findAgentBinary(
        bundleURL: URL = Bundle.main.bundleURL,
        extraPaths: [String] = [
            "/opt/homebrew/bin/tailremote-agent",
            "/usr/local/bin/tailremote-agent",
            FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".local/bin/tailremote-agent").path
        ]
    ) -> String? {
        let bundled = bundleURL.appendingPathComponent("Contents/MacOS/tailremote-agent").path
        for path in [bundled] + extraPaths {
            if FileManager.default.isExecutableFile(atPath: path) {
                return path
            }
        }
        return nil
    }

    func apply(config: PublicServerConfig, localPort: UInt16 = TSAccess.localPort) {
        stopProcessOnly()
        reloadIdentity(customPassword: config.password)

        guard config.enabled else {
            status = .stopped
            onChange?()
            return
        }

        let serverURL = config.serverURL.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let parsed = URL(string: serverURL),
              let scheme = parsed.scheme?.lowercased(),
              (scheme == "http" || scheme == "https"),
              let host = parsed.host, !host.isEmpty else {
            status = .error(AppLanguage.t("public.invalidURL"))
            onChange?()
            return
        }

        guard let binary = Self.findAgentBinary() else {
            status = .error(AppLanguage.t("public.agentMissing"))
            onChange?()
            return
        }

        generation &+= 1
        let gen = generation
        lineBuffer = ""

        var args = ["--server", serverURL, "--local-port", String(localPort)]
        let key = config.serverKey.trimmingCharacters(in: .whitespacesAndNewlines)
        if !key.isEmpty {
            args.append(contentsOf: ["--key", key])
        }
        let pw = config.password.trimmingCharacters(in: .whitespacesAndNewlines)
        if !pw.isEmpty {
            args.append(contentsOf: ["--password", pw])
        }
        if config.insecureTLS {
            args.append("--insecure-tls")
        }

        let pipe = Pipe()
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: binary)
        proc.arguments = args
        proc.standardOutput = pipe
        proc.standardError = pipe

        pipe.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let data = handle.availableData
            guard !data.isEmpty, let chunk = String(data: data, encoding: .utf8) else { return }
            Task { @MainActor [weak self] in
                self?.consumeOutput(chunk, generation: gen)
            }
        }
        proc.terminationHandler = { [weak self] p in
            let code = p.terminationStatus
            Task { @MainActor [weak self] in
                self?.handleTermination(statusCode: code, generation: gen)
            }
        }

        do {
            try proc.run()
            process = proc
            outputPipe = pipe
            status = .connecting
        } catch {
            pipe.fileHandleForReading.readabilityHandler = nil
            status = .error(error.localizedDescription)
        }
        onChange?()
    }

    func stop() {
        stopProcessOnly()
        if status != .stopped {
            status = .stopped
            onChange?()
        }
    }

    private func stopProcessOnly() {
        generation &+= 1
        outputPipe?.fileHandleForReading.readabilityHandler = nil
        outputPipe = nil
        if let proc = process {
            proc.terminationHandler = nil
            if proc.isRunning {
                proc.terminate()
            }
            process = nil
        }
        lineBuffer = ""
    }

    private func consumeOutput(_ chunk: String, generation gen: UInt64) {
        guard gen == generation else { return }
        lineBuffer += chunk
        while let nl = lineBuffer.firstIndex(of: "\n") {
            let line = String(lineBuffer[..<nl]).trimmingCharacters(in: .whitespacesAndNewlines)
            lineBuffer.removeSubrange(...nl)
            if !line.isEmpty {
                parseOutputLine(line)
            }
        }
    }

    func parseOutputLine(_ line: String) {
        var changed = false
        if line.hasPrefix("Device ID:") {
            let val = line.dropFirst("Device ID:".count).trimmingCharacters(in: .whitespaces)
            if !val.isEmpty && val != deviceID {
                deviceID = val
                changed = true
            }
        } else if line.hasPrefix("Password:") {
            let val = line.dropFirst("Password:".count).trimmingCharacters(in: .whitespaces)
            if !val.isEmpty && val != effectivePassword {
                effectivePassword = val
                changed = true
            }
        } else if line.contains("online as device ") {
            if status != .online {
                status = .online
                changed = true
            }
        } else if let range = line.range(of: "tunnel closed: ") {
            let msg = String(line[range.upperBound...]).trimmingCharacters(in: .whitespaces)
            let next = PublicServerStatus.error(msg.isEmpty ? line : msg)
            if status != next {
                status = next
                changed = true
            }
        } else if line.contains("server refused") || line.contains("cannot discover") || line.contains("invalid server URL") {
            let next = PublicServerStatus.error(line)
            if status != next {
                status = next
                changed = true
            }
        }
        if changed {
            onChange?()
        }
    }

    private func handleTermination(statusCode: Int32, generation gen: UInt64) {
        guard gen == generation else { return }
        outputPipe?.fileHandleForReading.readabilityHandler = nil
        outputPipe = nil
        process = nil
        if case .error = status {
            return
        }
        if statusCode != 0 {
            status = .error("tailremote-agent exited (\(statusCode))")
        } else {
            status = .stopped
        }
        onChange?()
    }
}
