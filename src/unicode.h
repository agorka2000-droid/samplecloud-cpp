#pragma once
// UTF-8 helpers (internal).

#include <string>

namespace samplecloud::detail
{

/// Invalid sequences become U+FFFD.
std::u32string Utf8ToU32(const std::string& s);
std::string U32ToUtf8(const std::u32string& s);
/// Unicode NFC (Windows NormalizeString, macOS CFStringNormalize). On Linux the string is returned
/// unchanged: the server already sends NFC names.
std::string NormalizeNfc(const std::string& s);

#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
#endif

} // namespace samplecloud::detail
