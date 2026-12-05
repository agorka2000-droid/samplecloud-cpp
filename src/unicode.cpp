#include "unicode.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <vector>
#endif

namespace samplecloud::detail
{

std::u32string Utf8ToU32(const std::string& s)
{
    std::u32string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size())
    {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80)
            cp = c;
        else if ((c & 0xE0) == 0xC0)
            n = 2, cp = c & 0x1F;
        else if ((c & 0xF0) == 0xE0)
            n = 3, cp = c & 0x0F;
        else if ((c & 0xF8) == 0xF0)
            n = 4, cp = c & 0x07;
        else
        {
            out += 0xFFFD;
            ++i;
            continue;
        }
        if (n > 1)
        {
            bool ok = i + n <= s.size();
            for (size_t k = 1; ok && k < n; ++k)
            {
                const unsigned char cc = static_cast<unsigned char>(s[i + k]);
                if ((cc & 0xC0) != 0x80)
                    ok = false;
                else
                    cp = (cp << 6) | (cc & 0x3F);
            }
            if (!ok)
            {
                out += 0xFFFD;
                ++i;
                continue;
            }
        }
        out += cp;
        i += n;
    }
    return out;
}

std::string U32ToUtf8(const std::u32string& s)
{
    std::string out;
    out.reserve(s.size());
    for (char32_t c : s)
    {
        if (c < 0x80)
            out += char(c);
        else if (c < 0x800)
        {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        }
        else if (c < 0x10000)
        {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
        else
        {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
#endif

std::string NormalizeNfc(const std::string& s)
{
    bool ascii = true;
    for (char c : s)
        if (static_cast<unsigned char>(c) >= 0x80) ascii = false;
    if (ascii) return s;
#if defined(_WIN32)
    const std::wstring w = Utf8ToWide(s);
    int n = NormalizeString(NormalizationC, w.data(), int(w.size()), nullptr, 0);
    for (int attempt = 0; attempt < 4 && n > 0; ++attempt)
    {
        std::wstring out(size_t(n), L'\0');
        const int r = NormalizeString(NormalizationC, w.data(), int(w.size()), out.data(), n);
        if (r > 0)
        {
            out.resize(size_t(r));
            return WideToUtf8(out);
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
        n = -r;
    }
    return s;
#elif defined(__APPLE__)
    CFStringRef str = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(s.data()), CFIndex(s.size()),
                                              kCFStringEncodingUTF8, false);
    if (!str) return s;
    CFMutableStringRef m = CFStringCreateMutableCopy(nullptr, 0, str);
    CFRelease(str);
    if (!m) return s;
    CFStringNormalize(m, kCFStringNormalizationFormC);
    const CFIndex len = CFStringGetLength(m);
    CFIndex bytes = 0;
    CFStringGetBytes(m, CFRangeMake(0, len), kCFStringEncodingUTF8, 0, false, nullptr, 0, &bytes);
    std::vector<UInt8> buf(static_cast<size_t>(bytes));
    CFStringGetBytes(m, CFRangeMake(0, len), kCFStringEncodingUTF8, 0, false, buf.data(), bytes, nullptr);
    CFRelease(m);
    return std::string(buf.begin(), buf.end());
#else
    return s;
#endif
}

} // namespace samplecloud::detail
