#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace proof_cost
{
inline std::uint64_t flipRows(std::uint64_t x)
{
    return (x << 48) | ((x & 0xffff0000ull) << 16) | ((x >> 16) & 0xffff0000ull) | (x >> 48);
}
inline std::uint64_t transpose(std::uint64_t x)
{
    const auto a = x & 0xf0f00f0ff0f00f0full;
    const auto b = x & 0x0000f0f00000f0f0ull;
    const auto c = x & 0x0f0f00000f0f0000ull;
    x = a | (b << 12) | (c >> 12);
    return (x & 0xff00ff0000ff00ffull) | ((x & 0x00ff00ff00000000ull) >> 24) |
           ((x & 0x00000000ff00ff00ull) << 24);
}
inline std::array<std::uint64_t, 8> symmetries(std::uint64_t raw)
{
    std::array<std::uint64_t, 8> result{};
    for (unsigned i = 0; i < 8; ++i)
    {
        result[i] = raw;
        raw = (i % 2 == 0) ? flipRows(raw) : transpose(raw);
    }
    return result;
}
inline std::uint64_t canonical(std::uint64_t raw)
{
    const auto all = symmetries(raw);
    return *std::min_element(all.begin(), all.end());
}
inline std::uint64_t mix(std::uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

} // namespace proof_cost
