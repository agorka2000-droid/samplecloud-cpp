// Downloads and the shared library folder.

#include "fake_transport.h"
#include "test.h"

#include "samplecloud/client.h"
#include "samplecloud/paths.h"
#include "samplecloud/sha256.h"

#include <filesystem>
#include <fstream>
#include <sstream>

using namespace samplecloud;
using sctest::FakeTransport;
using sctest::Json;
namespace fs = std::filesystem;

namespace
{
const char* kApi = "https://api.sample.cloud";

struct Env
{
    std::shared_ptr<FakeTransport> http = std::make_shared<FakeTransport>();
    std::shared_ptr<TokenStore> store = MakeMemoryTokenStore();
    int64_t now = 1796466000000LL; // 2026-12-05T10:20:00Z
    fs::path dir;

    explicit Env(const char* name)
    {
        dir = fs::temp_directory_path() / "samplecloud_tests" / PathFromUtf8(name);
        fs::remove_all(dir);
        fs::create_directories(dir);
        Tokens t;
        t.accessToken = "sc_at_x";
        t.refreshToken = "sc_rt_x";
        t.expiresAtMs = now + 3600000;
        store->Save(kApi, t);
    }

    ClientConfig Config()
    {
        ClientConfig c;
        c.clientId = "app_1";
        c.transport = http;
        c.tokenStore = store;
        c.nowMs = [this] { return now; };
        c.sleep = [this](int ms, const std::atomic<bool>*) {
            now += ms;
            return true;
        };
        return c;
    }
};

std::string Read(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void Write(const fs::path& p, const std::string& s)
{
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << s;
}

nlohmann::json File(const std::string& path, const std::string& url, const std::string& content, const std::string& assetId = "ast_s",
                    const std::string& role = "original")
{
    return {{"path", path}, {"url", url}, {"size_bytes", content.size()}, {"sha256", Sha256::Hex(content.data(), content.size())},
            {"asset_id", assetId}, {"attribution", nullptr}, {"role", role}};
}

std::string Manifest(const std::string& type, const std::string& id, const std::vector<nlohmann::json>& files, const std::string& expires = "2026-12-05T10:35:00.000Z")
{
    return nlohmann::json{{"object", "download_manifest"},
                          {"target", {{"type", type}, {"id", id}}},
                          {"entitlement_id", "ent_1"},
                          {"expires_at", expires},
                          {"files", nlohmann::json(files)},
                          {"zip", {{"url", "https://files.sample.cloud/dl/z"}, {"filename", "Felt Pack.zip"}, {"size_bytes", 10}}}}
        .dump();
}

const std::string kSfz = "<region> sample=samples/c4.wav\n";
const std::string kWav = std::string("RIFF....WAVEfmt ") + std::string(300, '\x01');
} // namespace

TEST("download: files land at their paths, verified")
{
    Env env("download_basic");
    env.http->On("POST https://api.sample.cloud/v1/downloads",
                 Json(200, Manifest("pack", "pck_9",
                                    {File("Felt Piano.sfz", "https://files.sample.cloud/a", kSfz, "ast_p"),
                                     File("samples/c4.wav", "https://files.sample.cloud/b", kWav), File("Орган/до.wav", "https://files.sample.cloud/c", "x")})));
    env.http->On("GET https://files.sample.cloud/a", Json(200, kSfz));
    env.http->On("GET https://files.sample.cloud/b", Json(200, kWav));
    env.http->On("GET https://files.sample.cloud/c", Json(200, "x"));
    Client client(env.Config());
    int calls = 0;
    DownloadProgress lastProgress;
    DownloadOptions opt;
    opt.onProgress = [&](const DownloadProgress& p) {
        ++calls;
        lastProgress = p;
    };
    auto r = client.Download(Target::Pack("pck_9"), env.dir, opt);
    REQUIRE(r);
    CHECK_EQ(r->downloaded, 3);
    CHECK(r->Complete());
    CHECK_EQ(env.http->Count("POST https://api.sample.cloud/v1/downloads"), 1); // links were fresh
    CHECK_EQ(Read(env.dir / "Felt Piano.sfz"), kSfz);
    CHECK_EQ(Read(env.dir / "samples" / "c4.wav"), kWav);
    CHECK_EQ(Read(env.dir / PathFromUtf8("Орган/до.wav")), "x");
    CHECK(!fs::exists(env.dir / "samples" / "c4.wav.part"));
    CHECK(calls >= 3);
    CHECK_EQ(lastProgress.finishedFiles, 3);
    CHECK_EQ(lastProgress.finishedBytes, lastProgress.totalBytes);
    // file links get no token
    for (const auto& rq : env.http->Requests())
        if (rq.url.rfind("https://files.", 0) == 0)
            for (const auto& h : rq.headers) CHECK(h.first != "Authorization");

    // a second run skips what is already there
    auto again = client.Download(Target::Pack("pck_9"), env.dir, {});
    REQUIRE(again);
    CHECK_EQ(again->skipped, 3);
    CHECK_EQ(again->downloaded, 0);
}

TEST("download: a corrupt transfer is retried once, then reported")
{
    Env env("download_checksum");
    env.http->On("POST https://api.sample.cloud/v1/downloads", Json(200, Manifest("pack", "pck_9", {File("a.wav", "https://f/a", kWav)})));
    env.http->On("GET https://f/a", Json(200, kWav + "garbage"));
    Client client(env.Config());
    auto r = client.Download(Target::Pack("pck_9"), env.dir, {});
    REQUIRE(r);
    CHECK_EQ(env.http->Count("GET https://f/a"), 2);
    REQUIRE(r->failures.size() == 1);
    CHECK(r->failures[0].error.kind == Error::Kind::Checksum);
    CHECK(!fs::exists(env.dir / "a.wav"));
    CHECK(!fs::exists(env.dir / "a.wav.part"));
}

TEST("download: an expired link gets a fresh manifest")
{
    Env env("download_expired");
    env.http->On("POST https://api.sample.cloud/v1/downloads", Json(200, Manifest("pack", "pck_9", {File("a.wav", "https://f/old", kWav)})));
    env.http->On("POST https://api.sample.cloud/v1/downloads", Json(200, Manifest("pack", "pck_9", {File("a.wav", "https://f/new", kWav)})));
    env.http->On("GET https://f/old", Json(410, R"({"type":"https://sample.cloud/docs/api/errors/#link_expired"})"));
    env.http->On("GET https://f/new", Json(200, kWav));
    Client client(env.Config());
    auto r = client.Download(Target::Pack("pck_9"), env.dir, {});
    REQUIRE(r);
    CHECK_EQ(r->downloaded, 1);
    CHECK_EQ(env.http->Count("POST https://api.sample.cloud/v1/downloads"), 2);
}

TEST("download: links about to expire are renewed before use")
{
    Env env("download_near_expiry");
    env.http->On("POST https://api.sample.cloud/v1/downloads",
                 Json(200, Manifest("pack", "pck_9", {File("a.wav", "https://f/old", kWav)}, "2026-12-05T10:20:30.000Z")));
    env.http->On("POST https://api.sample.cloud/v1/downloads", Json(200, Manifest("pack", "pck_9", {File("a.wav", "https://f/new", kWav)})));
    env.http->On("GET https://f/new", Json(200, kWav));
    Client client(env.Config());
    auto r = client.Download(Target::Pack("pck_9"), env.dir, {});
    REQUIRE(r);
    CHECK_EQ(r->downloaded, 1);
    CHECK_EQ(env.http->Count("GET https://f/old"), 0);
}

TEST("download: unsafe manifest paths are refused")
{
    Env env("download_unsafe");
    env.http->On("POST https://api.sample.cloud/v1/downloads",
                 Json(200, Manifest("pack", "pck_9", {File("../evil.wav", "https://f/e", "x"), File("ok.wav", "https://f/o", "y")})));
    env.http->On("GET https://f/o", Json(200, "y"));
    Client client(env.Config());
    auto r = client.Download(Target::Pack("pck_9"), env.dir, {});
    REQUIRE(r);
    CHECK_EQ(r->downloaded, 1);
    REQUIRE(r->failures.size() == 1);
    CHECK(r->failures[0].error.kind == Error::Kind::UnsafePath);
    CHECK_EQ(env.http->Count("GET https://f/e"), 0);
    CHECK(!fs::exists(env.dir.parent_path() / "evil.wav"));
}

TEST("download: not entitled")
{
    Env env("download_not_entitled");
    env.http->On("POST https://api.sample.cloud/v1/downloads",
                 Json(403, R"({"type":"https://sample.cloud/docs/api/errors/#not_entitled","status":403,"offer_id":"off_1"})"));
    Client client(env.Config());
    auto r = client.Download(Target::Asset("ast_1"), env.dir, {});
    REQUIRE(!r);
    CHECK(r.error().Is("not_entitled"));
    CHECK_EQ(env.http->Requests().back().body, R"({"asset_id":"ast_1"})");
}

TEST("install: pack into the library, state.json in the CLI format")
{
    Env env("install_pack");
    env.http->On("GET https://api.sample.cloud/v1/packs/pck_9", Json(200, R"({"id":"pck_9","slug":"felt","title":"Felt: Pack?"})"));
    env.http->On("POST https://api.sample.cloud/v1/downloads",
                 Json(200, Manifest("pack", "pck_9", {File("Felt Piano.sfz", "https://f/a", kSfz, "ast_p"), File("samples/c4.wav", "https://f/b", kWav)})));
    env.http->On("GET https://f/a", Json(200, kSfz));
    env.http->On("GET https://f/b", Json(200, kWav));
    Client client(env.Config());
    LocalLibrary lib(env.dir, client.ApiBase());
    auto r = client.Install(Target::Pack("pck_9"), lib, {});
    REQUIRE(r);
    CHECK_EQ(r->state.folder, "Felt_ Pack_");
    CHECK(r->folder == env.dir / "Felt_ Pack_");
    CHECK_EQ(Read(env.dir / "Felt_ Pack_" / "samples" / "c4.wav"), kWav);
    CHECK(r->FilesWithExtension(".SFZ").size() == 1);
    CHECK(!fs::exists(env.dir / ".samplecloud" / "lock"));

    const auto state = nlohmann::json::parse(Read(env.dir / ".samplecloud" / "state.json"));
    CHECK_EQ(state["version"], 1);
    CHECK_EQ(state["api"], "https://api.sample.cloud");
    CHECK(state["cursor"].is_null());
    const auto& t = state["targets"]["pack:pck_9"];
    CHECK_EQ(t["type"], "pack");
    CHECK_EQ(t["folder"], "Felt_ Pack_");
    CHECK_EQ(t["slug"], "felt");
    CHECK_EQ(t["entitlement_id"], "ent_1");
    CHECK_EQ(t["complete"], true);
    CHECK_EQ(t["files"]["samples/c4.wav"], Sha256::Hex(kWav.data(), kWav.size()));
    CHECK_EQ(t["synced_at"], "2026-12-05T10:20:00.000Z");

    // a reinstall keeps the folder and asks for no pack details
    auto again = client.Install(Target::Pack("pck_9"), lib, {});
    REQUIRE(again);
    CHECK_EQ(again->report.skipped, 2);
    CHECK_EQ(env.http->Count("GET https://api.sample.cloud/v1/packs/"), 1);
}

TEST("install: a program goes to Sounds/<pack> and MainFile is its .sfz")
{
    Env env("install_asset");
    env.http->On("GET https://api.sample.cloud/v1/assets/ast_p",
                 Json(200, R"({"id":"ast_p","kind":"program","title":"Felt Piano","pack":{"id":"pck_9","slug":"felt","title":"Felt Pack"}})"));
    env.http->On("POST https://api.sample.cloud/v1/downloads",
                 Json(200, Manifest("asset", "ast_p", {File("Felt Piano.sfz", "https://f/a", kSfz, "ast_p"), File("samples/c4.wav", "https://f/b", kWav, "ast_s")})));
    env.http->On("GET https://f/a", Json(200, kSfz));
    env.http->On("GET https://f/b", Json(200, kWav));
    Client client(env.Config());
    LocalLibrary lib(env.dir, client.ApiBase());
    auto r = client.Install(Target::Asset("ast_p"), lib, {});
    REQUIRE(r);
    CHECK_EQ(r->state.folder, "Sounds/Felt Pack");
    CHECK(r->MainFile() == env.dir / "Sounds" / "Felt Pack" / "Felt Piano.sfz");
}

TEST("install: files a program #includes come along, and MainFile is not one of them")
{
    Env env("install_includes");
    env.http->On("GET https://api.sample.cloud/v1/assets/ast_p",
                 Json(200, R"({"id":"ast_p","kind":"program","title":"Felt Piano","pack":{"id":"pck_9","slug":"felt","title":"Felt Pack"}})"));
    // Karoryfer-style: the include ends in .sfz and sorts after the program
    const std::string kInclude = "<region> sample=samples/c4.wav\n";
    env.http->On("POST https://api.sample.cloud/v1/downloads",
                 Json(200, Manifest("asset", "ast_p",
                                    {File("Felt Piano.sfz", "https://f/a", kSfz, "ast_p"), File("controls/zones.sfz", "https://f/i", kInclude, "ast_p", "include"),
                                     File("samples/c4.wav", "https://f/b", kWav, "ast_s")})));
    env.http->On("GET https://f/a", Json(200, kSfz));
    env.http->On("GET https://f/i", Json(200, kInclude));
    env.http->On("GET https://f/b", Json(200, kWav));
    Client client(env.Config());
    LocalLibrary lib(env.dir, client.ApiBase());
    auto r = client.Install(Target::Asset("ast_p"), lib, {});
    REQUIRE(r);
    CHECK(r->manifest.files[1].IsInclude());
    CHECK(fs::exists(env.dir / "Sounds" / "Felt Pack" / "controls" / "zones.sfz"));
    CHECK(r->MainFile() == env.dir / "Sounds" / "Felt Pack" / "Felt Piano.sfz");
}

TEST("library: folder names avoid other packs and reserved names")
{
    Env env("library_folders");
    LocalLibrary lib(env.dir, kApi);
    TargetState a;
    a.target = Target::Pack("pck_1");
    a.title = "Drums";
    a.folder = "Drums";
    lib.Put(a);
    CHECK_EQ(lib.ChooseFolder(Target::Pack("pck_2"), "drums", "big-drums", ""), "drums (big-drums)");
    CHECK_EQ(lib.ChooseFolder(Target::Pack("pck_1"), "Drums", "", ""), "Drums");
    CHECK_EQ(lib.ChooseFolder(Target::Pack("pck_3"), "Sounds", "s", ""), "Sounds (s)");
    CHECK_EQ(lib.ChooseFolder(Target::Asset("ast_1"), "Kick", "", ""), "Sounds");
    CHECK_EQ(lib.ChooseFolder(Target::Asset("ast_1"), "Kick", "", "Big: Drums"), "Sounds/Big_ Drums");

    REQUIRE(lib.Save());
    LocalLibrary other(env.dir, "http://127.0.0.1:3001");
    auto loaded = other.Load();
    CHECK(!loaded);
    LocalLibrary same(env.dir, kApi);
    REQUIRE(same.Load());
    CHECK(same.Find(Target::Pack("pck_1")) != nullptr);
}

TEST("library: the lock keeps a second holder out and frees on release")
{
    Env env("library_lock");
    {
        auto lock = LibraryLock::Acquire(env.dir);
        REQUIRE(lock);
        CHECK(fs::exists(env.dir / ".samplecloud" / "lock"));
    }
    CHECK(!fs::exists(env.dir / ".samplecloud" / "lock"));
    // a lock left by a process that is gone is taken over
    Write(env.dir / ".samplecloud" / "lock", "999999999");
    auto lock = LibraryLock::Acquire(env.dir);
    CHECK(lock);
}
