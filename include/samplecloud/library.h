#pragma once
// The local library folder: where downloaded packs and sounds live, and its state file
// <root>/.samplecloud/state.json. Same layout and state format as the sample.cloud command-line
// client's `sync`, so the client, the plugin and the CLI can share one folder:
//
//   <root>/<Pack Title>/...                 a pack, files at their manifest paths
//   <root>/Sounds/<Pack Title>/...          single sounds, grouped by their pack
//   <root>/.samplecloud/state.json          what is where (targets, file index)
//   <root>/.samplecloud/lock                held while a process changes the folder

#include "samplecloud/models.h"
#include "samplecloud/result.h"

#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace samplecloud
{

struct TargetState
{
    Target target;
    std::string title;
    std::string slug; ///< the pack slug, or the slug of a sound's pack
    std::string entitlementId;
    std::string folder; ///< "/"-separated, relative to the root: "Big Rusty Drums", "Sounds/Big Rusty Drums"
    std::map<std::string, std::string> files; ///< manifest path -> sha256, for files on disk
    bool complete = true; ///< false when some files failed
    std::string syncedAt;
};

class LocalLibrary
{
public:
    /// %LOCALAPPDATA%\sample.cloud\Library, ~/Library/Application Support/sample.cloud/Library,
    /// $XDG_DATA_HOME/sample.cloud/Library (~/.local/share/...).
    static std::filesystem::path DefaultRoot();

    LocalLibrary(std::filesystem::path root, std::string apiBase);

    const std::filesystem::path& Root() const { return m_root; }
    const std::string& ApiBase() const { return m_api; }

    /// Reads state.json. A missing file is an empty library; a file for another API base or in an
    /// unknown format is an error (use another folder).
    Result<void> Load();
    /// Writes state.json atomically.
    Result<void> Save() const;

    const TargetState* Find(const Target& target) const;
    void Put(const TargetState& state);
    void Erase(const Target& target);
    const std::map<std::string, TargetState>& Targets() const { return m_targets; }

    /// Folder for a target not in the library yet: the pack title ("Big Rusty Drums", then
    /// "Big Rusty Drums (slug)" if another pack has it); sounds go to "Sounds/<pack title>".
    std::string ChooseFolder(const Target& target, const std::string& title, const std::string& slug,
                             const std::string& packTitle) const;

    /// Absolute path of a file of a target (folder + manifest path), or an UnsafePath error.
    Result<std::filesystem::path> FilePath(const TargetState& state, const std::string& manifestPath) const;

    /// Cursor of the library change feed (kept for the command-line client's sync).
    std::string cursor, cursorAt;

private:
    std::filesystem::path m_root;
    std::string m_api;
    std::map<std::string, TargetState> m_targets;
};

/// Exclusive hold on a library folder (<root>/.samplecloud/lock with the process id). A lock left
/// by a process that no longer runs is taken over.
class LibraryLock
{
public:
    static Result<std::unique_ptr<LibraryLock>> Acquire(const std::filesystem::path& root);
    ~LibraryLock();
    LibraryLock(const LibraryLock&) = delete;
    LibraryLock& operator=(const LibraryLock&) = delete;

private:
    explicit LibraryLock(std::filesystem::path file) : m_file(std::move(file)) {}
    std::filesystem::path m_file;
};

} // namespace samplecloud
