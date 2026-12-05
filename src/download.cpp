// Client::Download and Client::Install: parallel downloads with checks, into a folder or the
// shared library.

#include "samplecloud/client.h"
#include "samplecloud/paths.h"
#include "samplecloud/sha256.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <map>
#include <thread>

namespace samplecloud
{

namespace fs = std::filesystem;

namespace
{
struct Job
{
    ManifestFile file;
    fs::path dest;
};

std::string LowerExt(const fs::path& p)
{
    std::string e = PathToUtf8(p.extension());
    for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

bool ReplaceFile(const fs::path& from, const fs::path& to)
{
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec) return true;
    fs::remove(to, ec);
    fs::rename(from, to, ec);
    return !ec;
}
} // namespace

Result<DownloadReport> Client::Download(const Target& target, const fs::path& folder, const DownloadOptions& options,
                                        DownloadManifest* manifestOut)
{
    auto first = CreateDownload(target);
    if (!first) return first.error();

    std::mutex mutex; // guards everything below that threads share
    DownloadManifest manifest = *first;
    int manifestGeneration = 0;
    std::map<std::string, size_t> indexByPath;
    auto reindex = [&] {
        indexByPath.clear();
        for (size_t i = 0; i < manifest.files.size(); ++i) indexByPath[manifest.files[i].path] = i;
    };
    reindex();

    DownloadReport report;
    DownloadProgress progress;
    std::vector<Job> jobs;
    for (const auto& f : manifest.files)
    {
        progress.totalFiles++;
        progress.totalBytes += f.sizeBytes;
        auto rel = LocalRelPath(f.path);
        Result<fs::path> dest = rel ? SafeJoin(folder, *rel) : Result<fs::path>(rel.error());
        if (!dest)
        {
            report.failures.push_back({f.path, dest.error()});
            progress.finishedFiles++;
            progress.finishedBytes += f.sizeBytes;
            continue;
        }
        jobs.push_back({f, *dest});
    }

    auto report_progress = [&](const std::string& path) {
        // called with mutex held
        progress.currentPath = path;
        if (options.onProgress) options.onProgress(progress);
    };
    auto cancelled = [&] { return options.cancel && options.cancel->load(); };

    // Fresh links, at most one refresh per expiry; returns false (with err) if none could be had.
    auto refresh = [&](int seenGeneration, Error& err) -> bool {
        if (manifestGeneration != seenGeneration) return true; // another thread did it
        auto fresh = CreateDownload(target);
        if (!fresh)
        {
            err = fresh.error();
            return false;
        }
        manifest = *fresh;
        ++manifestGeneration;
        reindex();
        return true;
    };

    // `reported`: bytes of this file already counted in progress.finishedBytes.
    auto downloadOne = [&](const Job& job, int64_t& reported) -> Result<std::string> {
        const ManifestFile& f = job.file;
        // already there?
        std::error_code ec;
        if (fs::is_regular_file(job.dest, ec) && (f.sizeBytes <= 0 || int64_t(fs::file_size(job.dest, ec)) == f.sizeBytes))
        {
            auto h = Sha256File(job.dest);
            if (h && (f.sha256.empty() || *h == f.sha256)) return std::string("skip:") + *h;
        }
        fs::create_directories(job.dest.parent_path(), ec);
        fs::path part = job.dest;
        part += ".part";

        bool checksumRetried = false;
        int backoffMs = 1000;
        Error last = Error::Make(Error::Kind::Network, "download failed", "download_failed");
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            if (cancelled()) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");
            {
                std::lock_guard<std::mutex> lock(mutex);
                progress.finishedBytes -= reported; // a new attempt starts from zero
                reported = 0;
            }
            std::string url;
            int generation;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (manifest.expiresAtMs && Now() > manifest.expiresAtMs - 60000)
                {
                    Error err;
                    if (!refresh(manifestGeneration, err)) return err;
                }
                auto it = indexByPath.find(f.path);
                if (it == indexByPath.end())
                    return Error::Make(Error::Kind::Api, "the file is no longer in the pack", "not_in_manifest");
                url = manifest.files[it->second].url;
                generation = manifestGeneration;
            }

            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            if (!out) return Error::Make(Error::Kind::Io, "cannot write " + PathToUtf8(part), "io");
            Sha256 hash;
            int64_t bytes = 0;
            auto lastReport = std::chrono::steady_clock::now();
            HttpRequest rq;
            rq.url = url;
            rq.headers = {{"User-Agent", m_userAgent}};
            rq.timeoutSeconds = 60;
            auto resp = m_cfg.transport->Execute(
                rq,
                [&](const char* data, size_t n) {
                    out.write(data, std::streamsize(n));
                    if (!out) return false;
                    hash.Update(data, n);
                    bytes += int64_t(n);
                    const auto now = std::chrono::steady_clock::now();
                    if (now - lastReport > std::chrono::milliseconds(100))
                    {
                        lastReport = now;
                        std::lock_guard<std::mutex> lock(mutex);
                        progress.finishedBytes += bytes - reported;
                        reported = bytes;
                        report_progress(f.path);
                    }
                    return true;
                },
                options.cancel);
            out.close();

            if (!resp)
            {
                fs::remove(part, ec);
                if (resp.error().kind == Error::Kind::Cancelled) return resp.error();
                if (resp.error().kind == Error::Kind::Io && out.fail())
                    return Error::Make(Error::Kind::Io, "cannot write " + PathToUtf8(part) + " (disk full?)", "io");
                last = resp.error();
                Sleep(backoffMs, options.cancel);
                backoffMs *= 2;
                continue;
            }
            const int status = resp->status;
            if (status == 403 || status == 410) // the link expired
            {
                fs::remove(part, ec);
                std::lock_guard<std::mutex> lock(mutex);
                Error err;
                if (!refresh(generation, err)) return err;
                last = Error::Make(Error::Kind::Api, "the download link expired", "link_expired");
                last.status = status;
                continue;
            }
            if (!resp->IsSuccess())
            {
                fs::remove(part, ec);
                last = Error::Make(Error::Kind::Api, "HTTP " + std::to_string(status) + " for " + f.path, "http_" + std::to_string(status));
                last.status = status;
                if (status < 500 && status != 429) return last;
                Sleep(backoffMs, options.cancel);
                backoffMs *= 2;
                continue;
            }
            const std::string hex = hash.FinishHex();
            if ((f.sizeBytes > 0 && bytes != f.sizeBytes) || (!f.sha256.empty() && hex != f.sha256))
            {
                fs::remove(part, ec);
                last = Error::Make(Error::Kind::Checksum,
                                   "size or sha256 mismatch for " + f.path + " (" + std::to_string(bytes) + " bytes)", "checksum_mismatch");
                if (checksumRetried) return last;
                checksumRetried = true;
                continue;
            }
            if (!ReplaceFile(part, job.dest))
            {
                fs::remove(part, ec);
                return Error::Make(Error::Kind::Io, "cannot move the file into place: " + PathToUtf8(job.dest), "io");
            }
            return hex;
        }
        return last;
    };

    size_t next = 0;
    auto worker = [&] {
        for (;;)
        {
            size_t i;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (next >= jobs.size() || cancelled()) return;
                i = next++;
            }
            const Job& job = jobs[i];
            int64_t reported = 0;
            auto r = downloadOne(job, reported);
            std::lock_guard<std::mutex> lock(mutex);
            progress.finishedFiles++;
            progress.finishedBytes += job.file.sizeBytes - reported;
            if (r)
            {
                const std::string& v = *r;
                if (v.rfind("skip:", 0) == 0)
                {
                    report.skipped++;
                    report.files[job.file.path] = v.substr(5);
                }
                else
                {
                    report.downloaded++;
                    report.files[job.file.path] = v;
                }
            }
            else if (r.error().kind != Error::Kind::Cancelled)
                report.failures.push_back({job.file.path, r.error()});
            report_progress(job.file.path);
        }
    };

    const int n = std::clamp(options.parallel, 1, 16);
    std::vector<std::thread> threads;
    for (int t = 1; t < std::min<int>(n, int(jobs.size())); ++t) threads.emplace_back(worker);
    worker();
    for (auto& t : threads) t.join();

    if (manifestOut) *manifestOut = manifest;
    if (cancelled()) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");
    return report;
}

Result<InstallResult> Client::Install(const Target& target, LocalLibrary& library, const DownloadOptions& options)
{
    // One install at a time per process (several plugin instances share a process); the lock
    // file keeps other processes out.
    static std::mutex installMutex;
    std::lock_guard<std::mutex> processLock(installMutex);
    auto lock = LibraryLock::Acquire(library.Root());
    if (!lock) return lock.error();
    if (auto loaded = library.Load(); !loaded) return loaded.error();

    TargetState state;
    if (const TargetState* existing = library.Find(target))
        state = *existing;
    else
    {
        state.target = target;
        std::string packTitle;
        if (target.type == Target::Type::Pack)
        {
            if (auto p = GetPack(target.id))
            {
                state.title = p->title;
                state.slug = p->slug;
            }
        }
        else if (auto a = GetAsset(target.id))
        {
            state.title = a->title;
            if (a->pack)
            {
                state.slug = a->pack->slug;
                packTitle = a->pack->title;
            }
        }
        if (state.title.empty()) state.title = target.id;
        state.folder = library.ChooseFolder(target, state.title, state.slug, packTitle);
    }

    auto folder = SafeJoin(library.Root(), state.folder);
    if (!folder) return folder.error();

    InstallResult result;
    auto report = Download(target, *folder, options, &result.manifest);
    if (!report) return report.error();

    state.entitlementId = result.manifest.entitlementId;
    state.files = report->files;
    state.complete = report->Complete();
    state.syncedAt = FormatIsoTime(Now());
    library.Put(state);
    if (auto saved = library.Save(); !saved) return saved.error();

    result.folder = *folder;
    result.state = state;
    result.report = std::move(*report);
    return result;
}

fs::path InstallResult::MainFile() const
{
    if (state.target.type != Target::Type::Asset) return {};
    fs::path best;
    for (const auto& f : manifest.files)
    {
        if (f.assetId != state.target.id || f.IsInclude() || !report.files.count(f.path)) continue;
        auto rel = LocalRelPath(f.path);
        if (!rel) continue;
        auto p = SafeJoin(folder, *rel);
        if (!p) continue;
        if (best.empty() || LowerExt(*p) == ".sfz") best = *p;
    }
    return best;
}

std::vector<fs::path> InstallResult::FilesWithExtension(const std::string& ext) const
{
    std::string want = ext;
    for (char& c : want) c = char(std::tolower(static_cast<unsigned char>(c)));
    std::vector<fs::path> out;
    for (const auto& [path, hash] : report.files)
    {
        auto rel = LocalRelPath(path);
        if (!rel) continue;
        auto p = SafeJoin(folder, *rel);
        if (p && LowerExt(*p) == want) out.push_back(*p);
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace samplecloud
