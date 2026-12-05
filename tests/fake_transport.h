#pragma once
// A scripted HttpTransport: answers requests from a list of routes and records what was sent.

#include "samplecloud/http.h"

#include <algorithm>
#include <cctype>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace sctest
{

struct Reply
{
    int status = 200;
    std::string body;
    samplecloud::Headers headers;
};

inline Reply Json(int status, const std::string& body, samplecloud::Headers headers = {})
{
    return {status, body, std::move(headers)};
}

class FakeTransport final : public samplecloud::HttpTransport
{
public:
    /// Replies for requests whose "METHOD url-without-query" equals key, used in order; the last
    /// one repeats.
    void On(const std::string& key, Reply r)
    {
        std::lock_guard<std::mutex> l(m_mutex);
        m_routes[key].push_back(std::move(r));
    }
    /// A computed reply (has priority over On for the same key).
    void OnFn(const std::string& key, std::function<Reply(const samplecloud::HttpRequest&)> fn)
    {
        std::lock_guard<std::mutex> l(m_mutex);
        m_fns[key] = std::move(fn);
    }

    std::vector<samplecloud::HttpRequest> Requests()
    {
        std::lock_guard<std::mutex> l(m_mutex);
        return m_requests;
    }
    int Count(const std::string& prefix)
    {
        std::lock_guard<std::mutex> l(m_mutex);
        int n = 0;
        for (const auto& r : m_requests)
            if ((r.method + " " + r.url).rfind(prefix, 0) == 0) ++n;
        return n;
    }

    samplecloud::Result<samplecloud::HttpResponse> Execute(const samplecloud::HttpRequest& rq, const samplecloud::BodySink& sink,
                                                           const std::atomic<bool>*) override
    {
        Reply r;
        std::function<Reply(const samplecloud::HttpRequest&)> fn;
        const std::string key = rq.method + " " + rq.url.substr(0, rq.url.find('?'));
        {
            std::lock_guard<std::mutex> l(m_mutex);
            m_requests.push_back(rq);
            auto f = m_fns.find(key);
            if (f != m_fns.end())
                fn = f->second;
            else
            {
                auto it = m_routes.find(key);
                if (it == m_routes.end() || it->second.empty())
                    return samplecloud::Error::Make(samplecloud::Error::Kind::Network, "no route for " + key, "network_error");
                r = it->second.front();
                if (it->second.size() > 1) it->second.pop_front();
            }
        }
        if (fn) r = fn(rq);
        samplecloud::HttpResponse resp;
        resp.status = r.status;
        for (auto h : r.headers)
        {
            for (char& c : h.first) c = char(std::tolower(static_cast<unsigned char>(c)));
            resp.headers.push_back(h);
        }
        if (sink && resp.IsSuccess())
        {
            // deliver in small chunks, like a real transfer
            for (size_t i = 0; i < r.body.size(); i += 7)
                if (!sink(r.body.data() + i, std::min<size_t>(7, r.body.size() - i)))
                    return samplecloud::Error::Make(samplecloud::Error::Kind::Io, "aborted", "aborted");
        }
        else
            resp.body = r.body;
        return resp;
    }

private:
    std::mutex m_mutex;
    std::map<std::string, std::deque<Reply>> m_routes;
    std::map<std::string, std::function<Reply(const samplecloud::HttpRequest&)>> m_fns;
    std::vector<samplecloud::HttpRequest> m_requests;
};

} // namespace sctest
