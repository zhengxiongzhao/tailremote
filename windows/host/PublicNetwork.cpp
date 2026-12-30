#include "PublicNetwork.h"
#include "HttpClient.h"
#include "I18n.h"
#include "SettingsStore.h"
#include "SmallContainers.h"
#include "WinFs.h"
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <algorithm>
#include <cctype>
#include <cstdio>

namespace tv {
namespace {

std::string trimAscii(std::string_view sv) {
    size_t b = 0;
    while (b < sv.size() && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r' || sv[b] == '\n')) ++b;
    size_t e = sv.size();
    while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) --e;
    return std::string(sv.substr(b, e - b));
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isDigits6To12(std::string_view s) {
    if (s.size() < 6 || s.size() > 12) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

std::string urlEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

struct ParsedUrl {
    bool ok = false;
    bool secure = false;
    std::wstring host;
    uint16_t port = 443;
    std::wstring basePath;
};

ParsedUrl crackServerUrl(std::string_view serverUrl) {
    ParsedUrl out;
    std::string norm = normalizePublicServerUrl(serverUrl);
    if (!isValidPublicServerUrl(norm)) return out;
    std::wstring wurl = i18n::toWide(norm);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[512]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = ARRAYSIZE(hostBuf);
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = ARRAYSIZE(pathBuf);
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) return out;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) return out;
    out.secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    out.host = hostBuf;
    out.port = uc.nPort ? static_cast<uint16_t>(uc.nPort) : static_cast<uint16_t>(out.secure ? 443 : 80);
    out.basePath = pathBuf;
    while (!out.basePath.empty() && out.basePath.back() == L'/') out.basePath.pop_back();
    out.ok = !out.host.empty();
    return out;
}

std::string viewerBucketKey(std::string_view serverUrl) {
    std::string norm = normalizePublicServerUrl(serverUrl);
    return norm.empty() ? std::string("default") : norm;
}

} // namespace

std::string generatePublicPassword(std::string* err) {
    static constexpr char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    constexpr size_t kAlphaLen = sizeof(kAlphabet) - 1;
    uint8_t bytes[10]{};
    NTSTATUS st = BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (st < 0) {
        if (err) *err = "Failed to generate random password";
        return {};
    }
    std::string out;
    out.reserve(sizeof(bytes));
    for (uint8_t b : bytes) {
        out.push_back(kAlphabet[b % kAlphaLen]);
    }
    return out;
}

std::string normalizePublicServerUrl(std::string_view raw) {
    std::string s = trimAscii(raw);
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (s.empty()) return {};
    std::string low = toLowerAscii(s);
    if (!low.starts_with("https://") && !low.starts_with("http://")) {
        s = "https://" + s;
    }
    return s;
}

bool isValidPublicServerUrl(std::string_view url) {
    std::string s = trimAscii(url);
    std::string low = toLowerAscii(s);
    if (low.starts_with("https://")) {
        return s.size() > 8 && s.find(' ') == std::string::npos;
    }
    if (low.starts_with("http://")) {
        return s.size() > 7 && s.find(' ') == std::string::npos;
    }
    return false;
}

bool parsePublicServerInfo(std::string_view text, std::string& url, std::string& key) {
    std::string address, secret;
    while (!text.empty()) {
        size_t end = text.find_first_of("\r\n");
        auto line = trimAscii(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (isValidPublicServerUrl(line)) { address = line; continue; }
        size_t colon = std::min(line.find(':'), line.find("："));
        if (colon == std::string::npos) continue;
        auto label = toLowerAscii(trimAscii(line.substr(0, colon)));
        auto val = trimAscii(line.substr(colon + (line[colon] == ':' ? 1 : 3)));
        if (label == "server" || label == "server url" || label == "服务器地址" || label == "服务器") address = val;
        if (label == "server key" || label == "tr_server_key" || label == "服务器密钥" || label == "服务端密钥") secret = val;
    }
    if (!isValidPublicServerUrl(address) || address.find_first_of("@?#\t") != std::string::npos) return false;
    url = address;
    key = secret;
    return true;
}

bool parsePublicDeviceInfo(std::string_view text, std::string& outId, std::string& outPw, std::string& outUrl) {
    outId.clear();
    outPw.clear();
    outUrl.clear();

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string_view rawLine = (nl == std::string_view::npos)
            ? text.substr(pos)
            : text.substr(pos, nl - pos);
        std::string line = trimAscii(rawLine);
        if (!line.empty()) {
            std::string low = toLowerAscii(line);
            auto afterColon = [&](std::string_view src) -> std::string {
                size_t c = src.find(':');
                if (c != std::string_view::npos) return trimAscii(src.substr(c + 1));
                size_t fc = src.find("\xEF\xBC\x9A");
                if (fc != std::string_view::npos) return trimAscii(src.substr(fc + 3));
                return {};
            };

            if (low.starts_with("http://") || low.starts_with("https://")) {
                if (outUrl.empty()) outUrl = normalizePublicServerUrl(line);
            } else if (low.starts_with("server:") || line.starts_with("\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8:") ||
                       line.starts_with("\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8\xEF\xBC\x9A")) {
                std::string v = afterColon(line);
                if (!v.empty() && v != "-") outUrl = normalizePublicServerUrl(v);
            } else if (low.starts_with("id:") || low.starts_with("device id:") ||
                       line.starts_with("\xE6\x9C\xAC\xE6\x9C\xBA id") ||
                       line.starts_with("\xE8\xAE\xBE\xE5\xA4\x87 id") ||
                       line.starts_with("\xE8\xAE\xBE\xE5\xA4\x87id")) {
                std::string v = afterColon(line);
                if (isDigits6To12(v)) outId = v;
            } else if (low.starts_with("password:") || low.starts_with("access password:") ||
                       line.starts_with("\xE5\xAF\x86\xE7\xA0\x81") ||
                       line.starts_with("\xE8\xAE\xBF\xE9\x97\xAE\xE5\xAF\x86\xE7\xA0\x81")) {
                std::string v = afterColon(line);
                if (v == "-") v.clear();
                outPw = v;
            } else if (outId.empty() && isDigits6To12(line)) {
                outId = line;
            }
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return !outId.empty();
}

std::wstring publicIdentityPath() {
    return fs::join(fs::parentPath(settings::defaultLocalKeyPath()), L"public.json");
}

PublicConfig parsePublicConfig(JsonVal root) {
    PublicConfig cfg;
    auto sub = root["publicServer"];
    if (!sub.isObject()) return cfg;
    cfg.enabled = sub.boolean("enabled", false);
    cfg.serverUrl = normalizePublicServerUrl(sub.str("serverUrl"));
    cfg.serverKey = trimAscii(sub.str("serverKey"));
    cfg.password = trimAscii(sub.str("password"));
    cfg.insecureTls = sub.boolean("insecureTls", false);
    return cfg;
}

PublicConfig loadPublicConfig() {
    auto doc = settings::read();
    PublicConfig cfg = parsePublicConfig(doc.root());
    if (cfg.password.empty()) {
        cfg.password = generatePublicPassword();
    }
    return cfg;
}

bool savePublicConfig(const PublicConfig& cfg, std::string* err) {
    return settings::update([&](MutJsonVal root) {
        auto sub = root.ensureObj("publicServer");
        sub.set("enabled", cfg.enabled)
           .set("serverUrl", cfg.serverUrl)
           .set("serverKey", cfg.serverKey)
           .set("password", cfg.password)
           .set("insecureTls", cfg.insecureTls);
    }, err);
}

PublicIdentity loadPublicIdentity() {
    PublicIdentity ident;
    const std::wstring path = publicIdentityPath();
    std::string raw;
    if (HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr); f != INVALID_HANDLE_VALUE) {
        char buf[4096];
        DWORD got = 0;
        while (raw.size() < 64 * 1024 && ReadFile(f, buf, sizeof(buf), &got, nullptr) && got > 0) {
            raw.append(buf, got);
        }
        CloseHandle(f);
    }
    if (raw.empty()) return ident;
    auto doc = JsonDoc::parse(raw);
    if (!doc || !doc.isObject()) return ident;
    ident.deviceId = trimAscii(doc.root().str("deviceId"));
    ident.password = trimAscii(doc.root().str("password"));
    return ident;
}

std::vector<PublicPeer> loadPublicViewerPeers(std::string_view serverUrl, const std::vector<PublicPeer>& remotePeers) {
    auto doc = settings::read();
    std::string key = viewerBucketKey(serverUrl);
    auto viewer = doc.root()["publicViewer"];
    auto bucket = viewer.isObject() ? viewer[key] : JsonVal{};

    tv::FlatMap<std::string, std::string> passwords;

    if (bucket.isObject()) {
        bucket["passwords"].forEachObject([&](std::string_view k, JsonVal v) {
            std::string pw = trimAscii(v.str());
            if (!k.empty() && !pw.empty()) passwords[std::string(k)] = pw;
        });
    }

    std::vector<PublicPeer> out;
    tv::FlatMap<std::string, bool> seen;

    auto attachPw = [&](PublicPeer& p) {
        if (passwords.contains(p.id) && !passwords[p.id].empty()) {
            p.hasSavedPassword = true;
            p.savedPassword = passwords[p.id];
        }
    };

    for (const auto& rp : remotePeers) {
        if (rp.id.empty() || seen.contains(rp.id)) continue;
        PublicPeer p = rp;
        attachPw(p);
        seen[p.id] = true;
        out.push_back(std::move(p));
    }

    return out;
}

bool recordPublicViewerConnected(std::string_view serverUrl, std::string_view deviceId,
                                 std::string_view password, bool updatePassword, std::string* err) {
    std::string id = trimAscii(deviceId);
    if (id.empty()) return false;
    std::string key = viewerBucketKey(serverUrl);
    return settings::update([&](MutJsonVal root) {
        auto viewer = root.ensureObj("publicViewer");
        std::vector<std::string> recent;
        std::vector<std::string> removed;
        tv::FlatMap<std::string, std::string> passwords;

        if (auto doc = settings::read(); doc) {
            auto oldBucket = doc.root()["publicViewer"][key];
            if (oldBucket.isObject()) {
                oldBucket["recentIds"].forEachArray([&](JsonVal v) {
                    std::string s = trimAscii(v.str());
                    if (!s.empty() && s != id) recent.push_back(s);
                });
                oldBucket["removedIds"].forEachArray([&](JsonVal v) {
                    std::string s = trimAscii(v.str());
                    if (!s.empty() && s != id) removed.push_back(s);
                });
                oldBucket["passwords"].forEachObject([&](std::string_view k, JsonVal v) {
                    std::string pw = trimAscii(v.str());
                    if (!k.empty() && !pw.empty()) passwords[std::string(k)] = pw;
                });
            }
        }
        recent.insert(recent.begin(), id);
        if (recent.size() > 32) recent.resize(32);
        if (updatePassword) {
            if (password.empty()) passwords.erase(id);
            else passwords[id] = std::string(password);
        }

        auto bucket = viewer.addObj(key.c_str());
        auto recArr = bucket.addArr("recentIds");
        for (const auto& s : recent) recArr.push(s);
        auto remArr = bucket.addArr("removedIds");
        for (const auto& s : removed) remArr.push(s);
        auto pwObj = bucket.addObj("passwords");
        for (const auto& [k, v] : passwords) pwObj.set(k.c_str(), v);
    }, err);
}

bool removePublicViewerPeer(std::string_view serverUrl, std::string_view deviceId, std::string* err) {
    std::string id = trimAscii(deviceId);
    if (id.empty()) return false;
    std::string key = viewerBucketKey(serverUrl);
    return settings::update([&](MutJsonVal root) {
        auto viewer = root.ensureObj("publicViewer");
        std::vector<std::string> recent;
        std::vector<std::string> removed;
        tv::FlatMap<std::string, std::string> passwords;

        if (auto doc = settings::read(); doc) {
            auto oldBucket = doc.root()["publicViewer"][key];
            if (oldBucket.isObject()) {
                oldBucket["recentIds"].forEachArray([&](JsonVal v) {
                    std::string s = trimAscii(v.str());
                    if (!s.empty() && s != id) recent.push_back(s);
                });
                oldBucket["removedIds"].forEachArray([&](JsonVal v) {
                    std::string s = trimAscii(v.str());
                    if (!s.empty() && s != id) removed.push_back(s);
                });
                oldBucket["passwords"].forEachObject([&](std::string_view k, JsonVal v) {
                    std::string pw = trimAscii(v.str());
                    if (!k.empty() && k != id && !pw.empty()) passwords[std::string(k)] = pw;
                });
            }
        }
        removed.push_back(id);
        if (removed.size() > 64) removed.erase(removed.begin());

        auto bucket = viewer.addObj(key.c_str());
        auto recArr = bucket.addArr("recentIds");
        for (const auto& s : recent) recArr.push(s);
        auto remArr = bucket.addArr("removedIds");
        for (const auto& s : removed) remArr.push(s);
        auto pwObj = bucket.addObj("passwords");
        for (const auto& [k, v] : passwords) pwObj.set(k.c_str(), v);
    }, err);
}

bool fetchPublicPeers(std::string_view serverUrl, std::string_view serverKey, bool insecureTls,
                      std::vector<PublicPeer>& outPeers, std::string* err) {
    outPeers.clear();
    ParsedUrl u = crackServerUrl(serverUrl);
    if (!u.ok) {
        if (err) *err = "Invalid server URL";
        return false;
    }
    std::wstring path = u.basePath + L"/_api/peers";
    std::wstring hdrs = L"Accept: application/json\r\n";
    std::string key = trimAscii(serverKey);
    if (!key.empty()) {
        hdrs += L"X-TR-Key: " + i18n::toWide(key) + L"\r\n";
    }
    http::RequestOptions opts;
    opts.method = L"GET";
    opts.path = path.c_str();
    opts.headers = hdrs.c_str();
    opts.secure = u.secure;
    opts.insecureTls = insecureTls;
    auto resp = http::requestDirect(u.host.c_str(), u.port, opts, 3000, 3000, 3000, 5000);
    if (!resp.transportOk || resp.status != 200) {
        if (err) *err = resp.transportOk ? ("HTTP " + std::to_string(resp.status)) : "Could not reach server";
        return false;
    }
    auto doc = JsonDoc::parse(resp.body);
    if (!doc) {
        if (err) *err = "Invalid server response";
        return false;
    }
    JsonVal arr = doc.root()["devices"];
    if (!arr.isArray()) {
        if (err) *err = "Invalid device list";
        return false;
    }
    arr.forEachArray([&](JsonVal item) {
        if (!item.isObject()) return;
        PublicPeer p;
        p.id = trimAscii(item.str("id"));
        p.name = trimAscii(item.str("name"));
        if (p.name.empty()) p.name = p.id;
        p.platform = trimAscii(item.str("platform"));
        p.online = item.boolean("online", false);
        if (!p.id.empty()) outPeers.push_back(std::move(p));
    });
    return true;
}

bool loginPublicDevice(std::string_view serverUrl, std::string_view deviceId, std::string_view password,
                       bool insecureTls, std::string& outRedirectUrl, uint32_t* outStatus, std::string* err) {
    outRedirectUrl.clear();
    if (outStatus) *outStatus = 0;
    ParsedUrl u = crackServerUrl(serverUrl);
    std::string id = trimAscii(deviceId);
    if (!u.ok || id.empty()) {
        if (err) *err = "Invalid server URL or device ID";
        return false;
    }
    std::wstring path = u.basePath + L"/_login?id=" + i18n::toWide(urlEncode(id));
    std::string body = "id=" + urlEncode(id) + "&password=" + urlEncode(password);
    http::RequestOptions opts;
    opts.method = L"POST";
    opts.path = path.c_str();
    opts.headers = L"Content-Type: application/x-www-form-urlencoded\r\n";
    opts.body = body;
    opts.secure = u.secure;
    opts.insecureTls = insecureTls;
    opts.followRedirects = false;
    opts.responseHeaderName = L"Location";
    auto resp = http::requestDirect(u.host.c_str(), u.port, opts, 3000, 4000, 4000, 6000);
    if (outStatus) *outStatus = resp.status;
    if (!resp.transportOk) {
        if (err) *err = "Could not reach the HTTPS server";
        return false;
    }
    if (resp.status == 302 || resp.status == 303 || resp.status == 200) {
        std::string loc = i18n::toUtf8(resp.responseHeader);
        std::string base = normalizePublicServerUrl(serverUrl);
        if (loc.empty()) {
            outRedirectUrl = base + "/?id=" + urlEncode(id);
        } else if (loc.starts_with("/")) {
            outRedirectUrl = base + loc;
        } else {
            outRedirectUrl = loc;
        }
        return true;
    }
    if (err) {
        *err = (resp.status == 401 || resp.status == 403)
            ? "Device offline or incorrect password"
            : ("Login failed (HTTP " + std::to_string(resp.status) + ")");
    }
    return false;
}

void writePublicStatus(MutJsonVal out, const PublicConfig& cfg, const PublicIdentity& ident,
                       const std::string& status, const std::string& error, bool includeSecret) {
    out.set("enabled", cfg.enabled)
       .set("status", status)
       .set("serverUrl", cfg.serverUrl)
       .set("insecureTls", cfg.insecureTls);
    if (!error.empty()) out.set("error", error);
    if (!ident.deviceId.empty()) out.set("deviceId", ident.deviceId);
    if (includeSecret) {
        out.set("serverKey", cfg.serverKey);
        std::string effPw = !cfg.password.empty() ? cfg.password : ident.password;
        if (!effPw.empty()) out.set("effectivePassword", effPw);
    }
}

MutJsonDoc publicStatusDoc(const PublicConfig& cfg, const PublicIdentity& ident,
                           const std::string& status, const std::string& error, bool includeSecret) {
    auto doc = MutJsonDoc::object();
    writePublicStatus(doc.root(), cfg, ident, status, error, includeSecret);
    return doc;
}

} // namespace tv
