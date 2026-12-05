// SHA-256, safe paths, time and URL helpers.

#include "test.h"

#include "samplecloud/client.h"
#include "samplecloud/paths.h"
#include "samplecloud/sha256.h"

#include <string>

using namespace samplecloud;

TEST("sha256 test vectors")
{
    CHECK_EQ(Sha256::Hex("", 0), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK_EQ(Sha256::Hex("abc", 3), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK_EQ(Sha256::Hex(two.data(), two.size()), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // a million 'a', fed in odd-sized pieces
    Sha256 h;
    const std::string chunk(997, 'a');
    size_t left = 1000000;
    while (left)
    {
        const size_t n = std::min(left, chunk.size());
        h.Update(chunk.data(), n);
        left -= n;
    }
    CHECK_EQ(h.FinishHex(), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST("LocalRelPath keeps normal manifest paths")
{
    CHECK_EQ(*LocalRelPath("Loops/Dusty Keys 90 Am.wav"), "Loops/Dusty Keys 90 Am.wav");
    CHECK_EQ(*LocalRelPath("kick.wav"), "kick.wav");
    CHECK_EQ(*LocalRelPath("Programs/Kit/..hidden.flac"), "Programs/Kit/..hidden.flac");
    CHECK_EQ(*LocalRelPath("Орган/Сэмплы/до.wav"), "Орган/Сэмплы/до.wav");
}

TEST("LocalRelPath refuses paths that could escape the folder")
{
    for (const std::string p : {"../evil.wav", "a/../../evil.wav", "/etc/passwd", "C:/Windows/x.wav", "c:evil.wav", "a\\..\\evil.wav",
                                "a//b.wav", "./a.wav", "a/./b.wav", "", "a/b/.."})
    {
        auto r = LocalRelPath(p);
        CHECK(!r);
        if (!r) CHECK(r.error().kind == Error::Kind::UnsafePath);
    }
    CHECK(!LocalRelPath(std::string("nul\0.wav", 8)));
}

TEST("LocalRelPath makes names valid on Windows (same results as the CLI)")
{
    CHECK_EQ(*LocalRelPath("What?/A<B>:C|D*.wav"), "What_/A_B__C_D_.wav");
    CHECK_EQ(*LocalRelPath("Folder. /CON.wav"), "Folder/_CON.wav");
    CHECK_EQ(*LocalRelPath("...x/aux"), "...x/_aux");
    CHECK_EQ(SafeName("com1.txt"), "_com1.txt");
    CHECK_EQ(SafeName("COM\xC2\xB9"), "_COM\xC2\xB9");
    CHECK_EQ(SafeName("console.wav"), "console.wav");
}

TEST("SafeName shortens long names and keeps the extension")
{
    const std::string s = SafeName(std::string(300, 'x') + ".wav");
    CHECK(s.size() <= 150);
    CHECK(s.size() == 150);
    CHECK(s.substr(s.size() - 4) == ".wav");
    CHECK_EQ(SafeName("   "), "_");
    CHECK_EQ(SafeName("...", "fallback"), "fallback");
    // Cyrillic: 2 UTF-8 bytes but 1 UTF-16 unit each; the limit counts UTF-16 units like the CLI
    std::string cyr;
    for (int i = 0; i < 200; ++i) cyr += "ж";
    CHECK_EQ(SafeName(cyr).size(), size_t(300));
}

TEST("SafeName normalizes to NFC")
{
#if defined(_WIN32) || defined(__APPLE__)
    // "й" as и + combining breve -> precomposed U+0439
    CHECK_EQ(SafeName("\xD0\xB8\xCC\x86"), "\xD0\xB9");
#endif
}

TEST("SafeJoin stays inside the root")
{
    const auto root = std::filesystem::temp_directory_path() / "sc_lib";
    auto ok = SafeJoin(root, "Drums/kick.wav");
    REQUIRE(ok);
    CHECK(ok->filename() == "kick.wav");
    CHECK(SafeJoin(root, "..x/kick.wav"));
    for (const std::string rel : {"../x", "a/../../x", "", ".", "a/.."}) CHECK(!SafeJoin(root, rel));
}

TEST("ISO times")
{
    CHECK_EQ(ParseIsoTime("1970-01-01T00:00:00Z"), 0);
    CHECK_EQ(ParseIsoTime("2026-12-05T10:20:30.123Z"), 1796466030123LL);
    CHECK_EQ(ParseIsoTime("2026-12-05T13:20:30.123+03:00"), 1796466030123LL);
    CHECK_EQ(ParseIsoTime("garbage"), 0);
    CHECK_EQ(FormatIsoTime(1796466030123LL), "2026-12-05T10:20:30.123Z");
    CHECK_EQ(FormatIsoTime(0), "1970-01-01T00:00:00.000Z");
}

TEST("API base and auth base")
{
    CHECK_EQ(NormalizeApiBase("https://api.sample.cloud/v1/"), "https://api.sample.cloud");
    CHECK_EQ(NormalizeApiBase(" https://api.sample.cloud/ "), "https://api.sample.cloud");
    CHECK_EQ(AuthBaseFor("https://api.sample.cloud"), "https://sample.cloud");
    CHECK_EQ(AuthBaseFor("http://127.0.0.1:3001/v1"), "http://127.0.0.1:3001");
    CHECK_EQ(AuthBaseFor("https://api.staging.sample.cloud/x"), "https://staging.sample.cloud");
}

TEST("form encoding")
{
    CHECK_EQ(FormEncode({{"a", "1"}, {"scope", "x y+z"}, {"name", "Ж"}}), "a=1&scope=x%20y%2Bz&name=%D0%96");
}
