import Foundation
import XCTest
@testable import TailRemote

final class PublicServerTests: XCTestCase {
    func testSettingsStoreRoundTripAndIdentityLoad() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }

        let settingsURL = dir.appendingPathComponent("settings.json")
        let cfg = PublicServerConfig(
            enabled: true,
            serverURL: "https://192.227.221.225",
            serverKey: "k123",
            password: "pw1",
            insecureTLS: true
        )
        try SettingsStore.savePublicServer(cfg, to: settingsURL)
        XCTAssertEqual(SettingsStore.loadPublicServer(from: settingsURL), cfg)

        let idURL = dir.appendingPathComponent("public.json")
        try Data(#"{"deviceId":"088589365","password":"FA5TQG2F7K"}"#.utf8).write(to: idURL)
        let id = PublicServerIdentity.load(from: idURL)
        XCTAssertEqual(id, PublicServerIdentity(deviceID: "088589365", password: "FA5TQG2F7K"))
    }

    @MainActor
    func testManagerParsesAgentOutputLines() {
        let mgr = PublicServerManager()
        mgr.parseOutputLine("Device ID: 123456789")
        mgr.parseOutputLine("Password:  SECRET99")
        mgr.parseOutputLine("2026/12/24 10:00:00 online as device 123456789")
        XCTAssertEqual(mgr.deviceID, "123456789")
        XCTAssertEqual(mgr.effectivePassword, "SECRET99")
        XCTAssertEqual(mgr.status, .online)

        mgr.parseOutputLine("2026/12/24 10:00:05 tunnel closed: dial tcp: i/o timeout")
        XCTAssertEqual(mgr.status, .error("dial tcp: i/o timeout"))
    }
}
