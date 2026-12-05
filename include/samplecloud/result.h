#pragma once
// Error and Result<T>: every call of the library returns one of these instead of throwing.

#include <nlohmann/json.hpp>

#include <string>
#include <utility>
#include <variant>

namespace samplecloud
{

struct Error
{
    enum class Kind
    {
        Network,      ///< no response: DNS, TLS, connection, timeout
        Api,          ///< the API answered with an error (problem+json); see status and code
        OAuth,        ///< the authorization server answered with an OAuth error; see code
        NotSignedIn,  ///< no stored session, or the session ended (refresh token rejected)
        Parse,        ///< a response that is not the expected JSON
        Cancelled,    ///< the caller's cancel flag was set
        Io,           ///< local file system
        UnsafePath,   ///< a manifest path that would land outside the target folder
        Checksum,     ///< a downloaded file whose size or sha256 does not match the manifest
        InvalidArgument,
    };

    Kind kind = Kind::Network;
    int status = 0;        ///< HTTP status, 0 if there was no response
    std::string code;      ///< machine-readable code: "terms_not_accepted", "authorization_pending", ...
    std::string message;   ///< human-readable text (English)
    std::string requestId; ///< Request-Id of the response, for support
    nlohmann::json body;   ///< the error response, for extra fields such as terms_url

    static Error Make(Kind kind, std::string message, std::string code = {})
    {
        Error e;
        e.kind = kind;
        e.message = std::move(message);
        e.code = std::move(code);
        return e;
    }

    bool Is(const char* c) const { return code == c; }
    /// One line for logs and status bars.
    std::string ToString() const;
};

const char* ToString(Error::Kind kind);

template <class T>
class [[nodiscard]] Result
{
public:
    Result(T value) : m_v(std::in_place_index<0>, std::move(value)) {}
    Result(Error error) : m_v(std::in_place_index<1>, std::move(error)) {}

    bool ok() const { return m_v.index() == 0; }
    explicit operator bool() const { return ok(); }

    T& value() & { return std::get<0>(m_v); }
    const T& value() const& { return std::get<0>(m_v); }
    T&& value() && { return std::get<0>(std::move(m_v)); }
    T* operator->() { return &value(); }
    const T* operator->() const { return &value(); }
    T& operator*() & { return value(); }
    const T& operator*() const& { return value(); }

    const Error& error() const { return std::get<1>(m_v); }
    Error& error() { return std::get<1>(m_v); }

private:
    std::variant<T, Error> m_v;
};

template <>
class [[nodiscard]] Result<void>
{
public:
    Result() = default;
    Result(Error error) : m_error(std::move(error)), m_ok(false) {}

    bool ok() const { return m_ok; }
    explicit operator bool() const { return m_ok; }
    const Error& error() const { return m_error; }
    Error& error() { return m_error; }

private:
    Error m_error;
    bool m_ok = true;
};

} // namespace samplecloud
