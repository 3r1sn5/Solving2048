#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

namespace proof_cost::training
{
// IDs are preserved for compatibility with existing PCLN0001 checkpoints.
inline unsigned parseGoal(const std::string &text)
{
    for (const auto &item : {std::pair<const char *, unsigned>{"1024+256", 1001024256u},
                             {"1024+512", 1001024512u},
                             {"1024+1024", 1001025024u},
                             {"1024+512+256", 1001792256u},
                             {"1024+512+512", 1002048512u}})
        if (text == item.first || text == std::to_string(item.second))
            return item.second;
    for (unsigned goal : {32u, 64u, 128u, 256u, 512u, 1024u, 2048u})
        if (text == std::to_string(goal))
            return goal;
    throw std::invalid_argument("unsupported training goal: " + text);
}
inline std::string goalName(unsigned goal)
{
    switch (goal)
    {
    case 1001024256u:
        return "1024+256";
    case 1001024512u:
        return "1024+512";
    case 1001025024u:
        return "1024+1024";
    case 1001792256u:
        return "1024+512+256";
    case 1002048512u:
        return "1024+512+512";
    default:
        return std::to_string(goal);
    }
}
inline bool won(std::uint64_t board, unsigned goal)
{
    if (goal <= 2048)
    {
        for (unsigned i = 0; i < 16; ++i)
        {
            const auto rank = (board >> (4 * i)) & 15;
            if (rank && (1u << rank) >= goal)
                return true;
        }
        return false;
    }
    std::array<unsigned, 3> tiles{};
    for (unsigned i = 0; i < 16; ++i)
    {
        const auto rank = (board >> (4 * i)) & 15;
        const auto value = rank ? 1u << rank : 0;
        if (value >= tiles[0])
        {
            tiles[2] = tiles[1];
            tiles[1] = tiles[0];
            tiles[0] = value;
        }
        else if (value >= tiles[1])
        {
            tiles[2] = tiles[1];
            tiles[1] = value;
        }
        else if (value > tiles[2])
            tiles[2] = value;
    }
    switch (goal)
    {
    case 1001024256u:
        return tiles[0] >= 2048 || (tiles[0] >= 1024 && tiles[1] >= 256);
    case 1001024512u:
        return tiles[0] >= 2048 || (tiles[0] >= 1024 && tiles[1] >= 512);
    case 1001025024u:
        return tiles[0] >= 2048 || tiles[1] >= 1024;
    case 1001792256u:
    case 1002048512u:
        return tiles[0] >= 2048 || tiles[1] >= 1024 ||
               (tiles[0] >= 1024 && tiles[1] >= 512 &&
                tiles[2] >= (goal == 1001792256u ? 256u : 512u));
    default:
        return tiles[0] >= goal;
    }
}
} // namespace proof_cost::training
