#pragma once
// A minimal test runner: TEST("name") { CHECK(x); REQUIRE(y); }

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace sctest
{

struct Case
{
    const char* name;
    std::function<void()> fn;
};

inline std::vector<Case>& Cases()
{
    static std::vector<Case> c;
    return c;
}

struct Register
{
    Register(const char* name, std::function<void()> fn) { Cases().push_back({name, std::move(fn)}); }
};

inline int& Failures()
{
    static int f = 0;
    return f;
}

struct RequireFailed
{
};

inline void Fail(const char* file, int line, const std::string& what)
{
    std::printf("  %s:%d: FAILED: %s\n", file, line, what.c_str());
    ++Failures();
}

} // namespace sctest

#define SCT_CAT2(a, b) a##b
#define SCT_CAT(a, b) SCT_CAT2(a, b)
#define TEST(name)                                                                                 \
    static void SCT_CAT(sct_fn_, __LINE__)();                                                      \
    static sctest::Register SCT_CAT(sct_reg_, __LINE__)(name, SCT_CAT(sct_fn_, __LINE__));         \
    static void SCT_CAT(sct_fn_, __LINE__)()

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(cond)) sctest::Fail(__FILE__, __LINE__, #cond);                                      \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do                                                                                             \
    {                                                                                              \
        if (!((a) == (b))) sctest::Fail(__FILE__, __LINE__, std::string(#a " == " #b));            \
    } while (0)

#define REQUIRE(cond)                                                                              \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            sctest::Fail(__FILE__, __LINE__, #cond);                                               \
            throw sctest::RequireFailed{};                                                         \
        }                                                                                          \
    } while (0)
