#include "proof_cost/log_delta_update.h"
#include <cmath>
#include <filesystem>
#include <iostream>
#include <random>
#include <set>
#include <stdexcept>

void check(bool okay, const char *message)
{
    if (!okay)
        throw std::runtime_error(message);
}
std::uint64_t slowFlip(std::uint64_t x)
{
    std::uint64_t result = 0;
    for (unsigned r = 0; r < 4; ++r)
        for (unsigned c = 0; c < 4; ++c)
            result |= ((x >> (4 * (4 * r + c))) & 15ull) << (4 * (4 * (3 - r) + c));
    return result;
}
std::uint64_t slowTranspose(std::uint64_t x)
{
    std::uint64_t result = 0;
    for (unsigned r = 0; r < 4; ++r)
        for (unsigned c = 0; c < 4; ++c)
            result |= ((x >> (4 * (4 * r + c))) & 15ull) << (4 * (4 * c + r));
    return result;
}
int main(int argc, char **argv)
try
{
    using namespace proof_cost;
    check(argc == 2, "test needs temporary checkpoint path");
    std::mt19937_64 random(7301);
    for (unsigned i = 0; i < 1000; ++i)
    {
        auto x = random();
        check(flipRows(x) == slowFlip(x), "row flip differs from coordinate oracle");
        check(transpose(x) == slowTranspose(x), "transpose differs from coordinate oracle");
        auto sorted = Network::features(x);
        std::sort(sorted.begin(), sorted.end());
        for (auto view : symmetries(x))
        {
            check(canonical(view) == canonical(x), "canonicalization not invariant");
            auto ids = Network::features(view);
            std::sort(ids.begin(), ids.end());
            check(ids == sorted, "D4 features differ");
        }
    }
    Network net(std::log(100.0));
    // Includes all-zero/symmetric boards with eightfold repeated parameters.
    for (auto raw : {0ull, 0x1111111111111111ull, 0x0012340012340001ull})
    {
        const auto f = Network::features(raw);
        const double old = net.predict(f);
        const auto expected = old + 0.1 * (std::log(10000.0) - old);
        const double actual = log_delta::apply(net, f, std::log(10000.0), 0.1);
        check(std::abs(expected - actual) < 2e-6, "multiplicity-aware output update differs");
        for (auto v : symmetries(raw))
            check(std::abs(net.predict(v) - actual) < 1e-12, "predictions lose D4 invariance");
    }
    const auto raw = 0x0123401234001234ull;
    const auto f = Network::features(raw);
    for (unsigned i = 0; i < 200; ++i)
        log_delta::apply(net, f, std::log(43.0), 0.1);
    check(std::abs(net.predict(f) - std::log(43.0)) < 3e-6, "single label fails to converge");
    net.save(argv[1], 32);
    auto restored = Network::load(argv[1], 32);
    for (unsigned i = 0; i < 1000; ++i)
    {
        auto r = random();
        check(net.predict(r) == restored.predict(r), "checkpoint prediction changed");
    }
    bool rejected = false;
    try
    {
        auto bad = Network::load(argv[1], 64);
        (void)bad;
    }
    catch (const std::runtime_error &)
    {
        rejected = true;
    }
    check(rejected, "wrong target checkpoint accepted");
    std::filesystem::resize_file(argv[1], std::filesystem::file_size(argv[1]) - 1);
    rejected = false;
    try
    {
        auto bad = Network::load(argv[1], 32);
        (void)bad;
    }
    catch (const std::runtime_error &)
    {
        rejected = true;
    }
    check(rejected, "truncated checkpoint accepted");
    std::filesystem::remove(argv[1]);
    std::cout << "Network coordinate, D4, repeated-feature log updates, convergence and checkpoint "
                 "tests passed\n";
}
catch (const std::exception &e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
