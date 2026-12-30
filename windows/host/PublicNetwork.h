#pragma once
#include "Json.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tv {

struct PublicConfig {
    bool enabled = false;
    std::string serverUrl;
    std::string serverKey;
    std::string password;
    bool insecureTls = false;
};

struct PublicIdentity {
    std::string deviceId;
    std::string password;
};

struct PublicPeer {
    std::string id;
    std::string name;
    std::string platform;
    bool online = false;
    bool hasSavedPassword = false;
    std::string savedPassword;
};

std::string generatePublicPassword(std::string* err = nullptr);
std::string normalizePublicServerUrl(std::string_view raw);
bool isValidPublicServerUrl(std::string_view url);
bool parsePublicServerInfo(std::string_view text, std::string& url, std::string& key);
bool parsePublicDeviceInfo(std::string_view text, std::string& outId, std::string& outPw, std::string& outUrl);

std::wstring publicIdentityPath();
PublicConfig parsePublicConfig(JsonVal root);
PublicConfig loadPublicConfig();
bool savePublicConfig(const PublicConfig& cfg, std::string* err = nullptr);
PublicIdentity loadPublicIdentity();

std::vector<PublicPeer> loadPublicViewerPeers(std::string_view serverUrl, const std::vector<PublicPeer>& remotePeers);
bool recordPublicViewerConnected(std::string_view serverUrl, std::string_view deviceId,
                                 std::string_view password, bool updatePassword, std::string* err = nullptr);
bool removePublicViewerPeer(std::string_view serverUrl, std::string_view deviceId, std::string* err = nullptr);

bool fetchPublicPeers(std::string_view serverUrl, std::string_view serverKey, bool insecureTls,
                      std::vector<PublicPeer>& outPeers, std::string* err = nullptr);
bool loginPublicDevice(std::string_view serverUrl, std::string_view deviceId, std::string_view password,
                       bool insecureTls, std::string& outRedirectUrl, uint32_t* outStatus = nullptr,
                       std::string* err = nullptr);

void writePublicStatus(MutJsonVal out, const PublicConfig& cfg, const PublicIdentity& ident,
                       const std::string& status, const std::string& error, bool includeSecret);
MutJsonDoc publicStatusDoc(const PublicConfig& cfg, const PublicIdentity& ident,
                           const std::string& status, const std::string& error, bool includeSecret);

} // namespace tv
