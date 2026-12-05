#pragma once
// Turning server-provided names and paths into local ones that are valid on Windows, macOS and
// Linux and cannot escape the target folder. Same rules as the sample.cloud command-line client,
// so both put a file at the same place.

#include "samplecloud/result.h"

#include <filesystem>
#include <string>

namespace samplecloud
{

/// One file or folder name (UTF-8) made valid everywhere: NFC, characters Windows forbids become
/// "_", trailing dots and spaces go, reserved device names (CON, NUL, ...) get a leading "_",
/// at most 150 UTF-16 units keeping an extension of up to 10. Empty results become `fallback`.
std::string SafeName(const std::string& name, const std::string& fallback = "_");

/// A manifest path ("Loops/Dusty Keys 90 Am.wav") as a local relative path with "/" separators.
/// UnsafePath error for absolute paths, drive letters, backslashes, NUL, empty, "." and ".."
/// segments.
Result<std::string> LocalRelPath(const std::string& manifestPath);

/// root + a "/"-separated relative UTF-8 path; UnsafePath error unless the result is strictly
/// inside root.
Result<std::filesystem::path> SafeJoin(const std::filesystem::path& root, const std::string& rel);

/// UTF-8 string <-> std::filesystem::path, correct on Windows whatever the ANSI code page.
std::filesystem::path PathFromUtf8(const std::string& s);
std::string PathToUtf8(const std::filesystem::path& p);

} // namespace samplecloud
