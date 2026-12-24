import Foundation

struct PublicPeer: Decodable {
    let id: String
    let name: String?
    let online: Bool
}

final class PublicViewer: NSObject, URLSessionTaskDelegate {
    static let shared = PublicViewer()
    private lazy var session = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)

    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(nil)
    }

    @MainActor
    func peers(_ config: PublicServerConfig) async throws -> [PublicPeer] {
        struct List: Decodable { let devices: [PublicPeer] }
        guard var parts = URLComponents(string: config.serverURL), parts.scheme == "https",
              parts.host != nil, parts.user == nil, parts.password == nil, !config.serverKey.isEmpty else { return [] }
        parts.path = "/_api/peers"
        parts.query = nil
        parts.fragment = nil
        guard let url = parts.url else { throw URLError(.badURL) }
        var request = URLRequest(url: url, timeoutInterval: 6)
        request.setValue(config.serverKey, forHTTPHeaderField: "X-TR-Key")
        let (data, response) = try await session.data(for: request)
        guard (response as? HTTPURLResponse)?.statusCode == 200 else { throw URLError(.badServerResponse) }
        return try JSONDecoder().decode(List.self, from: data).devices
    }

    @MainActor
    func login(_ url: URL, id: String, password: String) async throws -> URL {
        guard url.scheme == "https" else { throw URLError(.secureConnectionFailed) }
        var request = URLRequest(url: url, timeoutInterval: 10)
        request.httpMethod = "POST"
        request.setValue("application/x-www-form-urlencoded", forHTTPHeaderField: "Content-Type")
        var form = URLComponents()
        form.queryItems = [URLQueryItem(name: "id", value: id), URLQueryItem(name: "password", value: password),
                           URLQueryItem(name: "handoff", value: "1")]
        request.httpBody = form.percentEncodedQuery?.replacingOccurrences(of: "+", with: "%2B").data(using: .utf8)
        let (data, response) = try await session.data(for: request)
        if (response as? HTTPURLResponse)?.statusCode == 401 { throw URLError(.userAuthenticationRequired) }
        guard (response as? HTTPURLResponse)?.statusCode == 200, data.count == 48,
              data.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) }),
              let result = URL(string: "/_open#" + String(decoding: data, as: UTF8.self), relativeTo: url)
        else { throw URLError(.badServerResponse) }
        return result.absoluteURL
    }
}
