#pragma once
// HTTP transport: the one place that talks to the network. The default one uses WinHTTP on
// Windows and libcurl elsewhere; tests and hosts with their own network stack plug in their own.

#include "samplecloud/result.h"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace samplecloud
{

using Headers = std::vector<std::pair<std::string, std::string>>;

struct HttpRequest
{
    std::string method = "GET";
    std::string url;
    Headers headers;
    std::string body;
    /// Connect timeout, and the longest a transfer may stall without receiving data.
    int timeoutSeconds = 30;
};

struct HttpResponse
{
    int status = 0;
    Headers headers; ///< names in lower case
    /// The body, unless a sink took it (2xx responses of a streamed request).
    std::string body;

    /// Value of a header (name in any case), empty if absent.
    std::string Header(const std::string& name) const;
    bool IsSuccess() const { return status >= 200 && status < 300; }
};

/// Receives the body of a 2xx response in chunks. Return false to abort the transfer.
using BodySink = std::function<bool(const char* data, std::size_t size)>;

class HttpTransport
{
public:
    virtual ~HttpTransport() = default;

    /// Performs the request. With a sink, the body of a 2xx response goes to the sink and
    /// HttpResponse::body stays empty; the body of any other status is collected into body.
    /// Returns an Error only when there is no HTTP response (Network or Cancelled).
    /// Must be safe to call from several threads at once.
    virtual Result<HttpResponse> Execute(const HttpRequest& request, const BodySink& sink,
                                         const std::atomic<bool>* cancel) = 0;

    Result<HttpResponse> Send(const HttpRequest& request, const std::atomic<bool>* cancel = nullptr)
    {
        return Execute(request, BodySink{}, cancel);
    }
};

/// WinHTTP on Windows (system proxy settings), libcurl on macOS and Linux.
std::shared_ptr<HttpTransport> MakeDefaultTransport();

/// "a=1&b=x%20y" from pairs (application/x-www-form-urlencoded, also used for query strings).
std::string FormEncode(const std::vector<std::pair<std::string, std::string>>& fields);
std::string UrlEncode(const std::string& s);

} // namespace samplecloud
