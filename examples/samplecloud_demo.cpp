// samplecloud-demo: the library from the command line.
//
//   samplecloud-demo login                      sign in with a code shown here (device flow)
//   samplecloud-demo me
//   samplecloud-demo search <text> [--kind program|sample|preset]
//   samplecloud-demo library
//   samplecloud-demo install <pck_...|ast_...> [--root <folder>] [--accept-terms]
//   samplecloud-demo logout
//
// Options: --api <url> (default https://api.sample.cloud), --client-id <app_...> (or env
// SAMPLECLOUD_CLIENT_ID). Tokens go to the OS credential store under "samplecloud-demo".

#include <samplecloud/samplecloud.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

using namespace samplecloud;

namespace
{
std::vector<std::string> Args(int argc, char** argv)
{
    std::vector<std::string> out;
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    int n = 0;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 0; i < n; ++i)
    {
        const int len = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(size_t(len > 0 ? len - 1 : 0), '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, w[i], -1, s.data(), len, nullptr, nullptr);
        out.push_back(s);
    }
    LocalFree(w);
#else
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i]);
#endif
    return out;
}

int Fail(const Error& e)
{
    std::fprintf(stderr, "error: %s\n", e.ToString().c_str());
    return 1;
}

void Usage()
{
    std::puts("usage: samplecloud-demo [--api URL] [--client-id ID] <login|me|search TEXT [--kind K]|library|install ID [--root DIR] "
              "[--accept-terms]|logout>");
}
} // namespace

int main(int argc, char** argv)
{
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
#endif
    const auto args = Args(argc, argv);
    ClientConfig cfg;
    cfg.userAgent = "samplecloud-demo/0.1";
    cfg.tokenStore = MakeDefaultTokenStore("samplecloud-demo");
    if (const char* id = std::getenv("SAMPLECLOUD_CLIENT_ID")) cfg.clientId = id;
    if (const char* api = std::getenv("SAMPLECLOUD_API")) cfg.apiBase = api;

    std::vector<std::string> pos;
    std::string kind, root;
    bool acceptTerms = false;
    for (size_t i = 1; i < args.size(); ++i)
    {
        const std::string& a = args[i];
        auto next = [&]() -> std::string { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--api")
            cfg.apiBase = next();
        else if (a == "--client-id")
            cfg.clientId = next();
        else if (a == "--kind")
            kind = next();
        else if (a == "--root")
            root = next();
        else if (a == "--accept-terms")
            acceptTerms = true;
        else
            pos.push_back(a);
    }
    if (pos.empty())
    {
        Usage();
        return 2;
    }
    Client client(cfg);
    const std::string& cmd = pos[0];

    if (cmd == "login")
    {
        auto da = client.StartDeviceAuthorization();
        if (!da) return Fail(da.error());
        std::printf("Open %s\nand confirm the code %s\n", da->verificationUriComplete.c_str(), da->userCode.c_str());
        std::fflush(stdout);
        auto r = client.WaitForDeviceAuthorization(*da);
        if (!r) return Fail(r.error());
        auto me = client.Me();
        std::printf("Signed in%s%s\n", me ? " as " : "", me ? me->name.c_str() : "");
        return 0;
    }
    if (cmd == "logout")
    {
        (void)client.SignOut();
        std::puts("Signed out");
        return 0;
    }
    if (cmd == "me")
    {
        auto me = client.Me();
        if (!me) return Fail(me.error());
        std::printf("%s  %s  %s\n", me->id.c_str(), me->name.c_str(), me->email.c_str());
        return 0;
    }
    if (cmd == "search")
    {
        AssetQuery q;
        for (size_t i = 1; i < pos.size(); ++i) q.q += (i > 1 ? " " : "") + pos[i];
        q.kind = kind;
        q.limit = 20;
        auto page = client.SearchAssets(q);
        if (!page) return Fail(page.error());
        for (const auto& a : page->items)
            std::printf("%-30s %-8s %-40s %s\n", a.id.c_str(), a.kind.c_str(), a.title.c_str(), a.pack ? a.pack->title.c_str() : "");
        if (page->total) std::printf("%lld results\n", static_cast<long long>(*page->total));
        return 0;
    }
    if (cmd == "library")
    {
        LibraryQuery q;
        q.limit = 200;
        for (;;)
        {
            auto page = client.Library(q);
            if (!page) return Fail(page.error());
            for (const auto& item : page->items)
            {
                const std::string title = item.pack ? item.pack->title : item.asset ? item.asset->title : std::string();
                std::printf("%-30s %-6s %s\n", item.entitlement.target.id.c_str(), item.entitlement.target.TypeName(), title.c_str());
            }
            if (!page->hasMore || page->nextCursor.empty()) break;
            q.cursor = page->nextCursor;
        }
        return 0;
    }
    if (cmd == "install" && pos.size() >= 2)
    {
        const Target target = Target::FromId(pos[1]);
        auto acq = client.Acquire(target, acceptTerms);
        if (!acq)
        {
            if (acq.error().Is("terms_not_accepted"))
            {
                std::printf("Read the terms at %s and run again with --accept-terms\n", TermsUrl(acq.error()).c_str());
                return 1;
            }
            return Fail(acq.error());
        }
        LocalLibrary lib(root.empty() ? LocalLibrary::DefaultRoot() : PathFromUtf8(root), client.ApiBase());
        DownloadOptions opt;
        opt.onProgress = [](const DownloadProgress& p) {
            std::printf("\r%d/%d files, %lld/%lld KB   ", p.finishedFiles, p.totalFiles, static_cast<long long>(p.finishedBytes / 1024),
                        static_cast<long long>(p.totalBytes / 1024));
            std::fflush(stdout);
        };
        auto r = client.Install(target, lib, opt);
        std::puts("");
        if (!r) return Fail(r.error());
        std::printf("%d downloaded, %d already there, %zu failed\n%s\n", r->report.downloaded, r->report.skipped, r->report.failures.size(),
                    PathToUtf8(r->folder).c_str());
        for (const auto& f : r->report.failures) std::printf("  %s: %s\n", f.path.c_str(), f.error.ToString().c_str());
        if (auto main = r->MainFile(); !main.empty()) std::printf("main file: %s\n", PathToUtf8(main).c_str());
        return r->report.Complete() ? 0 : 1;
    }
    Usage();
    return 2;
}
