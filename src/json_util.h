#pragma once
// Lenient JSON field access (internal): a missing or mistyped field gives the default.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace samplecloud::detail
{

inline const nlohmann::json* Field(const nlohmann::json& j, const char* key)
{
    if (!j.is_object()) return nullptr;
    auto it = j.find(key);
    return it == j.end() || it->is_null() ? nullptr : &*it;
}

inline std::string Str(const nlohmann::json& j, const char* key, const std::string& def = {})
{
    const auto* f = Field(j, key);
    return f && f->is_string() ? f->get<std::string>() : def;
}

inline int64_t Int(const nlohmann::json& j, const char* key, int64_t def = 0)
{
    const auto* f = Field(j, key);
    if (!f) return def;
    if (f->is_number_integer()) return f->get<int64_t>();
    if (f->is_number_float()) return int64_t(f->get<double>());
    return def;
}

inline double Num(const nlohmann::json& j, const char* key, double def = 0)
{
    const auto* f = Field(j, key);
    return f && f->is_number() ? f->get<double>() : def;
}

inline bool Bool(const nlohmann::json& j, const char* key, bool def = false)
{
    const auto* f = Field(j, key);
    return f && f->is_boolean() ? f->get<bool>() : def;
}

inline const nlohmann::json& Obj(const nlohmann::json& j, const char* key)
{
    static const nlohmann::json empty = nlohmann::json::object();
    const auto* f = Field(j, key);
    return f && f->is_object() ? *f : empty;
}

/// Array of strings, or of objects with a "slug"/"name"/"title" (taxonomy terms).
inline std::vector<std::string> Strings(const nlohmann::json& j, const char* key)
{
    std::vector<std::string> out;
    const auto* f = Field(j, key);
    if (!f || !f->is_array()) return out;
    for (const auto& v : *f)
    {
        if (v.is_string())
            out.push_back(v.get<std::string>());
        else if (v.is_object())
        {
            for (const char* k : {"slug", "name", "title", "id"})
            {
                const std::string s = Str(v, k);
                if (!s.empty())
                {
                    out.push_back(s);
                    break;
                }
            }
        }
    }
    return out;
}

} // namespace samplecloud::detail
