#include "proof_cost/training.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>

namespace tr = proof_cost::training;
using proof_cost::Network;
using U = std::uint64_t;
void check(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}
template <class F> void rejected(F f)
{
    bool failed = false;
    try
    {
        f();
    }
    catch (const std::exception &)
    {
        failed = true;
    }
    check(failed, "invalid input was accepted");
}
int main()
try
{
    for (const std::string text : {"32", "1024", "2048", "1024+256", "1024+512", "1024+1024",
                                   "1024+512+256", "1024+512+512"})
        check(tr::parseGoal(tr::goalName(tr::parseGoal(text))) == tr::parseGoal(text),
              "goal ID round trip");
    for (const auto bad : {"0", "48", "1024+128", "99999999999"})
        rejected([&] { tr::parseGoal(bad); });
    const auto tile = [](unsigned rank, unsigned position) { return U(rank) << (4 * position); };
    for (unsigned a = 0; a < 16; ++a)
        for (unsigned b = 0; b < 16; ++b)
            if (a != b)
            {
                const auto pair = tile(10, a) | tile(8, b);
                for (auto view : proof_cost::symmetries(pair))
                {
                    check(tr::won(view, tr::parseGoal("1024+256")), "composite goal symmetry");
                    check(!tr::won(view, tr::parseGoal("1024+512")), "composite tile thresholds");
                }
                for (unsigned c = 0; c < 16; ++c)
                    if (c != a && c != b)
                    {
                        const auto triple = tile(10, a) | tile(9, b) | tile(8, c);
                        check(tr::won(triple, tr::parseGoal("1024+512+256")),
                              "triple goal distinct cells");
                        check(!tr::won(triple, tr::parseGoal("1024+512+512")),
                              "triple512 threshold");
                    }
            }
    for (auto goal : {"1024+256", "1024+512", "1024+1024", "1024+512+256", "1024+512+512"})
    {
        check(tr::won(11, tr::parseGoal(goal)), "direct 2048 satisfies advanced goal");
        check(!tr::won(0x9999, tr::parseGoal(goal)), "total mass must not replace tile conditions");
    }
    check(std::abs(tr::sampledTarget(std::log(6.), std::log(10.), false, 1400 * std::log(10.)) -
                   std::log(67.)) < 1e-12,
          "two-phase target");
    check(std::abs(tr::sampledTarget(std::log(6.), 0, true, 1400 * std::log(10.)) -
                   (1400 * std::log(10.) + std::log(6.))) < 1e-10,
          "large F in log space");
    rejected([] { tr::sampledTarget(-1, 0, false, 10); });
    const double child_costs[] = {1, 2, 10, 100}, probabilities[] = {.45, .05, .45, .05};
    double uniform = 0, natural = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
        uniform += .25 * std::exp(tr::sampledTarget(std::log(4.), std::log(child_costs[i]), false,
                                                    60 * std::log(10.)));
        natural += probabilities[i] *
                   std::exp(tr::sampledTarget(-std::log(probabilities[i]), std::log(child_costs[i]),
                                              false, 60 * std::log(10.)));
    }
    check(std::abs(uniform - 118) < 1e-10 && std::abs(natural - 118) < 1e-10,
          "sampled node-count expectation under both environments");
    check(tr::sampledTarget(std::log(32.), 10000, false, 60 * std::log(10.)) > 10000,
          "large log target overflow");
    rejected([] { tr::parseConfig({{"typo", "1"}}); });
    rejected([] { tr::parseConfig({{"alpha", "nan"}}); });
    rejected(
        [] {
            tr::parseConfig({{"architecture", Network::pattern_count == 8 ? "4x6" : "8x6"}});
        });
    rejected([] { tr::parseConfig({{"epsilon_end", "1.1"}}); });
    rejected([] { tr::parseConfig({{"games", "-1"}}); });
    auto config =
        tr::parseConfig({{"goal", "1024+512"}, {"failure_power", "1400"}, {"policy", "qband"}});
    check(tr::configValues(tr::parseConfig(tr::configValues(config))) == tr::configValues(config),
          "config precision round trip");

    proof_cost::play_td::Moves moves;
    moves.size = 3;
    moves.values[0] = {1, 0, 0};
    moves.values[1] = {2, 1, 0};
    moves.values[2] = {3, 2, 0};
    std::array<double, 3> q{100, 95, 80}, costs{10, 5, 1};
    auto base = [&](U b) { return q.at(b - 1); };
    auto predict = [&](U b) { return costs.at(b - 1); };
    std::mt19937_64 random(123456);
    tr::Stats stats;
    config.goal = 2048;
    config.q_band = .1;
    check(tr::chooseAction(moves, predict, base, random, 0, config, stats) == 1,
          "Q band must exclude cheap rank3");
    unsigned seen = 0;
    for (unsigned i = 0; i < 1000; ++i)
        seen |= 1u << tr::chooseAction(moves, predict, base, random, 1, config, stats);
    check(seen == 3, "candidate-only exploration leaked or missed a candidate");
    config.exploration = tr::Exploration::All;
    seen = 0;
    for (unsigned i = 0; i < 1000; ++i)
        seen |= 1u << tr::chooseAction(moves, predict, base, random, 1, config, stats);
    check(seen == 7, "legacy all-action exploration unavailable");
    config.policy = tr::Policy::Pure;
    check(tr::chooseAction(
              moves, predict, [](U) -> double { throw std::runtime_error("base queried"); }, random,
              0, config, stats) == 2,
          "pure policy queried Q or chose wrong action");

    Network net(std::log(1000.));
    tr::Config small;
    small.validation_games = small.test_games = 0;
    small.games = 6;
    const auto before = net.predict(0x11);
    const auto a = tr::episode(net, small, 7301, 0, false),
               b = tr::episode(net, small, 7301, 0, false);
    check(a.path_hash == b.path_hash && a.actions == b.actions && a.win == b.win,
          "evaluation is not deterministic");
    check(a.updates == 0 && net.predict(0x11) == before, "evaluation updated weights");
    const auto trained = tr::episode(net, small, 7301, .1, true);
    check(trained.updates > 0 && trained.max_delta > 0 && std::isfinite(trained.max_target),
          "sampled self-play made no updates");
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("pcn-state-test-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(directory);
    const auto weight = directory / "model.pcn", state_path = directory / "model.state";
    net.save(weight.string(), 32);
    tr::State state{small, {1, 0, trained.updates}, "model.pcn", tr::fileHash(weight.string()), ""};
    tr::writeState(state_path.string(), state);
    const auto restored = tr::loadState(state_path.string());
    check(restored.counters.games == 1 && restored.counters.updates == trained.updates,
          "state counters lost");
    check(restored.checkpoint == weight.string(), "relative checkpoint resolution failed");
    state.config.policy = tr::Policy::QBand;
    state.config.q_model = (directory / "q.w").string();
    {
        std::ofstream qfile(state.config.q_model);
        qfile << "original";
    }
    state.q_model_hash = tr::fileHash(state.config.q_model);
    tr::writeState(state_path.string(), state);
    tr::loadState(state_path.string());
    {
        std::ofstream qfile(state.config.q_model);
        qfile << "modified";
    }
    rejected([&] { tr::loadState(state_path.string()); });
    state.config.policy = tr::Policy::Pure;
    tr::writeState(state_path.string(), state);
    {
        std::ofstream append(weight, std::ios::binary | std::ios::app);
        append << 'x';
    }
    rejected([&] { tr::loadState(state_path.string()); });
    for (const auto &entry : std::filesystem::directory_iterator(directory))
        std::filesystem::remove(entry.path());
    std::filesystem::remove(directory);
    std::cout << "PASS: goals, candidate scope, log targets, frozen evaluation, self-play updates "
                 "and state binding ("
              << tr::architecture() << ")\n";
}
catch (const std::exception &e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
