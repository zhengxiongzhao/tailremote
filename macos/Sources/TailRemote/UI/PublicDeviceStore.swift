import Foundation
import Security

struct PublicDeviceStore {
    let server: String
    private let defaults = UserDefaults.standard

    init(_ server: String) {
        self.server = server.trimmingCharacters(in: .whitespacesAndNewlines)
            .trimmingCharacters(in: CharacterSet(charactersIn: "/"))
    }

    var recent: [String] { defaults.stringArray(forKey: "public.recent." + server) ?? [] }
    var removed: [String] { defaults.stringArray(forKey: "public.removed." + server) ?? [] }

    private func query(_ id: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: "com.reddawn.tailremote.viewer." + server,
         kSecAttrAccount as String: id]
    }

    func password(for id: String) throws -> String? {
        var lookup = query(id)
        lookup[kSecReturnData as String] = true
        var result: CFTypeRef?
        let status = SecItemCopyMatching(lookup as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess, let data = result as? Data else {
            throw NSError(domain: NSOSStatusErrorDomain, code: Int(status))
        }
        return String(data: data, encoding: .utf8)
    }

    func connected(_ id: String, newPassword: String?) -> Bool {
        defaults.set([id] + recent.filter { $0 != id }.prefix(49), forKey: "public.recent." + server)
        defaults.set(removed.filter { $0 != id }, forKey: "public.removed." + server)
        guard let newPassword else { return true }
        let item = query(id)
        let value = [kSecValueData as String: Data(newPassword.utf8)]
        let status = SecItemUpdate(item as CFDictionary, value as CFDictionary)
        if status == errSecItemNotFound {
            return SecItemAdd(item.merging(value) { _, new in new } as CFDictionary, nil) == errSecSuccess
        }
        return status == errSecSuccess
    }

    func remove(_ id: String) -> Bool {
        let status = SecItemDelete(query(id) as CFDictionary)
        guard status == errSecSuccess || status == errSecItemNotFound else { return false }
        defaults.set(recent.filter { $0 != id }, forKey: "public.recent." + server)
        if !removed.contains(id) { defaults.set(removed + [id], forKey: "public.removed." + server) }
        return true
    }
}
