#include "proof_cost/play_td.h"
#include <cmath>
#include <iostream>
#include <set>

namespace td = proof_cost::play_td;
void check(bool yes, const char *message)
{
    if (!yes)
        throw std::runtime_error(message);
}
void near(double a, double b, const char *message)
{
    check(std::abs(a - b) < 1e-10, message);
}
int main()
try
{
    const auto moves = td::legal(0x11);
    check(moves.size == 3, "two-tile legal slide count");
    for (unsigned i = 0; i < moves.size; ++i)
        check(moves.values[i].opcode != 0, "illegal up slide accepted");
    std::mt19937_64 random(31);
    unsigned count[16][2]{};
    const std::uint64_t raw = 0x1234;
    for (unsigned i = 0; i < 24000; ++i)
    {
        const auto x = td::spawn(raw, random, true);
        check(x.empty_count == 12, "branch empty count");
        near(x.log_inverse_probability, std::log(24.0), "uniform branch multiplier");
        for (unsigned p = 4; p < 16; ++p)
            if ((x.raw >> (p * 4)) & 15)
            {
                ++count[p][x.exponent - 1];
                break;
            }
    }
    for (unsigned p = 4; p < 16; ++p)
        for (unsigned t = 0; t < 2; ++t)
            check(count[p][t] > 800 && count[p][t] < 1200, "uniform spawn frequencies");
    std::uint64_t blocked = 0;
    for (unsigned r = 0; r < 4; ++r)
        for (unsigned c = 0; c < 4; ++c)
            blocked |= std::uint64_t(1 + (r + c) % 2) << (4 * (4 * r + c));
    check(td::legal(blocked).size == 0, "terminal no-move fixture");
    std::cout << "PASS: game physics, terminal no-move board and uniform spawn probabilities\n";
}
catch (const std::exception &e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
