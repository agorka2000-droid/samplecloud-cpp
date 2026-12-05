#pragma once
// Sign-in state: the token pair of one user, where it is kept, and the device authorization
// (RFC 8628) a client shows while the user approves it in the browser.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace samplecloud
{

struct Tokens
{
    std::string accessToken;  ///< "sc_at_..." (or a personal access token "sc_pat_...")
    std::string refreshToken; ///< "sc_rt_..."; empty for a personal access token
    int64_t expiresAtMs = 0;  ///< ms since the Unix epoch; 0 = does not expire
    std::string scope;        ///< space-separated
    std::string clientId;
};

/// Where a client keeps its tokens between runs. Shared by every instance of the client on the
/// machine (all plugin instances, all plugin formats); keyed by the API base URL.
class TokenStore
{
public:
    virtual ~TokenStore() = default;
    virtual std::optional<Tokens> Load(const std::string& apiBase) = 0;
    virtual bool Save(const std::string& apiBase, const Tokens& tokens) = 0;
    virtual bool Remove(const std::string& apiBase) = 0;
};

/// The OS credential store: Windows Credential Manager, macOS Keychain; on Linux a file with
/// mode 0600 under $XDG_CONFIG_HOME/samplecloud-cpp/<appName>/. `appName` separates products
/// that use different OAuth clients ("SampleCloud Player").
std::shared_ptr<TokenStore> MakeDefaultTokenStore(const std::string& appName);
/// A JSON file (mode 0600 where the OS has modes). Written atomically.
std::shared_ptr<TokenStore> MakeFileTokenStore(const std::string& filePath);
/// Keeps tokens in memory only (tests, or hosts that persist them themselves).
std::shared_ptr<TokenStore> MakeMemoryTokenStore();

/// A pending device sign-in: show userCode and open verificationUriComplete in the browser.
struct DeviceAuthorization
{
    std::string deviceCode; ///< secret, never show it
    std::string userCode;   ///< "BCDF-GHJK", show it
    std::string verificationUri;
    std::string verificationUriComplete; ///< the page with the code filled in
    int intervalSeconds = 5;             ///< poll no faster than this
    int64_t expiresAtMs = 0;
};

enum class DeviceAuthStatus
{
    Pending,  ///< not approved yet: poll again after intervalSeconds
    Approved, ///< tokens are stored; the client is signed in
    Denied,   ///< the user refused, or this account may not use the app
    Expired,  ///< took too long: start again
};

} // namespace samplecloud
