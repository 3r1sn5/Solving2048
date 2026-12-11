#pragma once
#include "proof_cost/goals.h"
#include "proof_cost/play_td.h"
#include "proof_cost/log_delta_update.h"
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace proof_cost::training
{
using Count = std::uint64_t;
using Values = std::map<std::string, std::string>;
enum class Policy
{
    Pure,
    QBand
};
enum class Exploration
{
    Candidates,
    All
};
struct Config
{
    unsigned goal = 32;
    Policy policy = Policy::Pure;
    Exploration exploration = Exploration::Candidates;
    double q_band = .1, alpha = .01, failure_power = 60, initial_log_cost = std::log(1000.);
    double epsilon_start = .1, epsilon_end = .01;
    Count epsilon_decay_games = 750000, seed = 0x6f726f6c655f7472ull + 20261112;
    Count seed_offset = 0, games = 3000000, checkpoint_interval = 1000000, log_interval = 1000;
    Count validation_games = 500, test_games = 10000;
    std::vector<Count> checkpoints;
    bool uniform = true, fixed_opening = false;
    std::string q_model, source_checkpoint;
    unsigned source_goal = 0;
};
struct Counters
{
    Count games = 0, wins = 0, updates = 0;
};
struct RunResult
{
    Counters counters;
    bool interrupted = false;
};
struct Stats
{
    bool win = false;
    Count actions = 0, updates = 0, decisions = 0, explorations = 0, candidates = 0,
          q_evaluations = 0;
    Count path_hash = 0;
    double max_abs_prediction = 0, max_target = 0, max_delta = 0;
};
using BaseEvaluator = std::function<double(std::uint64_t)>;
inline const char *architecture()
{
    return Network::pattern_count == 8 ? "8x6" : "4x6";
}
void validate(const Config &config);
Values configValues(const Config &config);
Config parseConfig(const Values &values);
Values readValues(const std::string &path);
void writeValues(const std::string &path, const Values &values);
std::string fileHash(const std::string &path);
struct State
{
    Config config;
    Counters counters;
    std::string checkpoint, checkpoint_hash, q_model_hash;
};
State loadState(const std::string &path);
void writeState(const std::string &path, const State &state);
double sampledTarget(double log_branch, double continuation, bool failed, double log_failure);

// Kept here to test candidate selection with small, explicit Q/cost fixtures.
template <class Predict, class Base>
unsigned chooseAction(const play_td::Moves &moves, Predict predict, Base base, std::mt19937_64 &rng,
                      double epsilon, const Config &config, Stats &stats)
{
    if (!moves.size || !std::isfinite(epsilon) || epsilon < 0 || epsilon > 1)
        throw std::invalid_argument("invalid action choice");
    ++stats.decisions;
    // Legacy exploration draws before evaluating Q. The maintained Q-assisted
    // default instead filters candidates before both exploration and exploitation.
    if ((config.policy == Policy::Pure || config.exploration == Exploration::All) && epsilon > 0 &&
        std::uniform_real_distribution<double>(0, 1)(rng) < epsilon)
    {
        ++stats.explorations;
        stats.candidates += moves.size;
        return std::uniform_int_distribution<unsigned>(0, moves.size - 1)(rng);
    }
    std::array<unsigned, 4> order{0, 1, 2, 3};
    std::array<double, 4> q{};
    unsigned count = moves.size;
    if (config.policy == Policy::QBand)
    {
        for (unsigned i = 0; i < count; ++i)
        {
            q[i] = moves.values[i].reward + base(moves.values[i].after);
            ++stats.q_evaluations;
            if (!std::isfinite(q[i]))
                throw std::runtime_error("nonfinite Q value");
        }
        std::sort(order.begin(), order.begin() + count,
                  [&](auto i, auto j) {
                      return q[i] != q[j] ? q[i] > q[j]
                                          : moves.values[i].opcode < moves.values[j].opcode;
                  });
        const double scale = std::max(1., std::abs(q[order[0]]));
        count = 1;
        while (count < moves.size && (q[order[0]] - q[order[count]]) / scale <= config.q_band)
            ++count;
    }
    else
    {
        std::sort(order.begin(), order.begin() + count,
                  [&](auto i, auto j) { return moves.values[i].opcode < moves.values[j].opcode; });
    }
    stats.candidates += count;
    if (config.policy == Policy::QBand && config.exploration == Exploration::Candidates &&
        epsilon > 0 && std::uniform_real_distribution<double>(0, 1)(rng) < epsilon)
    {
        ++stats.explorations;
        return order[std::uniform_int_distribution<unsigned>(0, count - 1)(rng)];
    }
    if (count == 1)
        return order[0];
    auto cost = [&](unsigned i)
    {
        if (won(moves.values[i].after, config.goal))
            return 0.;
        const double raw = predict(moves.values[i].after);
        if (!std::isfinite(raw) || std::abs(raw) > 1e6)
            throw std::runtime_error("prediction diagnostic stop; no clipping");
        stats.max_abs_prediction = std::max(stats.max_abs_prediction, std::abs(raw));
        return std::max(0., raw);
    };
    unsigned best = order[0];
    double value = cost(best);
    for (unsigned k = 1; k < count; ++k)
    {
        const unsigned i = order[k];
        const double candidate = cost(i);
        const bool terminal_tie = config.policy == Policy::Pure && candidate == value &&
                                  won(moves.values[i].after, config.goal) &&
                                  !won(moves.values[best].after, config.goal);
        if (candidate < value || terminal_tie)
        {
            best = i;
            value = candidate;
        }
    }
    return best;
}
Stats episode(Network &network, const Config &config, Count seed, double epsilon, bool learn,
              const BaseEvaluator &base = {});
// Runs only the requested stage. The caller supplies source weights/counters;
// periodic state sidecars make subsequent resumes independent of old scripts.
RunResult run(Network &network, const Config &config, Counters counters, const std::string &output,
              const BaseEvaluator &base = {}, const std::function<bool()> &stop = {});
} // namespace proof_cost::training
