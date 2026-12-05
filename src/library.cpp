#include "samplecloud/library.h"
#include "samplecloud/paths.h"

#include "json_util.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace samplecloud
{

namespace fs = std::filesystem;
using nlohmann::json;

namespace
{
constexpr const char* kStateDir = ".samplecloud";
constexpr const char* kStateFile = "state.json";

std::string Lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

#if defined(_WIN32)
fs::path KnownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    fs::path out;
    if (SHGetKnownFolderPath(id, 0, nullptr, &p) == S_OK) out = p;
    CoTaskMemFree(p);
    return out;
}
#endif

long CurrentPid()
{
#if defined(_WIN32)
    return long(GetCurrentProcessId());
#else
    return long(getpid());
#endif
}

bool ProcessAlive(long pid)
{
    if (pid <= 0) return false;
#if defined(_WIN32)
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
#else
    return kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

// Creates the file only if it does not exist yet.
bool CreateExclusive(const fs::path& file, const std::string& content)
{
#if defined(_WIN32)
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(h, content.data(), DWORD(content.size()), &written, nullptr);
    CloseHandle(h);
    return true;
#else
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return false;
    const ssize_t n = ::write(fd, content.data(), content.size());
    (void)n;
    ::close(fd);
    return true;
#endif
}
} // namespace

fs::path LocalLibrary::DefaultRoot()
{
#if defined(_WIN32)
    fs::path base = KnownFolder(FOLDERID_LocalAppData);
    if (base.empty()) base = fs::temp_directory_path();
    return base / "sample.cloud" / "Library";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : "/tmp") / "Library" / "Application Support" / "sample.cloud" / "Library";
#else
    if (const char* x = std::getenv("XDG_DATA_HOME"); x && *x) return fs::path(x) / "sample.cloud" / "Library";
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : "/tmp") / ".local" / "share" / "sample.cloud" / "Library";
#endif
}

LocalLibrary::LocalLibrary(fs::path root, std::string apiBase) : m_root(std::move(root)), m_api(std::move(apiBase)) {}

Result<void> LocalLibrary::Load()
{
    m_targets.clear();
    cursor.clear();
    cursorAt.clear();
    const fs::path file = m_root / kStateDir / kStateFile;
    std::ifstream f(file, std::ios::binary);
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    const json j = json::parse(ss.str(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return Error::Make(Error::Kind::Parse, "the library state file is not valid JSON", "bad_state");
    if (detail::Int(j, "version") != 1) return Error::Make(Error::Kind::Parse, "the library state file has an unknown format", "bad_state");
    const std::string api = detail::Str(j, "api");
    if (api != m_api)
        return Error::Make(Error::Kind::InvalidArgument, "this library folder syncs with " + api + ", not " + m_api, "other_api");
    cursor = detail::Str(j, "cursor");
    cursorAt = detail::Str(j, "cursor_at");
    for (const auto& [key, t] : detail::Obj(j, "targets").items())
    {
        const std::string type = detail::Str(t, "type");
        const std::string id = detail::Str(t, "id");
        const auto* folder = detail::Field(t, "folder");
        if ((type != "pack" && type != "asset") || id.empty() || !folder || !folder->is_string()) continue;
        TargetState s;
        s.target = {type == "pack" ? Target::Type::Pack : Target::Type::Asset, id};
        if (key != s.target.Key()) continue;
        s.title = detail::Str(t, "title", id);
        s.slug = detail::Str(t, "slug");
        s.entitlementId = detail::Str(t, "entitlement_id");
        s.folder = folder->get<std::string>();
        for (const auto& [p, h] : detail::Obj(t, "files").items())
            if (h.is_string()) s.files[p] = h.get<std::string>();
        s.complete = detail::Bool(t, "complete", true);
        s.syncedAt = detail::Str(t, "synced_at");
        m_targets[key] = std::move(s);
    }
    return {};
}

Result<void> LocalLibrary::Save() const
{
    json targets = json::object();
    for (const auto& [key, s] : m_targets)
    {
        json files = json::object();
        for (const auto& [p, h] : s.files) files[p] = h;
        targets[key] = {{"type", s.target.TypeName()},
                        {"id", s.target.id},
                        {"title", s.title},
                        {"slug", s.slug.empty() ? json(nullptr) : json(s.slug)},
                        {"entitlement_id", s.entitlementId},
                        {"folder", s.folder},
                        {"files", files},
                        {"complete", s.complete},
                        {"synced_at", s.syncedAt}};
    }
    const json j = {{"version", 1},
                    {"api", m_api},
                    {"cursor", cursor.empty() ? json(nullptr) : json(cursor)},
                    {"cursor_at", cursorAt.empty() ? json(nullptr) : json(cursorAt)},
                    {"targets", targets}};
    std::error_code ec;
    const fs::path dir = m_root / kStateDir;
    fs::create_directories(dir, ec);
    const fs::path file = dir / kStateFile;
    fs::path tmp = file;
    tmp += "." + std::to_string(CurrentPid()) + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << j.dump(2) << "\n";
        if (!f) return Error::Make(Error::Kind::Io, "cannot write the library state file", "io");
    }
    fs::rename(tmp, file, ec);
    if (ec) return Error::Make(Error::Kind::Io, "cannot replace the library state file: " + ec.message(), "io");
    return {};
}

const TargetState* LocalLibrary::Find(const Target& target) const
{
    auto it = m_targets.find(target.Key());
    return it == m_targets.end() ? nullptr : &it->second;
}

void LocalLibrary::Put(const TargetState& state) { m_targets[state.target.Key()] = state; }

void LocalLibrary::Erase(const Target& target) { m_targets.erase(target.Key()); }

std::string LocalLibrary::ChooseFolder(const Target& target, const std::string& title, const std::string& slug,
                                       const std::string& packTitle) const
{
    if (target.type == Target::Type::Asset) return packTitle.empty() ? "Sounds" : "Sounds/" + SafeName(packTitle);
    std::set<std::string> taken;
    for (const auto& [k, s] : m_targets)
        if (s.target.type == Target::Type::Pack && s.target.id != target.id) taken.insert(Lower(s.folder));
    const std::string base = SafeName(title, target.id);
    for (const std::string& name : {base, base + " (" + SafeName(slug.empty() ? target.id : slug) + ")", base + " (" + target.id + ")"})
    {
        const std::string l = Lower(name);
        if (!taken.count(l) && l != "sounds" && l != kStateDir) return name;
    }
    return target.id;
}

Result<fs::path> LocalLibrary::FilePath(const TargetState& state, const std::string& manifestPath) const
{
    auto rel = LocalRelPath(manifestPath);
    if (!rel) return rel.error();
    return SafeJoin(m_root, state.folder.empty() ? *rel : state.folder + "/" + *rel);
}

Result<std::unique_ptr<LibraryLock>> LibraryLock::Acquire(const fs::path& root)
{
    std::error_code ec;
    const fs::path dir = root / kStateDir;
    fs::create_directories(dir, ec);
    if (ec) return Error::Make(Error::Kind::Io, "cannot create " + PathToUtf8(dir) + ": " + ec.message(), "io");
    const fs::path file = dir / "lock";
    const std::string pid = std::to_string(CurrentPid());
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        if (CreateExclusive(file, pid)) return std::unique_ptr<LibraryLock>(new LibraryLock(file));
        std::ifstream f(file);
        long other = 0;
        f >> other;
        f.close();
        if (ProcessAlive(other) && other != CurrentPid())
            return Error::Make(Error::Kind::Io, "the library folder is in use by another process (pid " + std::to_string(other) + ")",
                               "library_locked");
        fs::remove(file, ec); // stale lock
    }
    return Error::Make(Error::Kind::Io, "cannot lock the library folder", "library_locked");
}

LibraryLock::~LibraryLock()
{
    std::error_code ec;
    fs::remove(m_file, ec);
}

} // namespace samplecloud
