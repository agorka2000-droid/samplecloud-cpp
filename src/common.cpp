// Error strings, HTTP helpers and time formatting.

#include "samplecloud/http.h"
#include "samplecloud/models.h"
#include "samplecloud/result.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace samplecloud
{

const char* ToString(Error::Kind kind)
{
    switch (kind)
    {
    case Error::Kind::Network: return "network";
    case Error::Kind::Api: return "api";
    case Error::Kind::OAuth: return "oauth";
    case Error::Kind::NotSignedIn: return "not signed in";
    case Error::Kind::Parse: return "parse";
    case Error::Kind::Cancelled: return "cancelled";
    case Error::Kind::Io: return "io";
    case Error::Kind::UnsafePath: return "unsafe path";
    case Error::Kind::Checksum: return "checksum";
    case Error::Kind::InvalidArgument: return "invalid argument";
    }
    return "error";
}

std::string Error::ToString() const
{
    std::string s = samplecloud::ToString(kind);
    if (status) s += " " + std::to_string(status);
    if (!code.empty()) s += " " + code;
    if (!message.empty()) s += ": " + message;
    if (!requestId.empty()) s += " (" + requestId + ")";
    return s;
}

std::string HttpResponse::Header(const std::string& name) const
{
    std::string lower;
    for (char c : name) lower += char(std::tolower(static_cast<unsigned char>(c)));
    for (const auto& h : headers)
        if (h.first == lower) return h.second;
    return {};
}

std::string UrlEncode(const std::string& s)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
    {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
            out += char(c);
        else
        {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string FormEncode(const std::vector<std::pair<std::string, std::string>>& fields)
{
    std::string out;
    for (const auto& f : fields)
    {
        if (!out.empty()) out += '&';
        out += UrlEncode(f.first);
        out += '=';
        out += UrlEncode(f.second);
    }
    return out;
}

namespace
{
// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm).
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + int64_t(doe) - 719468;
}

void CivilFromDays(int64_t z, int64_t& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = unsigned(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = int64_t(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
}

bool Digits(const std::string& s, size_t pos, size_t n, int& out)
{
    if (pos + n > s.size()) return false;
    out = 0;
    for (size_t i = pos; i < pos + n; ++i)
    {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        out = out * 10 + (s[i] - '0');
    }
    return true;
}
} // namespace

int64_t ParseIsoTime(const std::string& s)
{
    int y, mo, d, h, mi, se;
    if (!Digits(s, 0, 4, y) || s.size() < 19 || s[4] != '-' || !Digits(s, 5, 2, mo) || s[7] != '-' || !Digits(s, 8, 2, d) ||
        (s[10] != 'T' && s[10] != 't' && s[10] != ' ') || !Digits(s, 11, 2, h) || s[13] != ':' || !Digits(s, 14, 2, mi) ||
        s[16] != ':' || !Digits(s, 17, 2, se))
        return 0;
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return 0;
    size_t p = 19;
    int64_t ms = 0;
    if (p < s.size() && s[p] == '.')
    {
        ++p;
        int64_t scale = 100;
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p])))
        {
            ms += (s[p] - '0') * scale;
            scale /= 10;
            ++p;
        }
    }
    int64_t offsetMin = 0;
    if (p < s.size() && (s[p] == 'Z' || s[p] == 'z'))
        ++p;
    else if (p < s.size() && (s[p] == '+' || s[p] == '-'))
    {
        int oh, om;
        const bool colon = p + 3 < s.size() && s[p + 3] == ':';
        if (!Digits(s, p + 1, 2, oh) || !Digits(s, p + (colon ? 4 : 3), 2, om)) return 0;
        offsetMin = (oh * 60 + om) * (s[p] == '-' ? -1 : 1);
        p += colon ? 6 : 5;
    }
    else
        return 0;
    const int64_t days = DaysFromCivil(y, unsigned(mo), unsigned(d));
    return ((days * 86400 + h * 3600 + mi * 60 + se) - offsetMin * 60) * 1000 + ms;
}

std::string FormatIsoTime(int64_t ms)
{
    int64_t secs = ms >= 0 ? ms / 1000 : (ms - 999) / 1000;
    const int msPart = int(ms - secs * 1000);
    int64_t days = secs >= 0 ? secs / 86400 : (secs - 86399) / 86400;
    int64_t rem = secs - days * 86400;
    int64_t y;
    unsigned m, d;
    CivilFromDays(days, y, m, d);
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04lld-%02u-%02uT%02d:%02d:%02d.%03dZ", static_cast<long long>(y), m, d, int(rem / 3600),
                  int(rem % 3600 / 60), int(rem % 60), msPart);
    return buf;
}

} // namespace samplecloud
