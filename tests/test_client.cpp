// Client against recorded server responses: device flow, refresh, catalog, acquisitions, errors.

#include "fake_transport.h"
#include "test.h"

#include "samplecloud/client.h"

#include <filesystem>
#include <fstream>

using namespace samplecloud;
using sctest::FakeTransport;
using sctest::Json;

namespace
{
const char* kApi = "https://api.sample.cloud";
const char* kAuth = "https://sample.cloud";

struct Env
{
    std::shared_ptr<FakeTransport> http = std::make_shared<FakeTransport>();
    std::shared_ptr<TokenStore> store = MakeMemoryTokenStore();
    int64_t now = 1796466000000LL;
    int slept = 0;

    ClientConfig Config()
    {
        ClientConfig c;
        c.clientId = "app_01TESTTESTTESTTESTTESTTEST";
        c.userAgent = "Test/1.0";
        c.deviceName = "test-pc";
        c.transport = http;
        c.tokenStore = store;
        c.nowMs = [this] { return now; };
        c.sleep = [this](int ms, const std::atomic<bool>* cancel) {
            slept += ms;
            now += ms;
            return !(cancel && cancel->load());
        };
        return c;
    }

    void SignedIn(int64_t expiresInMs = 3600000)
    {
        Tokens t;
        t.accessToken = "sc_at_old";
        t.refreshToken = "sc_rt_old";
        t.expiresAtMs = now + expiresInMs;
        t.clientId = "app_01TESTTESTTESTTESTTESTTEST";
        store->Save(kApi, t);
    }
};

std::string Header(const HttpRequest& rq, const std::string& name)
{
    for (const auto& h : rq.headers)
        if (h.first == name) return h.second;
    return {};
}

const char* kTokenReply = R"({"access_token":"sc_at_new","token_type":"Bearer","expires_in":3600,"refresh_token":"sc_rt_new","scope":"profile:read downloads"})";
} // namespace

TEST("device flow: pending, slow_down, approved")
{
    Env env;
    env.http->On(std::string("POST ") + kAuth + "/oauth/device_authorization",
                 Json(200, R"({"device_code":"dc123","user_code":"BCDF-GHJK","verification_uri":"https://sample.cloud/device",
                     "verification_uri_complete":"https://sample.cloud/device?user_code=BCDF-GHJK","expires_in":600,"interval":5})"));
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(400, R"({"error":"authorization_pending"})"));
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(400, R"({"error":"slow_down"})"));
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(200, kTokenReply));
    Client client(env.Config());
    CHECK(!client.IsSignedIn());

    auto da = client.StartDeviceAuthorization();
    REQUIRE(da);
    CHECK_EQ(da->userCode, "BCDF-GHJK");
    CHECK_EQ(da->verificationUriComplete, "https://sample.cloud/device?user_code=BCDF-GHJK");
    CHECK_EQ(da->intervalSeconds, 5);
    const auto start = env.http->Requests().back();
    CHECK(start.body.find("client_id=app_01TESTTESTTESTTESTTESTTEST") != std::string::npos);
    CHECK(start.body.find("scope=profile%3Aread%20catalog%3Aread") != std::string::npos);
    CHECK(start.body.find("device_name=test-pc") != std::string::npos);
    CHECK_EQ(Header(start, "Content-Type"), "application/x-www-form-urlencoded");

    auto r = client.WaitForDeviceAuthorization(*da);
    REQUIRE(r);
    CHECK_EQ(da->intervalSeconds, 10); // slow_down added 5 s
    CHECK_EQ(env.slept, 5000 + 5000 + 10000);
    CHECK(client.IsSignedIn());
    auto stored = env.store->Load(kApi);
    REQUIRE(stored);
    CHECK_EQ(stored->accessToken, "sc_at_new");
    CHECK_EQ(stored->refreshToken, "sc_rt_new");
    CHECK_EQ(stored->expiresAtMs, env.now + 3600000);
    CHECK(env.http->Requests().back().body.find("grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code") != std::string::npos);
}

TEST("device flow: denied and expired")
{
    Env env;
    env.http->On(std::string("POST ") + kAuth + "/oauth/device_authorization",
                 Json(200, R"({"device_code":"d","user_code":"BBBB-CCCC","verification_uri":"u","expires_in":600,"interval":1})"));
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(400, R"({"error":"access_denied"})"));
    Client client(env.Config());
    auto da = client.StartDeviceAuthorization();
    REQUIRE(da);
    auto r = client.WaitForDeviceAuthorization(*da);
    CHECK(!r);
    CHECK(r.error().Is("access_denied"));

    DeviceAuthorization old = *da;
    old.expiresAtMs = env.now - 1;
    auto st = client.PollDeviceAuthorization(old);
    REQUIRE(st);
    CHECK(*st == DeviceAuthStatus::Expired);
}

TEST("device flow with other scopes")
{
    Env env;
    env.http->On(std::string("POST ") + kAuth + "/oauth/device_authorization",
                 Json(400, R"({"error":"invalid_scope","error_description":"not allowed for this app: presets:write"})"));
    Client client(env.Config());
    auto da = client.StartDeviceAuthorization("profile:read presets:write");
    CHECK(!da);
    CHECK(da.error().Is("invalid_scope"));
    const auto sent = env.http->Requests();
    REQUIRE(!sent.empty());
    CHECK(sent.back().body.find("scope=profile%3Aread%20presets%3Awrite") != std::string::npos);
}

TEST("device flow needs a client id")
{
    Env env;
    auto cfg = env.Config();
    cfg.clientId.clear();
    Client client(cfg);
    auto da = client.StartDeviceAuthorization();
    CHECK(!da);
    CHECK(da.error().kind == Error::Kind::InvalidArgument);
}

TEST("requests carry the version, user agent and bearer token")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/me",
                 Json(200, R"({"id":"usr_1","object":"user","name":"Oleg","handle":null,"token":{"type":"oauth","scopes":["profile:read"]}})"));
    Client client(env.Config());
    auto me = client.Me();
    REQUIRE(me);
    CHECK_EQ(me->id, "usr_1");
    CHECK_EQ(me->name, "Oleg");
    CHECK(me->handle.empty());
    CHECK(me->scopes.size() == 1);
    const auto rq = env.http->Requests().back();
    CHECK_EQ(Header(rq, "Authorization"), "Bearer sc_at_old");
    CHECK_EQ(Header(rq, "SampleCloud-Version"), "2026-12-04");
    CHECK(Header(rq, "User-Agent").rfind("Test/1.0 samplecloud-cpp/", 0) == 0);
}

TEST("an access token about to expire is refreshed first")
{
    Env env;
    env.SignedIn(30000); // expires in 30 s: inside the one-minute margin
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(200, kTokenReply));
    env.http->On(std::string("GET ") + kApi + "/v1/me", Json(200, R"({"id":"usr_1"})"));
    Client client(env.Config());
    REQUIRE(client.Me());
    const auto rqs = env.http->Requests();
    REQUIRE(rqs.size() == 2);
    CHECK(rqs[0].body.find("grant_type=refresh_token") != std::string::npos);
    CHECK(rqs[0].body.find("refresh_token=sc_rt_old") != std::string::npos);
    CHECK_EQ(Header(rqs[1], "Authorization"), "Bearer sc_at_new");
    CHECK_EQ(env.store->Load(kApi)->refreshToken, "sc_rt_new");
}

TEST("a 401 refreshes once and repeats the request")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/me", Json(401, R"({"type":"about:blank","title":"Unauthorized","status":401})"));
    env.http->On(std::string("GET ") + kApi + "/v1/me", Json(200, R"({"id":"usr_1"})"));
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(200, kTokenReply));
    Client client(env.Config());
    auto me = client.Me();
    REQUIRE(me);
    CHECK_EQ(env.http->Count("GET https://api.sample.cloud/v1/me"), 2);
    CHECK_EQ(env.http->Count("POST https://sample.cloud/oauth/token"), 1);
}

TEST("a rejected refresh token signs the client out")
{
    Env env;
    env.SignedIn(0 - 1000); // already expired
    env.http->On(std::string("POST ") + kAuth + "/oauth/token",
                 Json(400, R"({"error":"invalid_grant","error_description":"refresh token reuse; sign in again"})"));
    Client client(env.Config());
    auto me = client.Me();
    CHECK(!me);
    CHECK(me.error().kind == Error::Kind::NotSignedIn);
    CHECK(!env.store->Load(kApi));
    CHECK(!client.IsSignedIn());
}

TEST("a token refreshed by another process is picked up")
{
    Env env;
    env.SignedIn(30000);
    Client client(env.Config());
    CHECK(client.IsSignedIn()); // loads sc_at_old
    Tokens other;
    other.accessToken = "sc_at_other";
    other.refreshToken = "sc_rt_other";
    other.expiresAtMs = env.now + 3600000;
    env.store->Save(kApi, other);
    env.http->On(std::string("GET ") + kApi + "/v1/me", Json(200, R"({"id":"usr_1"})"));
    REQUIRE(client.Me());
    CHECK_EQ(env.http->Count("POST"), 0);
    CHECK_EQ(Header(env.http->Requests().back(), "Authorization"), "Bearer sc_at_other");
}

TEST("not signed in")
{
    Env env;
    Client client(env.Config());
    auto lib = client.Library({});
    CHECK(!lib);
    CHECK(lib.error().kind == Error::Kind::NotSignedIn);
    CHECK(env.http->Requests().empty());
}

TEST("sign out revokes the refresh token and forgets the session")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("POST ") + kAuth + "/oauth/revoke", Json(200, ""));
    Client client(env.Config());
    REQUIRE(client.SignOut());
    CHECK(env.http->Requests().back().body.find("token=sc_rt_old") != std::string::npos);
    CHECK(!env.store->Load(kApi));
    CHECK(!client.IsSignedIn());
}

TEST("search: query parameters and parsing")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/assets", Json(200, R"({
      "object":"list","has_more":true,"next_cursor":"eyJvIjozMH0","next_offset":30,"total":1234,
      "data":[{"id":"ast_1","object":"asset","kind":"program","title":"Felt Piano","author":"someone","author_url":"https://freesound.org/people/someone/",
        "publisher":{"id":"pub_1","slug":"p","name":"Publisher"},"pack":{"id":"pck_9","slug":"felt","title":"Felt Pack","status":"published","source_url":"https://example.com/felt"},
        "license":{"id":"lic_1","slug":"cc-by-4.0","title":"CC BY 4.0","url":"https://creativecommons.org/licenses/by/4.0/","attribution_required":true},
        "attribution":"Felt Piano by X, CC BY 4.0","tags":["soft"],"instruments":[{"slug":"piano","name":"Piano"}],
        "sample":null,"program":{"program_type":"keygroup","format":"sfz","zone_count":88},"download_size_bytes":123456789,
        "previews":{"mp3":"https://files.sample.cloud/p/a.mp3","waveform_peaks":null},
        "web_audio":{"url":"https://files.sample.cloud/p/web.flac","format":"flac","size_bytes":2048},
        "artwork":{"url":"https://files.sample.cloud/p/art.jpg"}}]})"));
    Client client(env.Config());
    AssetQuery q;
    q.q = "felt piano";
    q.kind = "program";
    q.instruments = {"piano", "keys"};
    q.bpmMin = 90;
    q.limit = 500;
    q.webAudioOnly = true;
    auto page = client.SearchAssets(q);
    REQUIRE(page);
    const auto rq = env.http->Requests().back();
    CHECK(rq.url.find("q=felt%20piano") != std::string::npos);
    CHECK(rq.url.find("kind=program") != std::string::npos);
    CHECK(rq.url.find("instrument=piano%2Ckeys") != std::string::npos);
    CHECK(rq.url.find("bpm_min=90") != std::string::npos);
    CHECK(rq.url.find("limit=100") != std::string::npos);
    CHECK(rq.url.find("web_audio=true") != std::string::npos);
    CHECK(rq.url.find("genre=") == std::string::npos); // empty parameters are left out
    CHECK(Header(rq, "Authorization").empty());        // the catalog is anonymous
    CHECK(page->hasMore);
    CHECK_EQ(page->nextCursor, "eyJvIjozMH0");
    CHECK(page->total && *page->total == 1234);
    REQUIRE(page->items.size() == 1);
    const Asset& a = page->items[0];
    CHECK_EQ(a.kind, "program");
    CHECK_EQ(a.programFormat, "sfz");
    CHECK_EQ(a.zoneCount, 88);
    CHECK_EQ(a.downloadSizeBytes, int64_t(123456789));
    CHECK(a.pack && a.pack->slug == "felt");
    CHECK_EQ(a.pack->sourceUrl, "https://example.com/felt");
    CHECK_EQ(a.authorUrl, "https://freesound.org/people/someone/");
    CHECK(a.license && a.license->attributionRequired);
    CHECK_EQ(a.instruments.at(0), "piano");
    CHECK_EQ(a.previewMp3Url, "https://files.sample.cloud/p/a.mp3");
    CHECK(a.waveformPeaksUrl.empty());
    CHECK_EQ(a.webAudioUrl, "https://files.sample.cloud/p/web.flac");
    CHECK_EQ(a.webAudioFormat, "flac");
    CHECK(a.webAudioSizeBytes == 2048);
    CHECK_EQ(a.artworkUrl, "https://files.sample.cloud/p/art.jpg");
    CHECK_EQ(a.publisherName, "Publisher");
    CHECK(a.bpm == 0 && a.key.empty());
}

TEST("search: a loop's tempo and key, in the current and the older shape")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/assets", Json(200, R"({"object":"list","has_more":false,"data":[
      {"id":"ast_1","object":"asset","kind":"sample","title":"Groove","sample":{"sample_type":"loop","duration_ms":8000,
        "music":{"meter":{"bars":4,"numerator":4,"denominator":4},"tempo":{"bpm":111.5,"source":"editor"},
                 "key":{"scale":"natural_minor","tonic":9,"tonic_spelling":"A"}}}},
      {"id":"ast_2","object":"asset","kind":"sample","title":"Old","sample":{"sample_type":"loop","music":{"bpm":96,"key":"F#m"}}},
      {"id":"ast_3","object":"asset","kind":"sample","title":"Major","sample":{"sample_type":"loop","music":{"key":{"scale":"major","tonic_spelling":"Eb"}}}}]})"));
    Client client(env.Config());
    auto page = client.SearchAssets(AssetQuery{});
    REQUIRE(page);
    REQUIRE(page->items.size() == 3);
    CHECK(page->items[0].bpm == 111.5);
    CHECK_EQ(page->items[0].key, "Am");
    CHECK(page->items[1].bpm == 96);
    CHECK_EQ(page->items[1].key, "F#m");
    CHECK(page->items[2].bpm == 0);
    CHECK_EQ(page->items[2].key, "Eb");
}

TEST("search: facet counts and attribute filters")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/assets", Json(200, R"({
      "object":"list","has_more":false,"next_cursor":null,"total":3,"data":[],
      "facets":{"instrument":{"drums":2,"drums/kick":1,"keys":1},"kind":{"program":3},"genre":{}}})"));
    Client client(env.Config());
    AssetQuery q;
    q.kind = "program";
    q.attributes = {"character:bright", "source:synth"};
    q.includeFacets = true;
    auto page = client.SearchAssets(q);
    REQUIRE(page);
    const auto rq = env.http->Requests().back();
    CHECK(rq.url.find("attribute=character%3Abright%2Csource%3Asynth") != std::string::npos);
    CHECK(rq.url.find("include=facets") != std::string::npos);
    CHECK_EQ(page->facets["instrument"]["drums"], 2);
    CHECK_EQ(page->facets["instrument"]["drums/kick"], 1);
    CHECK_EQ(page->facets["kind"]["program"], 3);
    CHECK(page->facets["genre"].empty());

    AssetQuery plain;
    REQUIRE(client.SearchAssets(plain));
    CHECK(env.http->Requests().back().url.find("include=") == std::string::npos);
}

TEST("catalog signed in: the token goes along, drafts are marked")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/assets", Json(200, R"({
      "object":"list","has_more":false,"next_cursor":null,"total":2,
      "data":[{"id":"ast_d","object":"asset","kind":"program","title":"New Pad","status":"draft"},
              {"id":"ast_p","object":"asset","kind":"program","title":"Old Pad","status":"published"}]})"));
    env.http->On(std::string("GET ") + kApi + "/v1/assets/ast_d",
                 Json(200, R"({"id":"ast_d","object":"asset","kind":"program","title":"New Pad","status":"draft"})"));
    Client client(env.Config());
    auto page = client.SearchAssets({});
    REQUIRE(page);
    CHECK_EQ(Header(env.http->Requests().back(), "Authorization"), "Bearer sc_at_old");
    CHECK(Header(env.http->Requests().back(), "Client-Id").empty()); // the token names the app
    REQUIRE(page->items.size() == 2);
    CHECK(page->items[0].IsDraft());
    CHECK_EQ(page->items[0].status, "draft");
    CHECK(!page->items[1].IsDraft());
    auto one = client.GetAsset("ast_d");
    REQUIRE(one);
    CHECK_EQ(Header(env.http->Requests().back(), "Authorization"), "Bearer sc_at_old");
    CHECK(one->IsDraft());
}

TEST("catalog signed out: anonymous, nothing is a draft")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/assets/ast_p",
                 Json(200, R"({"id":"ast_p","object":"asset","kind":"program","title":"Old Pad","status":"published"})"));
    Client client(env.Config());
    auto one = client.GetAsset("ast_p");
    REQUIRE(one);
    CHECK(Header(env.http->Requests().back(), "Authorization").empty());
    CHECK_EQ(Header(env.http->Requests().back(), "Client-Id"), "app_01TESTTESTTESTTESTTESTTEST");
    CHECK(!one->IsDraft());
}

TEST("catalog: a refused token and a rejected refresh fall back to anonymous browsing")
{
    Env env;
    env.SignedIn();
    env.http->OnFn(std::string("GET ") + kApi + "/v1/assets", [](const HttpRequest& rq) {
        return Header(rq, "Authorization").empty() ? Json(200, R"({"object":"list","has_more":false,"data":[{"id":"ast_p","status":"published"}]})")
                                                   : Json(401, R"({"type":"about:blank","title":"Unauthorized","status":401})");
    });
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(400, R"({"error":"invalid_grant"})"));
    Client client(env.Config());
    auto page = client.SearchAssets({});
    REQUIRE(page);
    REQUIRE(page->items.size() == 1);
    CHECK_EQ(env.http->Count("GET https://api.sample.cloud/v1/assets"), 2);
    CHECK(Header(env.http->Requests().back(), "Authorization").empty());
    CHECK_EQ(Header(env.http->Requests().back(), "Client-Id"), "app_01TESTTESTTESTTESTTESTTEST");
    CHECK(!client.IsSignedIn()); // the session ended: signed out, as for any call
}

TEST("catalog: a token refused even after a refresh falls back to anonymous")
{
    Env env;
    env.SignedIn();
    env.http->OnFn(std::string("GET ") + kApi + "/v1/assets", [](const HttpRequest& rq) {
        return Header(rq, "Authorization").empty() ? Json(200, R"({"object":"list","has_more":false,"data":[]})")
                                                   : Json(401, R"({"type":"about:blank","title":"Unauthorized","status":401})");
    });
    env.http->On(std::string("POST ") + kAuth + "/oauth/token", Json(200, kTokenReply));
    Client client(env.Config());
    REQUIRE(client.SearchAssets({}));
    CHECK_EQ(env.http->Count("GET https://api.sample.cloud/v1/assets"), 3); // old token, new token, anonymous
    CHECK_EQ(env.http->Count("POST https://sample.cloud/oauth/token"), 1);
}

TEST("catalog: an expired token whose refresh cannot reach the server still browses")
{
    Env env;
    env.SignedIn(0 - 1000); // expired; no route for /oauth/token: a network error
    env.http->On(std::string("GET ") + kApi + "/v1/assets", Json(200, R"({"object":"list","has_more":false,"data":[]})"));
    Client client(env.Config());
    REQUIRE(client.SearchAssets({}));
    CHECK(Header(env.http->Requests().back(), "Authorization").empty());
}

TEST("taxonomy: facets and term trees")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/taxonomy", Json(200, R"({"object":"list","data":[
      {"slug":"instrument","label":"Instrument","labels":{"en":"Instrument"},"description":null,"selection":"multi",
       "field":"instruments","applies_to":["sample","program"],"terms":[
         {"path":"drums","value":"drums","label":"Drums","labels":{},"depth":0},
         {"path":"drums/kick","value":"drums/kick","label":"Kick","labels":{},"depth":1}]},
      {"slug":"character","label":"Character","selection":"multi","field":"attributes","applies_to":["sample"],
       "terms":[{"path":"bright","value":"character:bright","label":"Bright","depth":0}]}]})"));
    Client client(env.Config());
    auto tx = client.GetTaxonomy("en");
    REQUIRE(tx);
    CHECK(env.http->Requests().back().url.find("lang=en") != std::string::npos);
    REQUIRE(tx->size() == 2);
    const TaxonomyFacet& inst = (*tx)[0];
    CHECK_EQ(inst.slug, "instrument");
    CHECK_EQ(inst.field, "instruments");
    REQUIRE(inst.terms.size() == 2);
    CHECK_EQ(inst.terms[1].label, "Kick");
    CHECK_EQ(inst.terms[1].depth, 1);
    CHECK(inst.Find("drums/kick") != nullptr);
    CHECK(inst.Find("keys") == nullptr);
    CHECK_EQ((*tx)[1].terms[0].value, "character:bright");
}

TEST("library listing")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/me/library", Json(200, R"({"object":"list","has_more":false,"next_cursor":null,
      "data":[{"entitlement":{"id":"ent_1","object":"entitlement","target":{"type":"pack","id":"pck_9"},"scope":"full_pack",
        "source":"free_claim","status":"active","license":{"slug":"cc0-1.0","title":"CC0","version":"1.0","url":"/licenses/cc0-1.0"},
        "granted_at":"2026-12-05T10:00:00.000Z"},
        "pack":{"id":"pck_9","slug":"felt","title":"Felt Pack","publisher":"Publisher","asset_count":42,"cover":null},"asset":null}]})"));
    Client client(env.Config());
    auto page = client.Library({});
    REQUIRE(page);
    REQUIRE(page->items.size() == 1);
    const auto& item = page->items[0];
    CHECK(item.entitlement.target.type == Target::Type::Pack);
    CHECK_EQ(item.entitlement.licenseUrl, "https://sample.cloud/licenses/cc0-1.0");
    CHECK(item.pack && item.pack->assetCount == 42 && item.pack->publisherName == "Publisher");
    CHECK(!item.asset);
    CHECK(page->nextCursor.empty());
}

TEST("acquire: terms first, then accepted")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("POST ") + kApi + "/v1/acquisitions",
                 Json(403, R"({"type":"https://sample.cloud/docs/api/errors/#terms_not_accepted","title":"Terms not accepted","status":403,
                     "detail":"accept the terms first","terms_url":"https://sample.cloud/terms","terms_version":"2026-12-04","request_id":"req_1"})",
                      {{"Request-Id", "req_1"}}));
    env.http->On(std::string("POST ") + kApi + "/v1/acquisitions",
                 Json(201, R"({"id":"ent_1","object":"entitlement","target":{"type":"pack","id":"pck_9"},"scope":"full_pack","status":"active"})"));
    Client client(env.Config());
    auto r = client.Acquire(Target::Pack("pck_9"));
    REQUIRE(!r);
    CHECK(r.error().kind == Error::Kind::Api);
    CHECK_EQ(r.error().status, 403);
    CHECK(r.error().Is("terms_not_accepted"));
    CHECK_EQ(TermsUrl(r.error()), "https://sample.cloud/terms");
    CHECK_EQ(r.error().requestId, "req_1");
    const auto first = env.http->Requests().back();
    CHECK_EQ(first.body, R"({"pack_id":"pck_9"})");
    CHECK(Header(first, "Idempotency-Key").size() == 36);

    auto ok = client.Acquire(Target::Pack("pck_9"), true);
    REQUIRE(ok);
    CHECK(ok->created);
    CHECK_EQ(ok->entitlement.id, "ent_1");
    const auto second = env.http->Requests().back();
    CHECK(second.body.find("\"accept_terms\":true") != std::string::npos);
    CHECK(Header(first, "Idempotency-Key") != Header(second, "Idempotency-Key"));
}

TEST("rate limit: waits for Retry-After and repeats")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/packs/felt",
                 Json(429, R"({"type":"https://sample.cloud/docs/api/errors/#rate_limited","status":429})", {{"Retry-After", "7"}}));
    env.http->On(std::string("GET ") + kApi + "/v1/packs/felt", Json(200, R"({"id":"pck_9","slug":"felt","title":"Felt Pack"})"));
    Client client(env.Config());
    auto p = client.GetPack("felt");
    REQUIRE(p);
    CHECK_EQ(p->title, "Felt Pack");
    CHECK_EQ(env.slept, 7000);
}

TEST("API errors are parsed from problem+json")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/assets/ast_x", Json(404, R"({"type":"about:blank","title":"Not Found","status":404})"));
    Client client(env.Config());
    auto a = client.GetAsset("ast_x");
    REQUIRE(!a);
    CHECK_EQ(a.error().status, 404);
    CHECK_EQ(a.error().code, "http_404");
    CHECK_EQ(a.error().message, "Not Found");
}

TEST("network errors are retried for GET")
{
    Env env;
    Client client(env.Config()); // no route: every request fails with a network error
    auto a = client.GetAsset("ast_x");
    CHECK(!a);
    CHECK(a.error().kind == Error::Kind::Network);
    CHECK_EQ(env.http->Count("GET"), 3);
}

TEST("file token store round trip")
{
    const auto file = std::filesystem::temp_directory_path() / "samplecloud_test_tokens" / "credentials.json";
    std::filesystem::remove_all(file.parent_path());
    auto store = MakeFileTokenStore(file.string());
    CHECK(!store->Load(kApi));
    Tokens t;
    t.accessToken = "sc_at_x";
    t.refreshToken = "sc_rt_x";
    t.expiresAtMs = 123;
    t.scope = "downloads";
    t.clientId = "app_1";
    CHECK(store->Save(kApi, t));
    CHECK(store->Save("http://127.0.0.1:3001", t));
    auto back = MakeFileTokenStore(file.string())->Load(kApi);
    REQUIRE(back);
    CHECK_EQ(back->refreshToken, "sc_rt_x");
    CHECK_EQ(back->expiresAtMs, 123);
    CHECK_EQ(back->clientId, "app_1");
    CHECK(store->Remove(kApi));
    CHECK(!store->Load(kApi));
    CHECK(store->Load("http://127.0.0.1:3001"));
    CHECK(store->Remove("http://127.0.0.1:3001"));
    CHECK(!std::filesystem::exists(file)); // the last session removes the file
}

TEST("generation: models, create, poll, list, delete")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/generation-models", Json(200, R"({"object":"list","data":[
      {"id":"sa3-sfx","label":"One-shot","name":"Stable Audio 3 Medium","description":"Drum hits","music":false,"lyrics":false,
       "seconds":{"min":0.5,"max":11,"default":2},"license":{"name":"L","url":"https://x","note":"n"},"examples":["Punchy kick"]},
      {"id":"ace-vocal","label":"Vocals","name":"ACE-Step 1.5","description":"","music":true,"lyrics":true,
       "seconds":{"min":10,"max":60,"default":15},"license":{"name":"MIT","url":"https://y","note":""},"examples":[]}]})"));
    env.http->On(std::string("POST ") + kApi + "/v1/generations", Json(201, R"({"id":"gen_1","object":"generation","model":"sa3-sfx",
      "model_label":"One-shot","model_name":"Stable Audio 3 Medium","prompt":"Punchy kick","params":{"seconds":2},"seed":null,
      "status":"queued","error":null,"queue_position":2,"progress":null,"duration_ms":null,"sample_rate":null,"size_bytes":null,
      "result":{},"audio_url":null,"asset_id":null,"publish":null,"created_at":"2026-12-07T10:00:00.000Z","finished_at":null})"));
    env.http->On(std::string("GET ") + kApi + "/v1/generations/gen_1", Json(200, R"({"id":"gen_1","object":"generation","model":"sa3-sfx",
      "prompt":"Punchy kick","params":{"seconds":2},"seed":77,"status":"running","queue_position":null,
      "progress":{"elapsed_ms":3000,"typical_ms":9000},"audio_url":null})"));
    env.http->On(std::string("GET ") + kApi + "/v1/generations", Json(200, R"({"object":"list","data":[{"id":"gen_1","status":"done",
      "audio_url":"https://files.sample.cloud/g/1.wav","duration_ms":2000,"sample_rate":48000,"size_bytes":384044}],
      "usage":{"used_today":3,"daily_limit":40,"pending":1,"max_pending":3}})"));
    env.http->On(std::string("DELETE ") + kApi + "/v1/generations/gen_1", Json(204, ""));
    Client client(env.Config());

    auto models = client.GenerationModels("sfz-player");
    REQUIRE(models);
    CHECK(env.http->Requests().back().url.find("for=sfz-player") != std::string::npos);
    CHECK(Header(env.http->Requests().back(), "Authorization").empty()); // the list is anonymous
    REQUIRE(models->size() == 2);
    CHECK_EQ((*models)[0].minSeconds, 0.5);
    CHECK_EQ((*models)[0].defaultSeconds, 2.0);
    CHECK_EQ((*models)[0].examples.at(0), "Punchy kick");
    CHECK((*models)[1].music && (*models)[1].lyrics);
    CHECK(client.GenerationModels());
    CHECK(env.http->Requests().back().url.find("for=") == std::string::npos);

    GenerationRequest rq;
    rq.model = "sa3-sfx";
    rq.prompt = "Punchy kick";
    rq.seconds = 2;
    auto g = client.CreateGeneration(rq);
    REQUIRE(g);
    const auto post = env.http->Requests().back();
    CHECK(!Header(post, "Idempotency-Key").empty());
    const auto body = nlohmann::json::parse(post.body);
    CHECK_EQ(body.at("model").get<std::string>(), "sa3-sfx");
    CHECK_EQ(body.at("seconds").get<double>(), 2.0);
    CHECK(!body.contains("bpm") && !body.contains("key") && !body.contains("seed") && !body.contains("lyrics"));
    CHECK(g->Pending());
    CHECK_EQ(g->queuePosition, 2);
    CHECK(!g->seed);

    rq.model = "ace-vocal";
    rq.bpm = 90;
    rq.keyTonic = "A";
    rq.keyScale = "minor";
    rq.timeSignature = "4";
    rq.lyrics = "la la";
    rq.seed = 5;
    CHECK(client.CreateGeneration(rq));
    const auto music = nlohmann::json::parse(env.http->Requests().back().body);
    CHECK_EQ(music.at("bpm").get<int>(), 90);
    CHECK_EQ(music.at("key").at("scale").get<std::string>(), "minor");
    CHECK_EQ(music.at("time_signature").get<std::string>(), "4");
    CHECK_EQ(music.at("seed").get<int64_t>(), int64_t(5));

    auto polled = client.GetGeneration("gen_1");
    REQUIRE(polled);
    CHECK_EQ(polled->status, "running");
    CHECK_EQ(polled->elapsedMs, int64_t(3000));
    CHECK_EQ(polled->typicalMs, int64_t(9000));
    CHECK(polled->seed && *polled->seed == 77);
    CHECK_EQ(polled->seconds, 2.0);

    auto list = client.ListGenerations(500);
    REQUIRE(list);
    CHECK(env.http->Requests().back().url.find("limit=50") != std::string::npos);
    REQUIRE(list->items.size() == 1);
    CHECK(list->items[0].Done());
    CHECK_EQ(list->items[0].sampleRate, 48000);
    CHECK_EQ(list->usage.dailyLimit, 40);
    CHECK_EQ(list->usage.maxPending, 3);

    CHECK(client.DeleteGeneration("gen_1"));
}

TEST("generation: audio download, with a fresh link when it expired")
{
    Env env;
    env.SignedIn();
    env.http->On("GET https://files.sample.cloud/g/old.wav", Json(403, "expired"));
    env.http->On("GET https://files.sample.cloud/g/new.wav", Json(200, "RIFF....WAVE"));
    env.http->On(std::string("GET ") + kApi + "/v1/generations/gen_2",
                 Json(200, R"({"id":"gen_2","status":"done","audio_url":"https://files.sample.cloud/g/new.wav"})"));
    Client client(env.Config());
    Generation g;
    g.id = "gen_2";
    g.status = "done";
    g.audioUrl = "https://files.sample.cloud/g/old.wav";
    const auto file = std::filesystem::temp_directory_path() / "samplecloud_test_gen" / "gen_2.wav";
    std::filesystem::remove_all(file.parent_path());
    REQUIRE(client.DownloadGenerationAudio(g, file));
    CHECK_EQ(std::filesystem::file_size(file), uintmax_t(12));
    CHECK(!std::filesystem::exists(std::filesystem::path(file).concat(".part")));
    std::filesystem::remove_all(file.parent_path());
}

TEST("generation: an instrument's zones, progress and zone files")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("POST ") + kApi + "/v1/generations", Json(201, R"({"id":"gen_3","status":"running",
      "progress":{"elapsed_ms":5000,"typical_ms":20000,"done":4,"total":16}})"));
    env.http->On(std::string("GET ") + kApi + "/v1/generations/gen_3", Json(200, R"({"id":"gen_3","status":"done","model":"sa3-instrument",
      "zones":[{"key":36,"note":"C2","lokey":0,"hikey":37,"cents":-8,"seed":7242,"distance_db":4.4,
                "audio_urls":["https://files.sample.cloud/g/36-1.wav","https://files.sample.cloud/g/36-2.wav"]},
               {"key":39,"note":"D#2","lokey":38,"hikey":127,"cents":2,"seed":9242,"distance_db":3.2,
                "audio_urls":["https://files.sample.cloud/g/39-1.wav"]}]})"));
    env.http->On("GET https://files.sample.cloud/g/36-2.wav", Json(200, "RIFF....WAVE"));
    Client client(env.Config());

    GenerationRequest rq;
    rq.model = "sa3-instrument";
    rq.prompt = "Organ note {note}";
    rq.seconds = 4;
    rq.zones = GenerationZones{36, 39, 3, 4, 2};
    CHECK_EQ(rq.zones->Count(), 2);
    auto g = client.CreateGeneration(rq);
    REQUIRE(g);
    const auto body = nlohmann::json::parse(env.http->Requests().back().body);
    CHECK_EQ(body.at("zones").at("round_robins").get<int>(), 2);
    CHECK_EQ(body.at("zones").at("low").get<int>(), 36);
    CHECK_EQ(g->progressDone, 4);
    CHECK_EQ(g->progressTotal, 16);
    CHECK(g->zones.empty());

    // the link in the running generation is missing: the done one is fetched for it
    const auto file = std::filesystem::temp_directory_path() / "samplecloud_test_gen" / "36-2.wav";
    std::filesystem::remove_all(file.parent_path());
    REQUIRE(client.DownloadGenerationZone(*g, 0, 1, file));
    CHECK_EQ(std::filesystem::file_size(file), uintmax_t(12));
    auto done = client.GetGeneration("gen_3");
    REQUIRE(done);
    REQUIRE(done->zones.size() == 2);
    CHECK_EQ(done->zones[0].note, "C2");
    CHECK_EQ(done->zones[0].cents, -8);
    CHECK_EQ(done->zones[1].lokey, 38);
    CHECK_EQ(done->zones[0].audioUrls.size(), size_t(2));
    CHECK(!client.DownloadGenerationZone(*done, 1, 1, file)); // zone 1 has no round robin
    std::filesystem::remove_all(file.parent_path());
}

TEST("generation: a loop of whole bars, its private copy")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/generation-models",
                 Json(200, R"({"object":"list","data":[{"id":"sa3-loop","label":"HQ Loop","name":"SA3","description":"d","music":false,"loop":true,"lyrics":false,
                   "seconds":{"min":1,"max":60,"default":8},"license":{"name":"L","url":"u","note":"n"},"examples":[]}]})"));
    env.http->On(std::string("POST ") + kApi + "/v1/generations",
                 Json(201, R"({"id":"gen_L","object":"generation","model":"sa3-loop","status":"done","params":{"bpm":96,"bars":4,"seconds":10},
                   "private_asset_id":"ast_PRIV","asset_id":null})"));
    Client client(env.Config());
    auto models = client.GenerationModels();
    REQUIRE(models);
    CHECK((*models)[0].loop);
    GenerationRequest rq;
    rq.model = "sa3-loop";
    rq.prompt = "dusty boom bap drums";
    rq.bpm = 96;
    rq.bars = 4;
    auto g = client.CreateGeneration(rq);
    REQUIRE(g);
    CHECK_EQ(g->privateAssetId, "ast_PRIV");
    CHECK(g->bpm == 96 && g->bars == 4);
    const auto body = nlohmann::json::parse(env.http->Requests().back().body);
    CHECK(body["bars"].get<int>() == 4);
    CHECK(!body.contains("seconds")); // bars instead of seconds
}

TEST("generation: a model's parameter schema, the Voice model's own fields")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/generation-models",
                 Json(200, R"({"object":"list","data":[
                   {"id":"tts-voice","label":"Voice","name":"Qwen3-TTS 1.7B","description":"d","music":false,"loop":false,"lyrics":false,
                    "seconds":{"min":1,"max":20,"default":3},"license":{"name":"Apache 2.0","url":"u","note":"n"},"examples":["Big up the whole crew!"],
                    "params":[
                      {"name":"prompt","type":"text","label":"Text to say","required":true,"default":null,"min_length":1,"max_length":200,"placeholder":"Big up the whole crew!"},
                      {"name":"voice","type":"choice","label":"Voice","required":false,"default":"nadia","options":[
                        {"value":"nadia","label":"Nadia","description":"Woman, about 30","preview_url":"https://sample.cloud/voices/nadia.mp3"},
                        {"value":"marcus","label":"Marcus"}]},
                      {"name":"delivery","type":"choice","label":"Delivery","required":false,"default":"spoken","options":[{"value":"shout","label":"Shout"}]},
                      {"name":"seed","type":"number","label":"Seed","required":false,"default":null,"min":0,"max":2147483647,"step":1,"group":"advanced"}]},
                   {"id":"old","label":"Old","name":"Old","music":true,"loop":false,"lyrics":false,"seconds":{"min":1,"max":30,"default":5}}]})"));
    env.http->On(std::string("POST ") + kApi + "/v1/generations",
                 Json(201, R"({"id":"gen_V","object":"generation","model":"tts-voice","status":"queued","params":{"voice":"marcus","delivery":"shout"}})"));
    Client client(env.Config());
    auto models = client.GenerationModels();
    REQUIRE(models);
    REQUIRE(models->size() == 2);
    const GenerationModel& voice = (*models)[0];
    REQUIRE(voice.params.size() == 4);
    CHECK_EQ(voice.params[0].minLength, 1);
    CHECK_EQ(voice.params[0].maxLength, 200);
    CHECK(voice.params[0].required && voice.params[0].defaultValue.is_null());
    const GenerationParam* v = voice.Param("voice");
    REQUIRE(v);
    CHECK_EQ(v->type, "choice");
    CHECK_EQ(v->defaultValue.get<std::string>(), "nadia");
    REQUIRE(v->options.size() == 2);
    CHECK_EQ(v->Option("nadia")->previewUrl, "https://sample.cloud/voices/nadia.mp3");
    CHECK(v->Option("marcus")->previewUrl.empty());
    CHECK(!v->Option("nobody"));
    CHECK_EQ(voice.Param("seed")->group, "advanced");
    CHECK(voice.Param("seed")->max && *voice.Param("seed")->max == 2147483647.0);
    CHECK(voice.Takes("voice") && !voice.Takes("seconds") && !voice.Takes("lyrics"));
    // a server before params: the flags tell
    const GenerationModel& old = (*models)[1];
    CHECK(old.params.empty());
    CHECK(old.Takes("seconds") && old.Takes("bpm") && old.Takes("key") && !old.Takes("lyrics") && !old.Takes("voice"));

    GenerationRequest rq;
    rq.model = "tts-voice";
    rq.prompt = "Go";
    rq.extra["voice"] = "marcus";
    rq.extra["delivery"] = "shout";
    rq.extra["zones.low"] = 40; // a dotted name goes into an object
    REQUIRE(client.CreateGeneration(rq));
    const auto body = nlohmann::json::parse(env.http->Requests().back().body);
    CHECK_EQ(body["voice"].get<std::string>(), "marcus");
    CHECK_EQ(body["delivery"].get<std::string>(), "shout");
    CHECK_EQ(body["zones"]["low"].get<int>(), 40);
    CHECK_EQ(body["prompt"].get<std::string>(), "Go");
}

TEST("my packs: list, create, add a generation and sounds")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/me/packs",
                 Json(200, R"({"object":"list","data":[{"id":"pck_1","object":"user_pack","slug":"u-x-bass","url":"https://sample.cloud/packs/u-x-bass",
                   "title":"Bass notes","description":null,"visibility":"private","cover":null,"item_count":3,"contains_asset":true}]})"));
    env.http->On(std::string("POST ") + kApi + "/v1/me/packs",
                 Json(201, R"({"id":"pck_2","object":"user_pack","slug":"s","url":"u","title":"Sax","visibility":"unlisted","item_count":0})"));
    env.http->On(std::string("POST ") + kApi + "/v1/me/packs/pck_2/items", Json(200, R"({"added":["ast_PRIV"],"present":[],"skipped":[]})"));
    Client client(env.Config());
    auto packs = client.ListMyPacks("ast_PRIV");
    REQUIRE(packs);
    REQUIRE(packs->size() == 1);
    CHECK_EQ((*packs)[0].title, "Bass notes");
    CHECK((*packs)[0].itemCount == 3);
    CHECK((*packs)[0].containsAsset);
    CHECK(env.http->Requests().back().url.find("asset_id=ast_PRIV") != std::string::npos);
    CHECK_EQ(Header(env.http->Requests().back(), "Authorization"), "Bearer sc_at_old");

    auto made = client.CreateMyPack("Sax", {}, "unlisted");
    REQUIRE(made);
    CHECK_EQ(made->id, "pck_2");
    const auto create = nlohmann::json::parse(env.http->Requests().back().body);
    CHECK_EQ(create["visibility"].get<std::string>(), "unlisted");
    CHECK(!create.contains("description"));

    auto added = client.AddGenerationToMyPack("pck_2", "gen_L");
    REQUIRE(added);
    CHECK_EQ(added->added.at(0), "ast_PRIV");
    CHECK_EQ(nlohmann::json::parse(env.http->Requests().back().body)["generation_id"].get<std::string>(), "gen_L");
    REQUIRE(client.AddToMyPack("pck_2", {"ast_PRIV"}));
    CHECK(nlohmann::json::parse(env.http->Requests().back().body)["asset_ids"].size() == 1);
    CHECK(!client.AddToMyPack("../x", {"ast_PRIV"}));
}

TEST("favorites and votes: list over pages, set, like and dislike")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/me/favorites",
                 Json(200, R"({"object":"list","data":[{"object":"favorite","target":{"type":"asset","id":"ast_F1"},"created_at":"x"},
                   {"object":"favorite","target":{"type":"asset","id":"ast_F2"},"created_at":"x"}],"has_more":false,"next_cursor":null})"));
    env.http->On(std::string("PUT ") + kApi + "/v1/me/favorites/asset/ast_F3", Json(204, ""));
    env.http->On(std::string("DELETE ") + kApi + "/v1/me/favorites/asset/ast_F1", Json(204, ""));
    env.http->On(std::string("GET ") + kApi + "/v1/me/ratings",
                 Json(200, R"({"object":"list","data":[{"object":"rating","target":{"type":"asset","id":"ast_D"},"stars":null,"vote":-1,"updated_at":"x"},
                   {"object":"rating","target":{"type":"asset","id":"ast_L"},"stars":4,"vote":1,"updated_at":"x"}],"has_more":false,"next_cursor":null})"));
    env.http->On(std::string("PUT ") + kApi + "/v1/me/ratings/asset/ast_L", Json(200, R"({"stars":4,"vote":null,"likes":7})"));
    Client client(env.Config());
    auto favs = client.ListFavoriteIds();
    REQUIRE(favs);
    REQUIRE(favs->size() == 2);
    CHECK_EQ((*favs)[1], "ast_F2");
    CHECK(env.http->Requests().back().url.find("type=asset") != std::string::npos);
    REQUIRE(client.SetFavorite("asset", "ast_F3", true));
    REQUIRE(client.SetFavorite("asset", "ast_F1", false));
    CHECK(!client.SetFavorite("sound", "ast_F1", true));
    auto rs = client.ListRatings("asset");
    REQUIRE(rs);
    REQUIRE(rs->size() == 2);
    CHECK((*rs)[0].vote == -1 && (*rs)[0].stars == 0);
    CHECK((*rs)[1].vote == 1 && (*rs)[1].stars == 4);
    auto v = client.SetVote("asset", "ast_L", 0);
    REQUIRE(v);
    CHECK(v->vote == 0 && v->stars == 4 && v->likes == 7);
    const auto body = nlohmann::json::parse(env.http->Requests().back().body);
    CHECK(body["vote"].is_null());
    CHECK(!body.contains("stars")); // the stars stay
}

// --- kits ----------------------------------------------------------------------------------------

namespace
{
const char* kKitJson = R"({"id":"kit_01TEST","object":"kit","title":"Boom","description":null,"visibility":"unlisted",
 "owner":{"id":"usr_1","name":"Oleg","handle":"oleg"},"pad_count":1,"created_at":"2026-12-01T00:00:00.000Z","updated_at":"2026-12-02T00:00:00.000Z",
 "data":{"version":1,"volume":0.8,"bpm":96,"seq":{"length":16,"swing":50,"steps":{}},"banks":[]},
 "sounds":{"ast_A":{"id":"ast_A","title":"Kick","status":"published","pack":{"slug":"p","title":"Pack"},"publisher":"Pub","instruments":["Kick"],"instrument_paths":["drums/kick"],
   "sample_type":"loop","duration_ms":2000,"bpm":90,"key":"Am","audio":"https://cdn/a.flac","preview":"https://cdn/a.mp3","size_bytes":1234},"ast_B":null},
 "unavailable":{"ast_B":{"reason":"sign_in"}},"editable":false})";
}

TEST("kits: a public or unlisted kit is read from /v1/kits without a token")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/kits/kit_01TEST", Json(200, kKitJson));
    Client client(env.Config());
    auto kit = client.GetKit("kit_01TEST");
    REQUIRE(kit);
    CHECK_EQ(kit->summary.title, "Boom");
    CHECK_EQ(kit->summary.owner.handle, "oleg");
    CHECK_EQ(kit->summary.visibility, "unlisted");
    CHECK(kit->data["bpm"].get<int>() == 96);
    REQUIRE(kit->sounds.count("ast_A") == 1);
    REQUIRE(kit->sounds["ast_A"].has_value());
    CHECK_EQ(kit->sounds["ast_A"]->title, "Kick");
    CHECK_EQ(kit->sounds["ast_A"]->instrumentPaths.at(0), "drums/kick");
    CHECK(kit->sounds["ast_A"]->bpm == 90);
    CHECK_EQ(kit->sounds["ast_A"]->audioUrl, "https://cdn/a.flac");
    CHECK(!kit->sounds["ast_B"].has_value());
    CHECK_EQ(kit->unavailable["ast_B"], "sign_in");
    // anonymous: no token was sent anywhere
    for (const auto& rq : env.http->Requests()) CHECK(Header(rq, "Authorization").empty());
    CHECK_EQ(KitPageUrl(client.AuthBase(), "kit_01TEST"), "https://sample.cloud/pads?kit=kit_01TEST");
    CHECK(!client.GetKit("../x"));
}

TEST("kits: the user's kits and saving use /v1/kits with the token")
{
    Env env;
    env.SignedIn();
    env.http->On(std::string("GET ") + kApi + "/v1/kits",
                 Json(200, R"({"object":"list","data":[{"id":"kit_1","title":"A","visibility":"private","owner":{"id":"usr_1","name":"O"},"pad_count":3}],"next_offset":null})"));
    env.http->On(std::string("POST ") + kApi + "/v1/kits", Json(201, R"({"id":"kit_2"})"));
    env.http->On(std::string("PATCH ") + kApi + "/v1/kits/kit_2", Json(200, R"({"id":"kit_2"})"));
    Client client(env.Config());
    KitQuery q;
    q.scope = "mine";
    int next = 0;
    auto list = client.ListKits(q, &next);
    REQUIRE(list);
    REQUIRE(list->size() == 1);
    CHECK_EQ((*list)[0].title, "A");
    CHECK((*list)[0].padCount == 3);
    CHECK(next == -1);
    CHECK(env.http->Requests().back().url.find("scope=mine") != std::string::npos);
    CHECK_EQ(Header(env.http->Requests().back(), "Authorization"), "Bearer sc_at_old");

    KitInput in;
    in.title = "New";
    in.visibility = "private";
    in.data = {{"version", 1}};
    auto id = client.CreateKit(in);
    REQUIRE(id);
    CHECK_EQ(*id, "kit_2");
    const auto post = env.http->Requests().back();
    const auto body = nlohmann::json::parse(post.body);
    CHECK_EQ(body["title"].get<std::string>(), "New");
    CHECK(body["data"]["version"].get<int>() == 1);
    CHECK(!Header(post, "Idempotency-Key").empty());

    KitInput rename;
    rename.title = "Renamed";
    REQUIRE(client.UpdateKit("kit_2", rename));
    const auto patch = nlohmann::json::parse(env.http->Requests().back().body);
    CHECK(patch.size() == 1);
    CHECK_EQ(patch["title"].get<std::string>(), "Renamed");
}

TEST("kits: a missing kit is an API error, not a fallback")
{
    Env env;
    env.http->On(std::string("GET ") + kApi + "/v1/kits/kit_X", Json(404, R"({"title":"Not Found","status":404})"));
    Client client(env.Config());
    auto kit = client.GetKit("kit_X");
    REQUIRE(!kit);
    CHECK(kit.error().status == 404);
    CHECK(env.http->Count("GET " + std::string(kAuth)) == 0);
}

TEST("kits: an own sound is uploaded, put to storage, completed and waited for")
{
    Env env;
    env.SignedIn();
    const auto dir = std::filesystem::temp_directory_path() / "sc_kit_upload_test";
    std::filesystem::create_directories(dir);
    const auto file = dir / "My Kick.wav";
    {
        std::ofstream(file, std::ios::binary) << "RIFFxxxxWAVE";
    }
    env.http->On(std::string("POST ") + kApi + "/v1/kits/uploads",
                 Json(200, R"({"id":"upl_1","put_url":"https://storage.example/k/u/upl_1/My%20Kick.wav?sig=1","headers":{"Content-Type":"audio/wav"},"used_bytes":12,"quota_bytes":1000})"));
    env.http->On("PUT https://storage.example/k/u/upl_1/My%20Kick.wav", Json(200, ""));
    env.http->On(std::string("POST ") + kApi + "/v1/kits/uploads/upl_1/complete", Json(200, R"({"id":"upl_1","status":"processing"})"));
    env.http->On(std::string("GET ") + kApi + "/v1/kits/uploads/upl_1", Json(200, R"({"id":"upl_1","status":"processing"})"));
    env.http->On(std::string("GET ") + kApi + "/v1/kits/uploads/upl_1", Json(200, R"({"id":"upl_1","status":"ready","asset_id":"ast_MINE"})"));
    Client client(env.Config());

    auto refused = client.UploadKitSound(file, false);
    REQUIRE(!refused);
    CHECK(refused.error().Is("rights_required"));
    CHECK(env.http->Requests().empty());

    auto up = client.UploadKitSound(file, true);
    REQUIRE(up);
    CHECK_EQ(up->assetId, "ast_MINE");
    CHECK_EQ(up->status, "ready");
    CHECK(up->quotaBytes == 1000);
    const auto rqs = env.http->Requests();
    const auto create = nlohmann::json::parse(rqs[0].body);
    CHECK_EQ(create["filename"].get<std::string>(), "My Kick.wav");
    CHECK_EQ(create["content_type"].get<std::string>(), "audio/wav");
    CHECK(create["size_bytes"].get<int>() == 12);
    CHECK(create["rights"].get<bool>());
    CHECK_EQ(Header(rqs[0], "Authorization"), "Bearer sc_at_old");
    CHECK_EQ(rqs[1].method, "PUT");
    CHECK_EQ(rqs[1].body, "RIFFxxxxWAVE");
    CHECK_EQ(Header(rqs[1], "Content-Type"), "audio/wav");
    CHECK(Header(rqs[1], "Authorization").empty()); // the token never goes to storage
    CHECK_EQ(rqs[2].url, std::string(kApi) + "/v1/kits/uploads/upl_1/complete");
    std::filesystem::remove_all(dir);
}

TEST("kits: a failed upload says why")
{
    Env env;
    env.SignedIn();
    const auto dir = std::filesystem::temp_directory_path() / "sc_kit_upload_test2";
    std::filesystem::create_directories(dir);
    const auto file = dir / "x.wav";
    {
        std::ofstream(file, std::ios::binary) << "RIFF";
    }
    env.http->On(std::string("POST ") + kApi + "/v1/kits/uploads", Json(200, R"({"id":"upl_2","put_url":"https://storage.example/upl_2","headers":{}})"));
    env.http->On("PUT https://storage.example/upl_2", Json(200, ""));
    env.http->On(std::string("POST ") + kApi + "/v1/kits/uploads/upl_2/complete", Json(200, "{}"));
    env.http->On(std::string("GET ") + kApi + "/v1/kits/uploads/upl_2", Json(200, R"({"id":"upl_2","status":"failed","error":"not audio"})"));
    Client client(env.Config());
    auto up = client.UploadKitSound(file, true);
    REQUIRE(!up);
    CHECK(up.error().Is("upload_failed"));
    CHECK_EQ(up.error().message, "not audio");

    env.http->OnFn(std::string("POST ") + kApi + "/v1/kits/uploads", [](const samplecloud::HttpRequest&) { return Json(413, R"({"title":"Content Too Large","status":413,"detail":"Your uploaded sounds may take 100 MB"})"); });
    auto full = client.UploadKitSound(file, true);
    REQUIRE(!full);
    CHECK(full.error().status == 413);
    std::filesystem::remove_all(dir);
}
