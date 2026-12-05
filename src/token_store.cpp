// Token stores: memory, JSON file, Windows Credential Manager, macOS Keychain.

#include "samplecloud/auth.h"
#include "samplecloud/paths.h"

#include "json_util.h"
#include "unicode.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincred.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace samplecloud
{

namespace fs = std::filesystem;
using nlohmann::json;

namespace
{
json ToJson(const Tokens& t)
{
    json j = {{"access_token", t.accessToken}, {"scope", t.scope}, {"client_id", t.clientId}};
    j["refresh_token"] = t.refreshToken.empty() ? json(nullptr) : json(t.refreshToken);
    j["expires_at"] = t.expiresAtMs ? json(t.expiresAtMs) : json(nullptr);
    return j;
}

std::optional<Tokens> FromJson(const json& j)
{
    Tokens t;
    t.accessToken = detail::Str(j, "access_token");
    if (t.accessToken.empty()) return std::nullopt;
    t.refreshToken = detail::Str(j, "refresh_token");
    t.expiresAtMs = detail::Int(j, "expires_at");
    t.scope = detail::Str(j, "scope");
    t.clientId = detail::Str(j, "client_id");
    return t;
}

std::optional<json> ParseJson(const std::string& s)
{
    json j = json::parse(s, nullptr, false);
    if (j.is_discarded()) return std::nullopt;
    return j;
}

// --- memory -----------------------------------------------------------------------------------

class MemoryTokenStore final : public TokenStore
{
public:
    std::optional<Tokens> Load(const std::string& apiBase) override
    {
        std::lock_guard<std::mutex> l(m_mutex);
        auto it = m_tokens.find(apiBase);
        if (it == m_tokens.end()) return std::nullopt;
        return it->second;
    }
    bool Save(const std::string& apiBase, const Tokens& tokens) override
    {
        std::lock_guard<std::mutex> l(m_mutex);
        m_tokens[apiBase] = tokens;
        return true;
    }
    bool Remove(const std::string& apiBase) override
    {
        std::lock_guard<std::mutex> l(m_mutex);
        m_tokens.erase(apiBase);
        return true;
    }

private:
    std::mutex m_mutex;
    std::map<std::string, Tokens> m_tokens;
};

// --- file ---------------------------------------------------------------------------------------

class FileTokenStore final : public TokenStore
{
public:
    explicit FileTokenStore(fs::path file) : m_file(std::move(file)) {}

    std::optional<Tokens> Load(const std::string& apiBase) override
    {
        std::lock_guard<std::mutex> l(m_mutex);
        const json all = Read();
        const json& s = detail::Obj(detail::Obj(all, "sessions"), apiBase.c_str());
        return FromJson(s);
    }

    bool Save(const std::string& apiBase, const Tokens& tokens) override
    {
        std::lock_guard<std::mutex> l(m_mutex);
        json all = Read();
        if (!all.is_object()) all = json::object();
        all["version"] = 1;
        if (!all["sessions"].is_object()) all["sessions"] = json::object();
        all["sessions"][apiBase] = ToJson(tokens);
        return Write(all);
    }

    bool Remove(const std::string& apiBase) override
    {
        std::lock_guard<std::mutex> l(m_mutex);
        json all = Read();
        if (!all.is_object() || !all["sessions"].is_object()) return true;
        all["sessions"].erase(apiBase);
        if (all["sessions"].empty())
        {
            std::error_code ec;
            fs::remove(m_file, ec);
            return !ec;
        }
        return Write(all);
    }

private:
    json Read() const
    {
        std::ifstream f(m_file, std::ios::binary);
        if (!f) return json::object();
        std::stringstream ss;
        ss << f.rdbuf();
        auto j = ParseJson(ss.str());
        return j && j->is_object() ? *j : json::object();
    }

    bool Write(const json& all) const
    {
        std::error_code ec;
        fs::create_directories(m_file.parent_path(), ec);
        const std::string text = all.dump(2) + "\n";
        fs::path tmp = m_file;
        tmp += ".tmp";
#if defined(_WIN32)
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f << text;
            if (!f) return false;
        }
#else
        chmod(m_file.parent_path().c_str(), 0700);
        const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) return false;
        size_t done = 0;
        while (done < text.size())
        {
            const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
            if (n <= 0)
            {
                ::close(fd);
                return false;
            }
            done += size_t(n);
        }
        ::close(fd);
#endif
        fs::rename(tmp, m_file, ec);
        return !ec;
    }

    fs::path m_file;
    std::mutex m_mutex;
};

#if defined(_WIN32)
// --- Windows Credential Manager --------------------------------------------------------------

class WinCredTokenStore final : public TokenStore
{
public:
    explicit WinCredTokenStore(std::string appName) : m_app(std::move(appName)) {}

    std::optional<Tokens> Load(const std::string& apiBase) override
    {
        PCREDENTIALW cred = nullptr;
        if (!CredReadW(Target(apiBase).c_str(), CRED_TYPE_GENERIC, 0, &cred)) return std::nullopt;
        const std::string blob(reinterpret_cast<const char*>(cred->CredentialBlob), cred->CredentialBlobSize);
        CredFree(cred);
        auto j = ParseJson(blob);
        return j ? FromJson(*j) : std::nullopt;
    }

    bool Save(const std::string& apiBase, const Tokens& tokens) override
    {
        const std::wstring target = Target(apiBase);
        std::string blob = ToJson(tokens).dump();
        std::wstring user = L"samplecloud";
        CREDENTIALW c{};
        c.Type = CRED_TYPE_GENERIC;
        c.TargetName = const_cast<LPWSTR>(target.c_str());
        c.CredentialBlobSize = DWORD(blob.size());
        c.CredentialBlob = reinterpret_cast<LPBYTE>(blob.data());
        c.Persist = CRED_PERSIST_LOCAL_MACHINE;
        c.UserName = user.data();
        return CredWriteW(&c, 0) != FALSE;
    }

    bool Remove(const std::string& apiBase) override
    {
        return CredDeleteW(Target(apiBase).c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    }

private:
    std::wstring Target(const std::string& apiBase) const { return detail::Utf8ToWide("samplecloud-cpp/" + m_app + "/" + apiBase); }
    std::string m_app;
};
#endif

#if defined(__APPLE__)
// --- macOS Keychain ----------------------------------------------------------------------------

class CF
{
public:
    explicit CF(CFTypeRef r = nullptr) : m_r(r) {}
    ~CF()
    {
        if (m_r) CFRelease(m_r);
    }
    CF(const CF&) = delete;
    CF& operator=(const CF&) = delete;
    CFTypeRef get() const { return m_r; }

private:
    CFTypeRef m_r;
};

CFStringRef MakeString(const std::string& s)
{
    return CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(s.data()), CFIndex(s.size()), kCFStringEncodingUTF8, false);
}

class KeychainTokenStore final : public TokenStore
{
public:
    explicit KeychainTokenStore(std::string appName) : m_service("samplecloud-cpp/" + appName) {}

    std::optional<Tokens> Load(const std::string& apiBase) override
    {
        CF service(MakeString(m_service)), account(MakeString(apiBase));
        const void* keys[] = {kSecClass, kSecAttrService, kSecAttrAccount, kSecReturnData, kSecMatchLimit};
        const void* values[] = {kSecClassGenericPassword, service.get(), account.get(), kCFBooleanTrue, kSecMatchLimitOne};
        CF query(CFDictionaryCreate(nullptr, keys, values, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
        CFTypeRef result = nullptr;
        if (SecItemCopyMatching(static_cast<CFDictionaryRef>(query.get()), &result) != errSecSuccess || !result) return std::nullopt;
        CF data(result);
        const auto* d = static_cast<CFDataRef>(data.get());
        const std::string blob(reinterpret_cast<const char*>(CFDataGetBytePtr(d)), size_t(CFDataGetLength(d)));
        auto j = ParseJson(blob);
        return j ? FromJson(*j) : std::nullopt;
    }

    bool Save(const std::string& apiBase, const Tokens& tokens) override
    {
        const std::string blob = ToJson(tokens).dump();
        CF service(MakeString(m_service)), account(MakeString(apiBase));
        CF data(CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(blob.data()), CFIndex(blob.size())));
        const void* qk[] = {kSecClass, kSecAttrService, kSecAttrAccount};
        const void* qv[] = {kSecClassGenericPassword, service.get(), account.get()};
        CF query(CFDictionaryCreate(nullptr, qk, qv, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
        const void* uk[] = {kSecValueData};
        const void* uv[] = {data.get()};
        CF update(CFDictionaryCreate(nullptr, uk, uv, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
        OSStatus st = SecItemUpdate(static_cast<CFDictionaryRef>(query.get()), static_cast<CFDictionaryRef>(update.get()));
        if (st == errSecItemNotFound)
        {
            const void* ak[] = {kSecClass, kSecAttrService, kSecAttrAccount, kSecValueData, kSecAttrAccessible};
            const void* av[] = {kSecClassGenericPassword, service.get(), account.get(), data.get(), kSecAttrAccessibleAfterFirstUnlock};
            CF add(CFDictionaryCreate(nullptr, ak, av, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
            st = SecItemAdd(static_cast<CFDictionaryRef>(add.get()), nullptr);
        }
        return st == errSecSuccess;
    }

    bool Remove(const std::string& apiBase) override
    {
        CF service(MakeString(m_service)), account(MakeString(apiBase));
        const void* qk[] = {kSecClass, kSecAttrService, kSecAttrAccount};
        const void* qv[] = {kSecClassGenericPassword, service.get(), account.get()};
        CF query(CFDictionaryCreate(nullptr, qk, qv, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
        const OSStatus st = SecItemDelete(static_cast<CFDictionaryRef>(query.get()));
        return st == errSecSuccess || st == errSecItemNotFound;
    }

private:
    std::string m_service;
};
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
fs::path ConfigHome()
{
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) return x;
    if (const char* h = std::getenv("HOME"); h && *h) return fs::path(h) / ".config";
    return fs::temp_directory_path();
}
#endif
} // namespace

std::shared_ptr<TokenStore> MakeMemoryTokenStore() { return std::make_shared<MemoryTokenStore>(); }

std::shared_ptr<TokenStore> MakeFileTokenStore(const std::string& filePath)
{
    return std::make_shared<FileTokenStore>(PathFromUtf8(filePath));
}

std::shared_ptr<TokenStore> MakeDefaultTokenStore(const std::string& appName)
{
#if defined(_WIN32)
    return std::make_shared<WinCredTokenStore>(appName);
#elif defined(__APPLE__)
    return std::make_shared<KeychainTokenStore>(appName);
#else
    return std::make_shared<FileTokenStore>(ConfigHome() / "samplecloud-cpp" / PathFromUtf8(SafeName(appName, "app")) /
                                            "credentials.json");
#endif
}

} // namespace samplecloud
