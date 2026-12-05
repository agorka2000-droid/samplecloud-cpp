#include "test.h"

#include <cstring>
#include <exception>

int main(int argc, char** argv)
{
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0;
    for (const auto& c : sctest::Cases())
    {
        if (filter && !std::strstr(c.name, filter)) continue;
        ++run;
        const int before = sctest::Failures();
        try
        {
            c.fn();
        }
        catch (const sctest::RequireFailed&)
        {
        }
        catch (const std::exception& e)
        {
            sctest::Fail(c.name, 0, std::string("exception: ") + e.what());
        }
        std::printf("%s %s\n", sctest::Failures() == before ? "ok  " : "FAIL", c.name);
    }
    std::printf("%d tests, %d failures\n", run, sctest::Failures());
    return sctest::Failures() ? 1 : 0;
}
