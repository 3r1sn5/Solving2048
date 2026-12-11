#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include "2048_api.h"
#include <random>

namespace proof_cost::play_td
{
struct Move
{
    std::uint64_t after;
    unsigned opcode;
    int reward;
};
struct Moves
{
    std::array<Move, 4> values{};
    unsigned size = 0;
};
inline Moves legal(std::uint64_t raw)
{
    Moves result;
    for (unsigned op = 0; op < 4; ++op)
    {
        std::uint64_t after = 0;
        const int reward = moporgic::solver_api::slide(raw, op, after);
        if (reward >= 0)
            result.values[result.size++] = {after, op, reward};
    }
    return result;
}
inline unsigned empties(std::uint64_t raw, std::array<unsigned, 16> &positions)
{
    unsigned n = 0;
    for (unsigned i = 0; i < 16; ++i)
        if (((raw >> (4 * i)) & 15) == 0)
            positions[n++] = i;
    return n;
}
struct Spawn
{
    std::uint64_t raw;
    unsigned empty_count, exponent;
    double log_inverse_probability;
};
inline Spawn spawn(std::uint64_t raw, std::mt19937_64 &random, bool uniform)
{
    std::array<unsigned, 16> positions{};
    const unsigned n = empties(raw, positions);
    if (!n)
        throw std::logic_error("cannot spawn on full board");
    const unsigned p = positions[std::uniform_int_distribution<unsigned>(0, n - 1)(random)];
    const bool four = uniform ? bool(std::uniform_int_distribution<unsigned>(0, 1)(random))
                              : std::uniform_real_distribution<double>(0, 1)(random) < 0.1;
    const unsigned exponent = four ? 2 : 1;
    const double probability = (uniform ? 0.5 : (four ? 0.1 : 0.9)) / n;
    return {raw | (std::uint64_t(exponent) << (4 * p)), n, exponent, -std::log(probability)};
}
inline std::uint64_t opening(std::mt19937_64 &random, bool uniform, bool fixed)
{
    if (fixed)
        return 0x11;
    return spawn(spawn(0, random, uniform).raw, random, uniform).raw;
}
} // namespace proof_cost::play_td
