#pragma once
// SHA-256 (FIPS 180-4), to check downloaded files against the manifest.

#include "samplecloud/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace samplecloud
{

class Sha256
{
public:
    Sha256();
    void Update(const void* data, std::size_t size);
    std::array<uint8_t, 32> Finish();
    /// Lower-case hex of Finish().
    std::string FinishHex();

    static std::string Hex(const void* data, std::size_t size);

private:
    void Block(const uint8_t* p);

    uint32_t m_h[8];
    uint8_t m_buf[64];
    std::size_t m_bufLen = 0;
    uint64_t m_total = 0;
};

/// sha256 of a file as lower-case hex.
Result<std::string> Sha256File(const std::filesystem::path& file);

} // namespace samplecloud
