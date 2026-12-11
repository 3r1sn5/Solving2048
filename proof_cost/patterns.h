#pragma once

namespace proof_cost
{
inline constexpr unsigned patterns8x6[8][6] = {
    {0, 1, 2, 4, 5, 6},  {4, 5, 6, 7, 8, 9}, {0, 1, 2, 3, 4, 5}, {2, 3, 4, 5, 6, 9},
    {0, 1, 2, 5, 9, 10}, {3, 4, 5, 6, 7, 8}, {1, 3, 4, 5, 6, 7}, {0, 1, 4, 8, 9, 10}};
inline constexpr unsigned patterns4x6[4][6] = {
    {0, 1, 2, 3, 4, 5}, {4, 5, 6, 7, 8, 9}, {0, 1, 2, 4, 5, 6}, {4, 5, 6, 8, 9, 10}};
} // namespace proof_cost
