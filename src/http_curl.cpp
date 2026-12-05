// HttpTransport on libcurl (macOS, Linux).

#include "samplecloud/http.h"

#include <curl/curl.h>

#include <cctype>
#include <mutex>

namespace samplecloud
{

namespace
{
struct Ctx
{
    CURL* curl = nullptr;
    const BodySink* sink = nullptr;
    const std::atomic<bool>* cancel = nullptr;
    HttpResponse* resp = nullptr;
    bool sinkFailed = false;
};

size_t OnHeader(char* data, size_t size, size_t n, void* user)
{
    auto* ctx = static_cast<Ctx*>(user);
    std::string line(data, size * n);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.rfind("HTTP/", 0) == 0)
    {
        ctx->resp->headers.clear(); // a new response (after a redirect or 100 Continue)
        return size * n;
    }
    const size_t colon = line.find(':');
    if (colon != std::string::npos)
    {
        std::string name = line.substr(0, colon);
        for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
        size_t v = colon + 1;
        while (v < line.size() && line[v] == ' ') ++v;
        ctx->resp->headers.emplace_back(name, line.substr(v));
    }
    return size * n;
}

size_t OnWrite(char* data, size_t size, size_t n, void* user)
{
    auto* ctx = static_cast<Ctx*>(user);
    long status = 0;
    curl_easy_getinfo(ctx->curl, CURLINFO_RESPONSE_CODE, &status);
    if (ctx->sink && *ctx->sink && status >= 200 && status < 300)
    {
        if (!(*ctx->sink)(data, size * n))
        {
            ctx->sinkFailed = true;
            return 0;
        }
    }
    else
        ctx->resp->body.append(data, size * n);
    return size * n;
}

int OnProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    auto* ctx = static_cast<Ctx*>(user);
    return ctx->cancel && ctx->cancel->load() ? 1 : 0;
}

class CurlTransport final : public HttpTransport
{
public:
    CurlTransport()
    {
        static std::once_flag once;
        std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    }

    Result<HttpResponse> Execute(const HttpRequest& rq, const BodySink& sink, const std::atomic<bool>* cancel) override
    {
        if (cancel && cancel->load()) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");
        CURL* curl = curl_easy_init();
        if (!curl) return Error::Make(Error::Kind::Network, "curl_easy_init failed", "network_error");
        HttpResponse resp;
        Ctx ctx{curl, &sink, cancel, &resp, false};

        curl_easy_setopt(curl, CURLOPT_URL, rq.url.c_str());
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
        const long timeout = rq.timeoutSeconds > 0 ? rq.timeoutSeconds : 30;
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, timeout);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, timeout);

        if (rq.method == "GET")
            curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
        else if (rq.method == "HEAD")
            curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
        else
        {
            if (rq.method == "POST")
                curl_easy_setopt(curl, CURLOPT_POST, 1L);
            else
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, rq.method.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, rq.body.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(rq.body.size()));
        }

        curl_slist* headers = nullptr;
        for (const auto& h : rq.headers) headers = curl_slist_append(headers, (h.first + ": " + h.second).c_str());
        headers = curl_slist_append(headers, "Expect:");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, OnHeader);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, OnWrite);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, OnProgress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);

        const CURLcode rc = curl_easy_perform(curl);
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (rc == CURLE_ABORTED_BY_CALLBACK) return Error::Make(Error::Kind::Cancelled, "cancelled", "cancelled");
        if (ctx.sinkFailed) return Error::Make(Error::Kind::Io, "the transfer was aborted by the receiver", "aborted");
        if (rc != CURLE_OK) return Error::Make(Error::Kind::Network, curl_easy_strerror(rc), "network_error");
        resp.status = int(status);
        return resp;
    }
};
} // namespace

std::shared_ptr<HttpTransport> MakeDefaultTransport() { return std::make_shared<CurlTransport>(); }

} // namespace samplecloud
