#include "samplecloud/paths.h"

#include "unicode.h"

#include <algorithm>
#include <cctype>

namespace samplecloud
{

namespace
{
constexpr size_t kMaxName = 150;

bool IsJsWhitespace(char32_t c)
{
    // What JavaScript's String.prototype.trim removes (the CLI uses it).
    return c == 0x09 || c == 0x0A || c == 0x0B || c == 0x0C || c == 0x0D || c == 0x20 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000 ||
           c == 0xFEFF;
}

size_t Utf16Length(const std::u32string& s)
{
    size_t n = 0;
    for (char32_t c : s) n += c > 0xFFFF ? 2 : 1;
    return n;
}

bool IsReserved(const std::u32string& s)
{
    // ^(con|prn|aux|nul|com[0-9¹²³]|lpt[0-9¹²³])(\..*)?$  (case-insensitive)
    const size_t dot = s.find(U'.');
    const std::u32string base = s.substr(0, dot);
    auto lower = [](char32_t c) { return c < 128 ? char32_t(std::tolower(int(c))) : c; };
    std::u32string b;
    for (char32_t c : base) b += lower(c);
    if (b == U"con" || b == U"prn" || b == U"aux" || b == U"nul") return true;
    if (b.size() == 4 && (b.compare(0, 3, U"com") == 0 || b.compare(0, 3, U"lpt") == 0))
    {
        const char32_t d = b[3];
        return (d >= U'0' && d <= U'9') || d == 0xB9 || d == 0xB2 || d == 0xB3;
    }
    return false;
}

Error Unsafe(const std::string& path, const char* reason)
{
    Error e = Error::Make(Error::Kind::UnsafePath, "unsafe path \"" + path + "\": " + reason, "unsafe_path");
    return e;
}
} // namespace

std::string SafeName(const std::string& name, const std::string& fallback)
{
    std::u32string s = detail::Utf8ToU32(detail::NormalizeNfc(name));
    for (char32_t& c : s)
    {
        if (c < 0x20 || c == 0x7F || c == U'<' || c == U'>' || c == U':' || c == U'"' || c == U'/' || c == U'\\' || c == U'|' ||
            c == U'?' || c == U'*')
            c = U'_';
    }
    size_t a = 0, b = s.size();
    while (a < b && IsJsWhitespace(s[a])) ++a;
    while (b > a && IsJsWhitespace(s[b - 1])) --b;
    s = s.substr(a, b - a);
    while (!s.empty() && (s.back() == U'.' || s.back() == U' ')) s.pop_back();
    if (s.empty()) s = detail::Utf8ToU32(fallback);
    if (IsReserved(s)) s.insert(s.begin(), U'_');
    if (Utf16Length(s) > kMaxName)
    {
        const size_t dot = s.rfind(U'.');
        std::u32string ext;
        if (dot != std::u32string::npos && dot > 0)
        {
            const std::u32string tail = s.substr(dot);
            if (Utf16Length(tail) <= 10) ext = tail;
        }
        const size_t budget = kMaxName - Utf16Length(ext);
        std::u32string head;
        size_t units = 0;
        for (char32_t c : s)
        {
            const size_t u = c > 0xFFFF ? 2 : 1;
            if (units + u > budget) break;
            head += c;
            units += u;
        }
        while (!head.empty() && IsJsWhitespace(head.back())) head.pop_back();
        s = head + ext;
    }
    return detail::U32ToUtf8(s);
}

Result<std::string> LocalRelPath(const std::string& manifestPath)
{
    if (manifestPath.empty()) return Unsafe(manifestPath, "empty");
    if (manifestPath.find('\0') != std::string::npos) return Unsafe(manifestPath, "NUL character");
    if (manifestPath[0] == '/' || (manifestPath.size() >= 2 && std::isalpha(static_cast<unsigned char>(manifestPath[0])) &&
                                   manifestPath[1] == ':'))
        return Unsafe(manifestPath, "absolute");
    if (manifestPath.find('\\') != std::string::npos) return Unsafe(manifestPath, "backslash");
    std::string out;
    size_t start = 0;
    while (true)
    {
        const size_t slash = manifestPath.find('/', start);
        const std::string part = manifestPath.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (part.empty() || part == "." || part == "..") return Unsafe(manifestPath, "empty, \".\" or \"..\" segment");
        if (!out.empty()) out += '/';
        out += SafeName(part);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return out;
}

std::filesystem::path PathFromUtf8(const std::string& s)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
#else
    return std::filesystem::u8path(s);
#endif
}

std::string PathToUtf8(const std::filesystem::path& p)
{
#if defined(__cpp_char8_t)
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
#else
    return p.u8string();
#endif
}

Result<std::filesystem::path> SafeJoin(const std::filesystem::path& root, const std::string& rel)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path base = fs::absolute(root, ec);
    if (ec) return Error::Make(Error::Kind::Io, "cannot resolve the folder " + PathToUtf8(root));
    base = base.lexically_normal();
    fs::path full = base;
    size_t start = 0;
    while (start <= rel.size())
    {
        const size_t slash = rel.find('/', start);
        const std::string part = rel.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty()) full /= PathFromUtf8(part);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    full = full.lexically_normal();
    const fs::path r = full.lexically_relative(base);
    if (r.empty() || r == "." || r.is_absolute() || *r.begin() == "..") return Unsafe(rel, "escapes the target folder");
    return full;
}

} // namespace samplecloud
