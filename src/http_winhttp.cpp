// HttpTransport on WinHTTP (Windows): system proxy settings, system certificate store.

#include "samplecloud/http.h"

#include "unicode.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <vector>

namespace samplecloud
{

namespace
{
struct Handle
{
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET x = nullptr) : h(x) {}
    ~Handle()
    {
        if (h) WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

Error NetError(const char* what)
{
    const DWORD code = GetLastError();
    std::string msg = std::string(what) + " failed (WinHTTP error " + std::to_string(code) + ")";
    switch (code)
    {
    case ERROR_WINHTTP_TIMEOUT: msg = std::string(what) + ": timed out"; break;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: msg = "the server name could not be resolved"; break;
    case ERROR_WINHTTP_CANNOT_CONNECT: msg = "could not connect to the server"; break;
    case ERROR_WINHTTP_CONNECTION_ERROR: msg = "the connection was reset"; break;
    case ERROR_WINHTTP_SECURE_FAILURE: msg = "TLS error (certificate or protocol)"; break;
    default: break;
    }
    return Error::Make(Error::Kind::Network, msg, "network_error");
}

class WinHttpTransport final : public HttpTransport
{
public:
    WinHttpTransport()
    {
        m_session = WinHttpOpen(L"samplecloud-cpp", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
        if (!m_session) // before Windows 8.1
            m_session = WinHttpOpen(L"samplecloud-cpp", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
        if (m_session)
        {
            DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
            protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
            if (!WinHttpSetOption(m_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols))
            {
                protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
                WinHttpSetOption(m_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
            }
        }
    }

    ~WinHttpTransport() override
    {
        if (m_session) WinHttpCloseHandle(m_session);
    }

    Result<HttpResponse> Execute(const HttpRequest& rq, const BodySink& sink, const std::atomic<bool>* cancel) override
    {
        if (!m_session) return NetError("WinHttpOpen");
        if (cancel && cancel->load()) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");

        const std::wstring url = detail::Utf8ToWide(rq.url);
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof uc;
        uc.dwHostNameLength = DWORD(-1);
        uc.dwUrlPathLength = DWORD(-1);
        uc.dwExtraInfoLength = DWORD(-1);
        uc.dwSchemeLength = DWORD(-1);
        if (!WinHttpCrackUrl(url.c_str(), DWORD(url.size()), 0, &uc))
            return Error::Make(Error::Kind::InvalidArgument, "invalid URL: " + rq.url, "invalid_url");
        const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
        std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
        if (path.empty()) path = L"/";
        const bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;

        Handle conn(WinHttpConnect(m_session, host.c_str(), uc.nPort, 0));
        if (!conn) return NetError("connect");
        const std::wstring method = detail::Utf8ToWide(rq.method);
        Handle req(WinHttpOpenRequest(conn.h, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0));
        if (!req) return NetError("open request");
        const int ms = rq.timeoutSeconds > 0 ? rq.timeoutSeconds * 1000 : 30000;
        WinHttpSetTimeouts(req.h, ms, ms, ms, ms);

        std::wstring headers;
        for (const auto& h : rq.headers) headers += detail::Utf8ToWide(h.first + ": " + h.second) + L"\r\n";

        LPVOID body = rq.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(rq.body.data());
        if (!WinHttpSendRequest(req.h, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                headers.empty() ? 0 : DWORD(-1), body, DWORD(rq.body.size()), DWORD(rq.body.size()), 0))
            return NetError("send request");
        if (!WinHttpReceiveResponse(req.h, nullptr)) return NetError("receive response");

        HttpResponse resp;
        DWORD status = 0, size = sizeof status;
        WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                            &size, WINHTTP_NO_HEADER_INDEX);
        resp.status = int(status);
        ParseHeaders(req.h, resp);

        const bool toSink = sink && resp.IsSuccess();
        std::vector<char> buf(64 * 1024);
        for (;;)
        {
            if (cancel && cancel->load()) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req.h, &avail)) return NetError("read");
            if (avail == 0) break;
            DWORD read = 0;
            if (!WinHttpReadData(req.h, buf.data(), DWORD(std::min<size_t>(avail, buf.size())), &read)) return NetError("read");
            if (read == 0) break;
            if (toSink)
            {
                if (!sink(buf.data(), read)) return Error::Make(Error::Kind::Io, "the transfer was aborted by the receiver", "aborted");
            }
            else
                resp.body.append(buf.data(), read);
        }
        return resp;
    }

private:
    static void ParseHeaders(HINTERNET req, HttpResponse& resp)
    {
        DWORD size = 0;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &size,
                            WINHTTP_NO_HEADER_INDEX);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return;
        std::wstring raw(size / sizeof(wchar_t), L'\0');
        if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw.data(), &size,
                                 WINHTTP_NO_HEADER_INDEX))
            return;
        const std::string text = detail::WideToUtf8(raw.substr(0, size / sizeof(wchar_t)));
        size_t pos = text.find("\r\n"); // skip the status line
        while (pos != std::string::npos && pos + 2 < text.size())
        {
            const size_t start = pos + 2;
            pos = text.find("\r\n", start);
            const std::string line = text.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
            const size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string name = line.substr(0, colon);
            for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
            size_t v = colon + 1;
            while (v < line.size() && line[v] == ' ') ++v;
            resp.headers.emplace_back(name, line.substr(v));
        }
    }

    HINTERNET m_session = nullptr;
};
} // namespace

std::shared_ptr<HttpTransport> MakeDefaultTransport() { return std::make_shared<WinHttpTransport>(); }

} // namespace samplecloud
