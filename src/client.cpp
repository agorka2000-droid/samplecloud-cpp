// Client: requests, OAuth device flow, token refresh, catalog and library calls.

#include "samplecloud/client.h"
#include "samplecloud/paths.h"

#include "json_util.h"
#include "unicode.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#ifndef SAMPLECLOUD_VERSION
#define SAMPLECLOUD_VERSION "0.0.0"
#endif

namespace samplecloud
{

using nlohmann::json;
using detail::Str;

const char* LibraryVersion() { return SAMPLECLOUD_VERSION; }
const char* ApiVersion() { return "2026-12-04"; }

namespace
{
const char* PlatformName()
{
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "Linux";
#endif
}

std::string ComputerName()
{
#if defined(_WIN32)
    wchar_t buf[256];
    DWORD n = 256;
    if (GetComputerNameExW(ComputerNameDnsHostname, buf, &n)) return detail::WideToUtf8(std::wstring(buf, n));
    return "Windows PC";
#else
    char buf[256] = {};
    if (gethostname(buf, sizeof buf - 1) == 0 && buf[0]) return buf;
    return PlatformName();
#endif
}

std::string NewIdempotencyKey()
{
    static thread_local std::mt19937_64 rng{std::random_device{}() ^ uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())};
    const uint64_t a = rng(), b = rng();
    char buf[40];
    std::snprintf(buf, sizeof buf, "%08x-%04x-4%03x-%04x-%012llx", unsigned(a >> 32), unsigned((a >> 16) & 0xFFFF), unsigned(a & 0xFFF),
                  unsigned(0x8000 | ((b >> 48) & 0x3FFF)), static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFULL));
    return buf;
}

std::string FormatNumber(double v)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

std::string Join(const std::vector<std::string>& v)
{
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : ",") + x;
    return s;
}

std::string TrimTrailingSlash(std::string s)
{
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

Error ApiError(const HttpResponse& resp)
{
    Error e;
    e.kind = Error::Kind::Api;
    e.status = resp.status;
    e.requestId = resp.Header("request-id");
    const json body = json::parse(resp.body, nullptr, false);
    if (!body.is_discarded() && body.is_object())
    {
        e.body = body;
        const std::string type = Str(body, "type");
        const size_t hash = type.find('#');
        if (hash != std::string::npos) e.code = type.substr(hash + 1);
        if (e.code.empty()) e.code = Str(body, "error");
        e.message = Str(body, "detail");
        if (e.message.empty()) e.message = Str(body, "title");
        if (e.message.empty()) e.message = Str(body, "error_description");
        if (e.requestId.empty()) e.requestId = Str(body, "request_id");
    }
    if (e.code.empty()) e.code = "http_" + std::to_string(resp.status);
    if (e.message.empty()) e.message = "HTTP " + std::to_string(resp.status);
    return e;
}

Error OAuthErrorFrom(int status, const json& body)
{
    Error e;
    e.kind = Error::Kind::OAuth;
    e.status = status;
    e.body = body;
    e.code = Str(body, "error", "http_" + std::to_string(status));
    e.message = Str(body, "error_description", e.code);
    return e;
}

template <class T, class F>
Page<T> ParsePage(const json& j, F parse)
{
    Page<T> page;
    if (const auto* data = detail::Field(j, "data"); data && data->is_array())
        for (const auto& item : *data) page.items.push_back(parse(item));
    page.hasMore = detail::Bool(j, "has_more");
    page.nextCursor = Str(j, "next_cursor");
    if (const auto* t = detail::Field(j, "total"); t && t->is_number()) page.total = t->get<int64_t>();
    if (const auto* f = detail::Field(j, "facets"); f && f->is_object())
        for (const auto& [facet, counts] : f->items())
            if (counts.is_object())
                for (const auto& [value, n] : counts.items())
                    if (n.is_number()) page.facets[facet][value] = n.template get<int64_t>(); // "template": GCC 11 sees n as dependent
    return page;
}

json TargetBody(const Target& t) { return json{{t.type == Target::Type::Pack ? "pack_id" : "asset_id", t.id}}; }
} // namespace

std::string NormalizeApiBase(const std::string& apiBase)
{
    std::string s = apiBase;
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    s = TrimTrailingSlash(s);
    if (s.size() >= 3 && s.compare(s.size() - 3, 3, "/v1") == 0) s.resize(s.size() - 3);
    return TrimTrailingSlash(s);
}

std::string AuthBaseFor(const std::string& apiBase)
{
    const std::string base = NormalizeApiBase(apiBase);
    const size_t scheme = base.find("://");
    if (scheme == std::string::npos) return base;
    const size_t hostStart = scheme + 3;
    const size_t pathStart = base.find('/', hostStart);
    std::string host = base.substr(hostStart, pathStart == std::string::npos ? std::string::npos : pathStart - hostStart);
    if (host.rfind("api.", 0) == 0) host = host.substr(4);
    return base.substr(0, hostStart) + host;
}

std::string TermsUrl(const Error& error) { return Str(error.body, "terms_url"); }

struct Client::OAuthReply
{
    int status = 0;
    json body;
};

Client::Client(ClientConfig config) : m_cfg(std::move(config))
{
    m_apiBase = NormalizeApiBase(m_cfg.apiBase);
    m_authBase = m_cfg.authBase.empty() ? AuthBaseFor(m_apiBase) : TrimTrailingSlash(m_cfg.authBase);
    if (!m_cfg.transport) m_cfg.transport = MakeDefaultTransport();
    if (!m_cfg.tokenStore) m_cfg.tokenStore = MakeMemoryTokenStore();
    if (m_cfg.deviceName.empty()) m_cfg.deviceName = ComputerName();
    m_userAgent = (m_cfg.userAgent.empty() ? std::string() : m_cfg.userAgent + " ") + "samplecloud-cpp/" + SAMPLECLOUD_VERSION + " (" +
                  PlatformName() + ")";
}

Client::~Client() = default;

int64_t Client::Now() const
{
    if (m_cfg.nowMs) return m_cfg.nowMs();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

bool Client::Sleep(int ms, const std::atomic<bool>* cancel) const
{
    if (m_cfg.sleep) return m_cfg.sleep(ms, cancel);
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end)
    {
        if (cancel && cancel->load()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(50, ms)));
    }
    return !(cancel && cancel->load());
}

Headers Client::BaseHeaders() const
{
    return {{"Accept", "application/json"}, {"User-Agent", m_userAgent}, {"SampleCloud-Version", ApiVersion()}};
}

// --- OAuth ---------------------------------------------------------------------------------------

Result<Client::OAuthReply> Client::OAuthPost(const std::string& path, const std::vector<std::pair<std::string, std::string>>& form)
{
    HttpRequest rq;
    rq.method = "POST";
    rq.url = m_authBase + path;
    rq.headers = BaseHeaders();
    rq.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    rq.body = FormEncode(form);
    auto resp = m_cfg.transport->Send(rq);
    if (!resp) return resp.error();
    OAuthReply r;
    r.status = resp->status;
    r.body = json::parse(resp->body, nullptr, false);
    if (r.body.is_discarded()) r.body = json::object();
    return r;
}

namespace
{
std::optional<Tokens> TokensFromReply(const json& j, int64_t now, const std::string& clientId)
{
    Tokens t;
    t.accessToken = Str(j, "access_token");
    if (t.accessToken.empty()) return std::nullopt;
    t.refreshToken = Str(j, "refresh_token");
    const int64_t expiresIn = detail::Int(j, "expires_in");
    t.expiresAtMs = expiresIn > 0 ? now + expiresIn * 1000 : 0;
    t.scope = Str(j, "scope");
    t.clientId = clientId;
    return t;
}
} // namespace

Result<void> Client::StoreTokenReply(const json& j)
{
    auto t = TokensFromReply(j, Now(), m_cfg.clientId);
    if (!t) return Error::Make(Error::Kind::Parse, "the token response has no access_token", "bad_response");
    std::lock_guard<std::mutex> lock(m_tokenMutex);
    m_tokens = *t;
    m_tokensLoaded = true;
    if (!m_cfg.tokenStore->Save(m_apiBase, *t)) return Error::Make(Error::Kind::Io, "could not save the session", "token_store");
    return {};
}

bool Client::IsSignedIn()
{
    std::lock_guard<std::mutex> lock(m_tokenMutex);
    if (!m_tokensLoaded)
    {
        m_tokens = m_cfg.tokenStore->Load(m_apiBase);
        m_tokensLoaded = true;
    }
    return m_tokens.has_value();
}

Result<DeviceAuthorization> Client::StartDeviceAuthorization() { return StartDeviceAuthorization(m_cfg.scopes); }

Result<DeviceAuthorization> Client::StartDeviceAuthorization(const std::string& scopes)
{
    if (m_cfg.clientId.empty()) return Error::Make(Error::Kind::InvalidArgument, "ClientConfig::clientId is not set", "no_client_id");
    auto r = OAuthPost("/oauth/device_authorization", {{"client_id", m_cfg.clientId},
                                                        {"scope", scopes.empty() ? m_cfg.scopes : scopes},
                                                        {"device_name", m_cfg.deviceName},
                                                        {"platform", PlatformName()}});
    if (!r) return r.error();
    if (r->status != 200) return OAuthErrorFrom(r->status, r->body);
    DeviceAuthorization a;
    a.deviceCode = Str(r->body, "device_code");
    a.userCode = Str(r->body, "user_code");
    a.verificationUri = Str(r->body, "verification_uri");
    a.verificationUriComplete = Str(r->body, "verification_uri_complete", a.verificationUri);
    a.intervalSeconds = std::max<int>(1, int(detail::Int(r->body, "interval", 5)));
    a.expiresAtMs = Now() + detail::Int(r->body, "expires_in", 600) * 1000;
    if (a.deviceCode.empty() || a.userCode.empty())
        return Error::Make(Error::Kind::Parse, "the device authorization response is incomplete", "bad_response");
    return a;
}

Result<DeviceAuthStatus> Client::PollDeviceAuthorization(DeviceAuthorization& auth)
{
    if (Now() >= auth.expiresAtMs) return DeviceAuthStatus::Expired;
    auto r = OAuthPost("/oauth/token", {{"grant_type", "urn:ietf:params:oauth:grant-type:device_code"},
                                        {"client_id", m_cfg.clientId},
                                        {"device_code", auth.deviceCode}});
    if (!r) return r.error();
    if (r->status == 200)
    {
        auto stored = StoreTokenReply(r->body);
        if (!stored) return stored.error();
        return DeviceAuthStatus::Approved;
    }
    const std::string code = Str(r->body, "error");
    if (code == "authorization_pending") return DeviceAuthStatus::Pending;
    if (code == "slow_down")
    {
        auth.intervalSeconds += 5;
        return DeviceAuthStatus::Pending;
    }
    if (code == "access_denied") return DeviceAuthStatus::Denied;
    if (code == "expired_token") return DeviceAuthStatus::Expired;
    return OAuthErrorFrom(r->status, r->body);
}

Result<void> Client::WaitForDeviceAuthorization(DeviceAuthorization& auth, const std::atomic<bool>* cancel)
{
    for (;;)
    {
        if (!Sleep(std::max(1, auth.intervalSeconds) * 1000, cancel)) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");
        auto st = PollDeviceAuthorization(auth);
        if (!st)
        {
            // A network hiccup while the user approves: keep polling until the code expires.
            if (st.error().kind == Error::Kind::Network && Now() < auth.expiresAtMs) continue;
            return st.error();
        }
        switch (*st)
        {
        case DeviceAuthStatus::Pending: continue;
        case DeviceAuthStatus::Approved: return {};
        case DeviceAuthStatus::Denied: return Error::Make(Error::Kind::OAuth, "the sign-in was refused", "access_denied");
        case DeviceAuthStatus::Expired: return Error::Make(Error::Kind::OAuth, "the sign-in code expired; start again", "expired_token");
        }
    }
}

Result<void> Client::SignInWithToken(const std::string& personalAccessToken)
{
    Tokens t;
    t.accessToken = personalAccessToken;
    {
        std::lock_guard<std::mutex> lock(m_tokenMutex);
        m_tokens = t;
        m_tokensLoaded = true;
    }
    auto me = Me();
    if (!me)
    {
        std::lock_guard<std::mutex> lock(m_tokenMutex);
        m_tokens.reset();
        return me.error();
    }
    if (!m_cfg.tokenStore->Save(m_apiBase, t)) return Error::Make(Error::Kind::Io, "could not save the session", "token_store");
    return {};
}

Result<void> Client::SignOut()
{
    std::string token;
    {
        std::lock_guard<std::mutex> lock(m_tokenMutex);
        if (!m_tokensLoaded) m_tokens = m_cfg.tokenStore->Load(m_apiBase);
        m_tokensLoaded = true;
        if (m_tokens) token = m_tokens->refreshToken.empty() ? m_tokens->accessToken : m_tokens->refreshToken;
        m_tokens.reset();
        m_cfg.tokenStore->Remove(m_apiBase);
    }
    if (!token.empty())
    {
        auto r = OAuthPost("/oauth/revoke", {{"token", token}, {"client_id", m_cfg.clientId}});
        (void)r; // best effort: the local session is gone either way
    }
    return {};
}

Result<std::string> Client::AccessToken(bool forceRefresh)
{
    std::lock_guard<std::mutex> lock(m_tokenMutex);
    return RefreshLocked(forceRefresh);
}

Result<std::string> Client::RefreshLocked(bool force)
{
    if (!m_tokensLoaded)
    {
        m_tokens = m_cfg.tokenStore->Load(m_apiBase);
        m_tokensLoaded = true;
    }
    if (!m_tokens) return Error::Make(Error::Kind::NotSignedIn, "not signed in", "not_signed_in");
    auto expiring = [this](const Tokens& t) { return t.expiresAtMs != 0 && Now() > t.expiresAtMs - 60000; };
    Tokens t = *m_tokens;
    if (!force && !expiring(t)) return t.accessToken;

    // Another instance (another plugin, another process) may have refreshed already.
    if (auto stored = m_cfg.tokenStore->Load(m_apiBase); stored && stored->accessToken != t.accessToken)
    {
        m_tokens = stored;
        if (!expiring(*stored)) return stored->accessToken;
        t = *stored;
    }
    if (t.refreshToken.empty())
    {
        if (force || t.expiresAtMs != 0)
        {
            m_tokens.reset();
            m_cfg.tokenStore->Remove(m_apiBase);
            return Error::Make(Error::Kind::NotSignedIn, "the token was rejected; sign in again", "not_signed_in");
        }
        return t.accessToken;
    }
    const std::string clientId = t.clientId.empty() ? m_cfg.clientId : t.clientId;
    auto r = OAuthPost("/oauth/token", {{"grant_type", "refresh_token"}, {"client_id", clientId}, {"refresh_token", t.refreshToken}});
    if (!r) return r.error();
    if (r->status == 200)
    {
        auto nt = TokensFromReply(r->body, Now(), clientId);
        if (!nt) return Error::Make(Error::Kind::Parse, "the token response has no access_token", "bad_response");
        if (nt->refreshToken.empty()) nt->refreshToken = t.refreshToken;
        m_tokens = *nt;
        m_cfg.tokenStore->Save(m_apiBase, *nt);
        return nt->accessToken;
    }
    const std::string code = Str(r->body, "error");
    if (code == "invalid_grant" || code == "invalid_client" || code == "unauthorized_client")
    {
        m_tokens.reset();
        m_cfg.tokenStore->Remove(m_apiBase);
        Error e = Error::Make(Error::Kind::NotSignedIn, Str(r->body, "error_description", "the session ended; sign in again"), "not_signed_in");
        e.status = r->status;
        e.body = r->body;
        return e;
    }
    return OAuthErrorFrom(r->status, r->body);
}

// --- requests ------------------------------------------------------------------------------------

Result<json> Client::Call(const std::string& method, const std::string& path, const std::vector<std::pair<std::string, std::string>>& query,
                          const json& body, Auth auth, const std::string& idempotencyKey, int* statusOut)
{
    HttpRequest rq;
    rq.method = method;
    rq.url = m_apiBase + path;
    std::vector<std::pair<std::string, std::string>> q;
    for (const auto& kv : query)
        if (!kv.second.empty()) q.push_back(kv);
    if (!q.empty()) rq.url += "?" + FormEncode(q);
    const Headers base = BaseHeaders();
    if (!body.is_null()) rq.body = body.dump();

    bool authRetried = false;
    int rateWaits = 0, netRetries = 0;
    // Optional auth falls back to an anonymous request whenever the token does not work out
    Auth mode = auth;
    for (;;)
    {
        rq.headers = base;
        if (!body.is_null()) rq.headers.emplace_back("Content-Type", "application/json");
        if (!idempotencyKey.empty()) rq.headers.emplace_back("Idempotency-Key", idempotencyKey);
        if (mode == Auth::Required)
        {
            auto token = AccessToken(false);
            if (!token) return token.error();
            rq.headers.emplace_back("Authorization", "Bearer " + *token);
        }
        else if (mode == Auth::Optional)
        {
            auto token = AccessToken(false);
            if (token)
                rq.headers.emplace_back("Authorization", "Bearer " + *token);
            else
                mode = Auth::None; // signed out, or the refresh failed: ask as anyone
        }
        // without a user's token the request names the app: the API asks every request for one or
        // the other, and limits requests with neither
        if (mode == Auth::None && !m_cfg.clientId.empty()) rq.headers.emplace_back("Client-Id", m_cfg.clientId);

        auto resp = m_cfg.transport->Send(rq);
        if (!resp)
        {
            const bool retryable = method == "GET" || !idempotencyKey.empty();
            if (resp.error().kind == Error::Kind::Network && retryable && netRetries < 2)
            {
                ++netRetries;
                Sleep(500 * netRetries, nullptr);
                continue;
            }
            return resp.error();
        }
        const int status = resp->status;
        if (status == 401 && mode == Auth::Optional)
        {
            // the server refused the token (expired, revoked): refresh once, then go anonymous
            if (!authRetried && AccessToken(true))
                authRetried = true;
            else
                mode = Auth::None;
            continue;
        }
        if (status == 401 && mode == Auth::Required && !authRetried)
        {
            authRetried = true;
            auto token = AccessToken(true);
            if (!token) return token.error();
            continue;
        }
        const std::string retryAfter = resp->Header("retry-after");
        if ((status == 429 || (status == 503 && !retryAfter.empty())) && rateWaits < 3)
        {
            int secs = std::atoi(retryAfter.c_str());
            secs = std::clamp(secs, 1, 120);
            ++rateWaits;
            Sleep(secs * 1000, nullptr);
            continue;
        }
        if (statusOut) *statusOut = status;
        if (!resp->IsSuccess()) return ApiError(*resp);
        if (resp->body.empty()) return json::object();
        json j = json::parse(resp->body, nullptr, false);
        if (j.is_discarded()) return Error::Make(Error::Kind::Parse, "the response is not JSON", "bad_response");
        return j;
    }
}

Result<User> Client::Me()
{
    auto j = Call("GET", "/v1/me", {}, nullptr, Auth::Required);
    if (!j) return j.error();
    return ParseUser(*j);
}

Result<Page<Asset>> Client::SearchAssets(const AssetQuery& query)
{
    std::vector<std::pair<std::string, std::string>> q = {
        {"q", query.q},
        {"kind", query.kind},
        {"pack", query.pack},
        {"sample_type", query.sampleType},
        {"instrument", Join(query.instruments)},
        {"genre", Join(query.genres)},
        {"mood", Join(query.moods)},
        {"tag", Join(query.tags)},
        {"attribute", Join(query.attributes)},
        {"include", query.includeFacets ? "facets" : ""},
        {"web_audio", query.webAudioOnly ? "true" : ""},
        {"sort", query.sort},
        {"bpm_min", query.bpmMin ? FormatNumber(*query.bpmMin) : std::string()},
        {"bpm_max", query.bpmMax ? FormatNumber(*query.bpmMax) : std::string()},
        {"key", query.key},
        {"limit", std::to_string(std::clamp(query.limit, 1, 100))},
        {"cursor", query.cursor},
    };
    q.insert(q.end(), query.extra.begin(), query.extra.end());
    // signed in, staff also see drafts (Asset::IsDraft); the catalog never needs the token
    auto j = Call("GET", "/v1/assets", q, nullptr, Auth::Optional);
    if (!j) return j.error();
    return ParsePage<Asset>(*j, ParseAsset);
}

Result<Asset> Client::GetAsset(const std::string& id)
{
    auto j = Call("GET", "/v1/assets/" + UrlEncode(id), {}, nullptr, Auth::Optional);
    if (!j) return j.error();
    return ParseAsset(*j);
}

Result<std::vector<TaxonomyFacet>> Client::GetTaxonomy(const std::string& lang)
{
    auto j = Call("GET", "/v1/taxonomy", {{"lang", lang}}, nullptr, Auth::None);
    if (!j) return j.error();
    std::vector<TaxonomyFacet> out;
    if (const auto* data = detail::Field(*j, "data"); data && data->is_array())
        for (const auto& f : *data) out.push_back(ParseTaxonomyFacet(f));
    return out;
}

Result<Page<Pack>> Client::ListPacks(const PackQuery& query)
{
    auto j = Call("GET", "/v1/packs",
                  {{"q", query.q}, {"publisher", query.publisher}, {"limit", std::to_string(std::clamp(query.limit, 1, 100))}, {"cursor", query.cursor}},
                  nullptr, Auth::None);
    if (!j) return j.error();
    return ParsePage<Pack>(*j, ParsePack);
}

Result<Pack> Client::GetPack(const std::string& idOrSlug)
{
    auto j = Call("GET", "/v1/packs/" + UrlEncode(idOrSlug), {}, nullptr, Auth::None);
    if (!j) return j.error();
    return ParsePack(*j);
}

Result<Page<LibraryItem>> Client::Library(const LibraryQuery& query)
{
    auto j = Call("GET", "/v1/me/library",
                  {{"limit", std::to_string(std::clamp(query.limit, 1, 200))},
                   {"cursor", query.cursor},
                   {"type", query.type},
                   {"include_revoked", query.includeRevoked ? "true" : ""}},
                  nullptr, Auth::Required);
    if (!j) return j.error();
    const std::string site = m_authBase;
    return ParsePage<LibraryItem>(*j, [&](const json& item) { return ParseLibraryItem(item, site); });
}

Result<AcquireResult> Client::Acquire(const Target& target, bool acceptTerms)
{
    if (target.id.empty()) return Error::Make(Error::Kind::InvalidArgument, "empty target id", "invalid_target");
    json body = TargetBody(target);
    if (acceptTerms) body["accept_terms"] = true;
    int status = 0;
    auto j = Call("POST", "/v1/acquisitions", {}, body, Auth::Required, NewIdempotencyKey(), &status);
    if (!j) return j.error();
    AcquireResult r;
    r.entitlement = ParseEntitlement(*j, m_authBase);
    r.created = status == 201;
    return r;
}

Result<DownloadManifest> Client::CreateDownload(const Target& target)
{
    if (target.id.empty()) return Error::Make(Error::Kind::InvalidArgument, "empty target id", "invalid_target");
    auto j = Call("POST", "/v1/downloads", {}, TargetBody(target), Auth::Required);
    if (!j) return j.error();
    return ParseManifest(*j);
}

// --- generation ----------------------------------------------------------------------------------

Result<std::vector<GenerationModel>> Client::GenerationModels(const std::string& purpose)
{
    auto j = Call("GET", "/v1/generation-models", {{"for", purpose}}, nullptr, Auth::None);
    if (!j) return j.error();
    std::vector<GenerationModel> out;
    if (const auto* data = detail::Field(*j, "data"); data && data->is_array())
        for (const auto& m : *data) out.push_back(ParseGenerationModel(m));
    return out;
}

Result<Generation> Client::CreateGeneration(const GenerationRequest& request)
{
    json body = {{"model", request.model}, {"prompt", request.prompt}};
    if (request.bars > 0) body["bars"] = request.bars; // a loop model: the length comes from bars and bpm
    else body["seconds"] = request.seconds;
    if (request.bpm > 0) body["bpm"] = request.bpm;
    if (!request.keyTonic.empty()) body["key"] = {{"tonic", request.keyTonic}, {"scale", request.keyScale.empty() ? "major" : request.keyScale}};
    if (!request.timeSignature.empty()) body["time_signature"] = request.timeSignature;
    if (!request.lyrics.empty()) body["lyrics"] = request.lyrics;
    if (request.seed) body["seed"] = *request.seed;
    if (request.zones)
        body["zones"] = {{"low", request.zones->low},
                         {"high", request.zones->high},
                         {"step", request.zones->step},
                         {"candidates", request.zones->candidates},
                         {"round_robins", request.zones->roundRobins}};
    if (request.extra.is_object())
        for (const auto& [name, value] : request.extra.items())
        {
            // "zones.low" -> {"zones": {"low": ...}}
            json* at = &body;
            size_t from = 0;
            for (size_t dot = name.find('.'); dot != std::string::npos; from = dot + 1, dot = name.find('.', from))
            {
                json& next = (*at)[name.substr(from, dot - from)];
                if (!next.is_object()) next = json::object();
                at = &next;
            }
            (*at)[name.substr(from)] = value;
        }
    auto j = Call("POST", "/v1/generations", {}, body, Auth::Required, NewIdempotencyKey());
    if (!j) return j.error();
    return ParseGeneration(*j);
}

Result<Generation> Client::GetGeneration(const std::string& id)
{
    if (id.empty()) return Error::Make(Error::Kind::InvalidArgument, "empty generation id", "invalid_id");
    auto j = Call("GET", "/v1/generations/" + UrlEncode(id), {}, nullptr, Auth::Required);
    if (!j) return j.error();
    return ParseGeneration(*j);
}

Result<GenerationList> Client::ListGenerations(int limit)
{
    auto j = Call("GET", "/v1/generations", {{"limit", std::to_string(std::clamp(limit, 1, 50))}}, nullptr, Auth::Required);
    if (!j) return j.error();
    GenerationList list;
    if (const auto* data = detail::Field(*j, "data"); data && data->is_array())
        for (const auto& g : *data) list.items.push_back(ParseGeneration(g));
    const json& u = detail::Obj(*j, "usage");
    list.usage.usedToday = int(detail::Int(u, "used_today"));
    list.usage.dailyLimit = int(detail::Int(u, "daily_limit"));
    list.usage.pending = int(detail::Int(u, "pending"));
    list.usage.maxPending = int(detail::Int(u, "max_pending"));
    return list;
}

Result<void> Client::DeleteGeneration(const std::string& id)
{
    if (id.empty()) return Error::Make(Error::Kind::InvalidArgument, "empty generation id", "invalid_id");
    auto j = Call("DELETE", "/v1/generations/" + UrlEncode(id), {}, nullptr, Auth::Required);
    if (!j) return j.error();
    return {};
}

Result<void> Client::DownloadGenerationAudio(const Generation& generation, const std::filesystem::path& file, const std::atomic<bool>* cancel)
{
    return DownloadGenerationFile(
        generation, [](const Generation& g) { return g.audioUrl; }, file, cancel);
}

Result<void> Client::DownloadGenerationZone(const Generation& generation, size_t zone, size_t version, const std::filesystem::path& file,
                                            const std::atomic<bool>* cancel)
{
    return DownloadGenerationFile(
        generation,
        [zone, version](const Generation& g) {
            return zone < g.zones.size() && version < g.zones[zone].audioUrls.size() ? g.zones[zone].audioUrls[version] : std::string();
        },
        file, cancel);
}

Result<void> Client::DownloadGenerationFile(const Generation& generation, const std::function<std::string(const Generation&)>& urlOf,
                                            const std::filesystem::path& file, const std::atomic<bool>* cancel)
{
    namespace fs = std::filesystem;
    std::string url = urlOf(generation);
    std::error_code ec;
    if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
    fs::path part = file;
    part += ".part";
    for (int attempt = 0;; ++attempt)
    {
        if (url.empty() || attempt > 0)
        {
            // no link yet, or it expired: the generation again gives a fresh one
            auto g = GetGeneration(generation.id);
            if (!g) return g.error();
            url = g->Done() ? urlOf(*g) : std::string();
            if (url.empty()) return Error::Make(Error::Kind::InvalidArgument, "the generation has no such audio (" + g->status + ")", "no_audio");
        }
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) return Error::Make(Error::Kind::Io, "cannot write " + PathToUtf8(part), "io");
        HttpRequest rq;
        rq.url = url;
        rq.headers = {{"User-Agent", m_userAgent}};
        rq.timeoutSeconds = 60;
        auto resp = m_cfg.transport->Execute(
            rq,
            [&](const char* data, size_t n) {
                out.write(data, std::streamsize(n));
                return bool(out);
            },
            cancel);
        out.close();
        if (!resp || !resp->IsSuccess() || out.fail())
        {
            fs::remove(part, ec);
            if (!resp) return resp.error();
            if (out.fail()) return Error::Make(Error::Kind::Io, "cannot write " + PathToUtf8(part) + " (disk full?)", "io");
            if ((resp->status == 403 || resp->status == 410) && attempt == 0) continue; // the link expired
            Error e = Error::Make(Error::Kind::Api, "HTTP " + std::to_string(resp->status) + " for the audio", "http_" + std::to_string(resp->status));
            e.status = resp->status;
            return e;
        }
        fs::rename(part, file, ec);
        if (ec)
        {
            fs::remove(file, ec);
            fs::rename(part, file, ec);
            if (ec) return Error::Make(Error::Kind::Io, "cannot write " + PathToUtf8(file), "io");
        }
        return {};
    }
}

// --- kits ----------------------------------------------------------------------------------------

namespace
{
json KitBody(const KitInput& in, bool partial)
{
    json b = json::object();
    if (!partial || !in.title.empty()) b["title"] = in.title;
    if (!partial || !in.visibility.empty()) b["visibility"] = in.visibility;
    if (!partial || !in.data.is_null()) b["data"] = in.data;
    if (in.description) b["description"] = *in.description;
    return b;
}

bool ValidId(const std::string& id)
{
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char c : id)
        if (!std::isalnum(c) && c != '_') return false;
    return true;
}

Error NotAnId(const std::string& what, const std::string& id)
{
    return Error::Make(Error::Kind::InvalidArgument, "not " + what + " id: " + id, "invalid_argument");
}

std::string AudioContentType(const std::filesystem::path& file)
{
    std::string ext = PathToUtf8(file.extension());
    for (auto& c : ext) c = char(std::tolower((unsigned char)c));
    if (ext == ".wav") return "audio/wav";
    if (ext == ".aif" || ext == ".aiff") return "audio/aiff";
    if (ext == ".flac") return "audio/flac";
    if (ext == ".mp3") return "audio/mpeg";
    if (ext == ".ogg") return "audio/ogg";
    if (ext == ".m4a") return "audio/mp4";
    return "application/octet-stream";
}
} // namespace

// --- the user's own packs ------------------------------------------------------------------

namespace
{
UserPackAddResult ParseAddResult(const json& j)
{
    UserPackAddResult r;
    r.added = detail::Strings(j, "added");
    r.present = detail::Strings(j, "present");
    r.skipped = detail::Strings(j, "skipped");
    return r;
}
} // namespace

Result<std::vector<UserPack>> Client::ListMyPacks(const std::string& assetId)
{
    std::vector<std::pair<std::string, std::string>> q;
    if (!assetId.empty()) q.push_back({"asset_id", assetId});
    auto j = Call("GET", "/v1/me/packs", q, nullptr, Auth::Required);
    if (!j) return j.error();
    std::vector<UserPack> out;
    if (const auto* data = detail::Field(*j, "data"); data && data->is_array())
        for (const auto& item : *data) out.push_back(ParseUserPack(item));
    return out;
}

Result<UserPack> Client::CreateMyPack(const std::string& title, const std::string& description, const std::string& visibility)
{
    json body = {{"title", title}, {"visibility", visibility.empty() ? "private" : visibility}};
    if (!description.empty()) body["description"] = description;
    auto j = Call("POST", "/v1/me/packs", {}, body, Auth::Required, NewIdempotencyKey());
    if (!j) return j.error();
    UserPack p = ParseUserPack(*j);
    if (p.id.empty()) return Error::Make(Error::Kind::Parse, "the server did not return the pack's id", "bad_response");
    return p;
}

// --- favorites and ratings ------------------------------------------------------------------

namespace
{
bool ValidTargetType(const std::string& t) { return t == "asset" || t == "pack"; }
} // namespace

Result<std::vector<std::string>> Client::ListFavoriteIds(const std::string& targetType, int max)
{
    if (!ValidTargetType(targetType)) return Error::Make(Error::Kind::InvalidArgument, "type must be asset or pack", "bad_type");
    std::vector<std::string> out;
    std::string cursor;
    while (int(out.size()) < max)
    {
        std::vector<std::pair<std::string, std::string>> q = {{"type", targetType}, {"limit", "500"}};
        if (!cursor.empty()) q.push_back({"cursor", cursor});
        auto j = Call("GET", "/v1/me/favorites", q, nullptr, Auth::Required);
        if (!j) return j.error();
        if (const auto* data = detail::Field(*j, "data"); data && data->is_array())
            for (const auto& f : *data)
                if (int(out.size()) < max) out.push_back(detail::Str(detail::Obj(f, "target"), "id"));
        cursor = detail::Str(*j, "next_cursor");
        if (!detail::Bool(*j, "has_more") || cursor.empty()) break;
    }
    return out;
}

Result<void> Client::SetFavorite(const std::string& targetType, const std::string& id, bool favorite)
{
    if (!ValidTargetType(targetType)) return Error::Make(Error::Kind::InvalidArgument, "type must be asset or pack", "bad_type");
    if (!ValidId(id)) return NotAnId("a sound or pack", id);
    auto j = Call(favorite ? "PUT" : "DELETE", "/v1/me/favorites/" + targetType + "/" + id, {}, nullptr, Auth::Required);
    if (!j) return j.error();
    return {};
}

Result<std::vector<UserRating>> Client::ListRatings(const std::string& targetType, int vote, int max)
{
    if (!ValidTargetType(targetType)) return Error::Make(Error::Kind::InvalidArgument, "type must be asset or pack", "bad_type");
    std::vector<UserRating> out;
    std::string cursor;
    while (int(out.size()) < max)
    {
        std::vector<std::pair<std::string, std::string>> q = {{"type", targetType}, {"limit", "500"}};
        if (vote == 1 || vote == -1) q.push_back({"vote", std::to_string(vote)});
        if (!cursor.empty()) q.push_back({"cursor", cursor});
        auto j = Call("GET", "/v1/me/ratings", q, nullptr, Auth::Required);
        if (!j) return j.error();
        if (const auto* data = detail::Field(*j, "data"); data && data->is_array())
            for (const auto& r : *data)
            {
                if (int(out.size()) >= max) break;
                UserRating u;
                u.targetType = detail::Str(detail::Obj(r, "target"), "type");
                u.targetId = detail::Str(detail::Obj(r, "target"), "id");
                u.stars = int(detail::Int(r, "stars"));
                u.vote = int(detail::Int(r, "vote"));
                u.updatedAt = detail::Str(r, "updated_at");
                out.push_back(std::move(u));
            }
        cursor = detail::Str(*j, "next_cursor");
        if (!detail::Bool(*j, "has_more") || cursor.empty()) break;
    }
    return out;
}

Result<RatingResult> Client::SetVote(const std::string& targetType, const std::string& id, int vote)
{
    if (!ValidTargetType(targetType)) return Error::Make(Error::Kind::InvalidArgument, "type must be asset or pack", "bad_type");
    if (!ValidId(id)) return NotAnId("a sound or pack", id);
    json body = json::object();
    body["vote"] = vote == 1 || vote == -1 ? json(vote) : json(nullptr);
    auto j = Call("PUT", "/v1/me/ratings/" + targetType + "/" + id, {}, body, Auth::Required);
    if (!j) return j.error();
    RatingResult r;
    r.stars = int(detail::Int(*j, "stars"));
    r.vote = int(detail::Int(*j, "vote"));
    r.likes = int(detail::Int(*j, "likes"));
    return r;
}

Result<void> Client::DeleteMyPack(const std::string& id)
{
    if (!ValidId(id)) return NotAnId("a pack", id);
    auto j = Call("DELETE", "/v1/me/packs/" + id, {}, nullptr, Auth::Required);
    if (!j) return j.error();
    return {};
}

Result<UserPackAddResult> Client::AddToMyPack(const std::string& packId, const std::vector<std::string>& assetIds)
{
    if (!ValidId(packId)) return NotAnId("a pack", packId);
    auto j = Call("POST", "/v1/me/packs/" + packId + "/items", {}, json{{"asset_ids", assetIds}}, Auth::Required);
    if (!j) return j.error();
    return ParseAddResult(*j);
}

Result<UserPackAddResult> Client::AddGenerationToMyPack(const std::string& packId, const std::string& generationId)
{
    if (!ValidId(packId)) return NotAnId("a pack", packId);
    if (!ValidId(generationId)) return NotAnId("a generation", generationId);
    auto j = Call("POST", "/v1/me/packs/" + packId + "/items", {}, json{{"generation_id", generationId}}, Auth::Required);
    if (!j) return j.error();
    return ParseAddResult(*j);
}

Result<std::vector<KitSummary>> Client::ListKits(const KitQuery& query, int* nextOffset)
{
    const bool mine = query.scope == "mine";
    const std::vector<std::pair<std::string, std::string>> q = {
        {"scope", mine ? "mine" : "public"},
        {"limit", std::to_string(std::clamp(query.limit, 1, 100))},
        {"offset", query.offset > 0 ? std::to_string(query.offset) : std::string()},
    };
    auto j = Call("GET", "/v1/kits", q, nullptr, mine ? Auth::Required : Auth::Optional);
    if (!j) return j.error();
    std::vector<KitSummary> out;
    if (const auto* data = detail::Field(*j, "data"); data && data->is_array())
        for (const auto& item : *data) out.push_back(ParseKitSummary(item));
    if (nextOffset) *nextOffset = int(detail::Int(*j, "next_offset", -1));
    return out;
}

Result<Kit> Client::GetKit(const std::string& id)
{
    if (!ValidId(id)) return NotAnId("a kit", id);
    auto j = Call("GET", "/v1/kits/" + id, {}, nullptr, Auth::Optional);
    if (!j) return j.error();
    return ParseKit(*j);
}

Result<std::string> Client::CreateKit(const KitInput& input)
{
    auto j = Call("POST", "/v1/kits", {}, KitBody(input, false), Auth::Required, NewIdempotencyKey());
    if (!j) return j.error();
    const std::string id = detail::Str(*j, "id");
    if (id.empty()) return Error::Make(Error::Kind::Parse, "the server did not return the kit's id", "bad_response");
    return id;
}

Result<void> Client::UpdateKit(const std::string& id, const KitInput& input)
{
    if (!ValidId(id)) return NotAnId("a kit", id);
    auto j = Call("PATCH", "/v1/kits/" + id, {}, KitBody(input, true), Auth::Required);
    if (!j) return j.error();
    return {};
}

Result<void> Client::DeleteKit(const std::string& id)
{
    if (!ValidId(id)) return NotAnId("a kit", id);
    auto j = Call("DELETE", "/v1/kits/" + id, {}, nullptr, Auth::Required);
    if (!j) return j.error();
    return {};
}

Result<KitUpload> Client::GetKitUpload(const std::string& id)
{
    if (!ValidId(id)) return NotAnId("an upload", id);
    auto j = Call("GET", "/v1/kits/uploads/" + id, {}, nullptr, Auth::Required);
    if (!j) return j.error();
    return ParseKitUpload(*j);
}

Result<KitUpload> Client::UploadKitSound(const std::filesystem::path& file, bool rightsConfirmed,
                                         const std::atomic<bool>* cancel, int timeoutSeconds)
{
    if (!rightsConfirmed)
        return Error::Make(Error::Kind::InvalidArgument,
                           "the user has to confirm they made the sound or may share it", "rights_required");
    std::string bytes;
    {
        std::ifstream in(file, std::ios::binary);
        if (!in) return Error::Make(Error::Kind::Io, "cannot read " + PathToUtf8(file), "io");
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (in.bad()) return Error::Make(Error::Kind::Io, "cannot read " + PathToUtf8(file), "io");
    }
    if (bytes.empty()) return Error::Make(Error::Kind::InvalidArgument, PathToUtf8(file.filename()) + " is empty", "invalid_argument");

    // 1. Ask for a place to put the file.
    const json body = {{"filename", PathToUtf8(file.filename())},
                       {"content_type", AudioContentType(file)},
                       {"size_bytes", int64_t(bytes.size())},
                       {"rights", true}};
    auto created = Call("POST", "/v1/kits/uploads", {}, body, Auth::Required, NewIdempotencyKey());
    if (!created) return created.error();
    KitUpload up = ParseKitUpload(*created);
    const std::string putUrl = detail::Str(*created, "put_url");
    if (!ValidId(up.id) || putUrl.empty())
        return Error::Make(Error::Kind::Parse, "the server did not say where to upload the file", "bad_response");

    // 2. Put it there (a signed storage URL: no token, only the headers the server gave).
    HttpRequest put;
    put.method = "PUT";
    put.url = putUrl;
    if (const auto* h = detail::Field(*created, "headers"); h && h->is_object())
        for (auto it = h->begin(); it != h->end(); ++it)
            if (it.value().is_string()) put.headers.emplace_back(it.key(), it.value().get<std::string>());
    put.body = std::move(bytes);
    put.timeoutSeconds = 120;
    auto putResp = m_cfg.transport->Send(put, cancel);
    if (!putResp) return putResp.error();
    if (!putResp->IsSuccess())
    {
        Error e = Error::Make(Error::Kind::Api, "HTTP " + std::to_string(putResp->status) + " uploading the file", "upload_failed");
        e.status = putResp->status;
        return e;
    }

    // 3. Tell the server, then wait until it has made a sound of it.
    auto done = Call("POST", "/v1/kits/uploads/" + up.id + "/complete", {}, json::object(), Auth::Required, NewIdempotencyKey());
    if (!done) return done.error();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::max(timeoutSeconds, 1));
    for (int wait = 500;; wait = std::min(wait * 2, 3000))
    {
        auto st = GetKitUpload(up.id);
        if (!st) return st.error();
        st->usedBytes = st->usedBytes ? st->usedBytes : up.usedBytes;
        st->quotaBytes = st->quotaBytes ? st->quotaBytes : up.quotaBytes;
        if (!st->assetId.empty() && (st->status == "ready" || st->status.empty())) return *st;
        if (st->status == "failed")
            return Error::Make(Error::Kind::Api, st->error.empty() ? "the server could not use the file" : st->error, "upload_failed");
        if (std::chrono::steady_clock::now() >= deadline)
        {
            Error e = Error::Make(Error::Kind::Api, "the upload is still being processed", "upload_pending");
            e.body = {{"upload_id", up.id}};
            return e;
        }
        if (!Sleep(wait, cancel)) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");
    }
}

} // namespace samplecloud
