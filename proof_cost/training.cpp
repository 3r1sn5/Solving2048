#include "proof_cost/training.h"
#include "proof_cost/log_math.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>

namespace proof_cost::training
{
namespace fs = std::filesystem;
namespace
{
unsigned mass(Count board)
{
    unsigned sum = 0;
    for (unsigned i = 0; i < 16; ++i)
    {
        const auto rank = (board >> (4 * i)) & 15;
        if (rank)
            sum += 1u << rank;
    }
    return sum;
}
void observe(double value, Stats &stats)
{
    if (!std::isfinite(value) || std::abs(value) > 1e6)
        throw std::runtime_error("numeric diagnostic stop; no clipping or failed-game label");
    stats.max_abs_prediction = std::max(stats.max_abs_prediction, std::abs(value));
}
bool evaluate(Network &net, const Config &config, const BaseEvaluator &base, const fs::path &output,
              Count checkpoint, bool test, const std::function<bool()> &stop)
{
    const auto stopping = [&] { return stop && stop(); };
    if (stopping())
        return false;
    const Count count = test ? config.test_games : config.validation_games;
    if (!count)
        return true;
    const Count domain = test ? 0x737461625f746573ull + 20261117 : 0x737461625f76616cull + 20261117;
    std::cout << "evaluating=" << (test ? "test" : "validation") << " checkpoint=" << checkpoint
              << std::endl;
    std::ofstream csv(output / "evaluation.csv", std::ios::app);
    csv << std::setprecision(17);
    bool complete = true;
    for (bool uniform : {true, false})
    {
        Config eval = config;
        eval.uniform = uniform;
        Count wins = 0, actions = 0, completed = 0;
        for (Count g = 0; g < count; ++g)
        {
            if (stopping())
            {
                complete = false;
                break;
            }
            eval.fixed_opening = g % 2 == 0;
            const auto e = episode(net, eval, proof_cost::mix(domain + g), 0, false, base);
            wins += e.win;
            actions += e.actions;
            ++completed;
        }
        if (completed)
        {
            csv << checkpoint << ',' << (test ? "test" : "validation") << ','
                << (uniform ? "uniform" : "natural90_10") << ',' << completed << ',' << wins << ','
                << double(wins) / completed << ',' << double(actions) / completed << ','
                << (complete ? "COMPLETE" : "INTERRUPTED") << '\n';
        }
        if (!complete)
            break;
    }
    csv.close();
    if (!csv)
        throw std::runtime_error("evaluation output failed");
    return complete && !stopping();
}
} // namespace
double sampledTarget(double log_branch, double continuation, bool failed, double log_failure)
{
    if (!std::isfinite(log_branch) || log_branch < 0 || !std::isfinite(continuation) ||
        !std::isfinite(log_failure))
        throw std::invalid_argument("nonfinite sampled target input");
    return logAdd(0, log_branch + (failed ? log_failure : logAdd(0, continuation)));
}
Stats episode(Network &net, const Config &c, Count seed, double epsilon, bool learn,
              const BaseEvaluator &base)
{
    std::mt19937_64 rng(seed);
    auto board = play_td::opening(rng, c.uniform, c.fixed_opening);
    struct Step
    {
        Count after;
        double log_branch;
        bool terminal;
    };
    std::vector<Step> trajectory;
    Stats result;
    // There is no step cutoff. Every nonterminal slide is followed by a spawn.
    while (true)
    {
        const auto moves = play_td::legal(board);
        const auto selected = chooseAction(
            moves, [&](Count b) { return net.predict(b); },
            [&](Count b)
            {
                if (!base)
                    throw std::logic_error("Q evaluator not initialized");
                return base(b);
            },
            rng, epsilon, c, result);
        const auto after = moves.values[selected].after;
        if (mass(after) != mass(board))
            throw std::logic_error("slide mass invariant failed");
        ++result.actions;
        result.path_hash = proof_cost::mix(result.path_hash ^ after ^ selected);
        const bool terminal = won(after, c.goal);
        if (learn)
            trajectory.push_back({after, 0, terminal});
        if (terminal)
        {
            result.win = true;
            break;
        }
        const auto spawned = play_td::spawn(after, rng, c.uniform);
        if (mass(spawned.raw) != mass(after) + (1u << spawned.exponent))
            throw std::logic_error("spawn mass invariant failed");
        if (learn)
            trajectory.back().log_branch = spawned.log_inverse_probability;
        board = spawned.raw;
        if (!play_td::legal(board).size)
            break;
    }
    std::vector<std::pair<Count, double>> targets;
    // All targets use the episode's frozen weights, including exploratory actions.
    for (std::size_t i = 0; i < trajectory.size(); ++i)
    {
        const auto &step = trajectory[i];
        if (step.terminal)
            continue;
        const bool failed = i + 1 == trajectory.size();
        const double next =
            failed || trajectory[i + 1].terminal ? 0 : net.predict(trajectory[i + 1].after);
        if (!failed && !trajectory[i + 1].terminal)
            observe(next, result);
        const double target =
            sampledTarget(step.log_branch, next, failed, c.failure_power * std::log(10.));
        targets.emplace_back(step.after, target);
        result.max_target = std::max(result.max_target, target);
    }
    for (auto it = targets.rbegin(); it != targets.rend(); ++it)
    {
        const auto features = Network::features(it->first);
        const double old = net.predict(features);
        observe(old, result);
        const double now = log_delta::apply(net, features, it->second, c.alpha);
        observe(now, result);
        result.max_delta = std::max(result.max_delta, std::abs(now - old));
        ++result.updates;
    }
    return result;
}
RunResult run(Network &net, const Config &c, Counters counters, const std::string &directory,
              const BaseEvaluator &base, const std::function<bool()> &stop)
{
    validate(c);
    if (counters.games > c.games || counters.wins > counters.games)
        throw std::invalid_argument("stage total must not be below completed games");
    if (c.policy == Policy::QBand && !base)
        throw std::invalid_argument("Q-assisted training requires an evaluator");
    const fs::path output = fs::absolute(directory);
    if (fs::exists(output))
        throw std::runtime_error("refusing to overwrite output directory");
    const auto q_hash = c.policy == Policy::QBand ? fileHash(c.q_model) : std::string{};
    fs::create_directories(output);
    writeValues((output / "settings.cfg").string(), configValues(c));
    std::ofstream csv(output / "training.csv");
    csv << std::setprecision(17)
        << "games,wins,updates,block_games,block_win_rate,mean_actions,decisions,explorations,"
           "candidates,q_evaluations,max_abs_log_prediction,max_log_target,max_abs_log_delta\n";
    {
        std::ofstream e(output / "evaluation.csv");
        e << "checkpoint_games,split,environment,games,wins,win_rate,mean_actions,status\n";
    }
    auto checkpoint = [&]
    {
        const auto name = "checkpoint-" + std::to_string(counters.games) + ".pcn";
        const auto pending = output / (name + ".pending");
        net.save(pending.string(), c.goal);
        const auto hash = fileHash(pending.string());
        fs::rename(pending, output / name);
        State state{c, counters, name, hash, q_hash};
        writeState((output / (name + ".state")).string(), state);
        writeState((output / "latest.state").string(), state);
    };
    checkpoint();
    bool stopped = !evaluate(net, c, base, output, counters.games, false, stop);
    Count block_games = 0, block_wins = 0, block_actions = 0, decisions = 0, explorations = 0,
          candidates = 0, q_evaluations = 0;
    double high = 0, target_high = 0, delta_high = 0;
    for (Count g = counters.games + 1; !stopped && g <= c.games; ++g)
    {
        if (stop && stop())
        {
            stopped = true;
            break;
        }
        const auto index = c.seed_offset + g;
        // Preserve the historical literal 0.09 for the default schedule.
        const double decay =
            c.epsilon_start == .1 && c.epsilon_end == .01 ? .09 : c.epsilon_start - c.epsilon_end;
        const double eps =
            c.epsilon_start - decay * std::min(1., double(index) / c.epsilon_decay_games);
        const auto e = episode(net, c, proof_cost::mix(c.seed + index), eps, true, base);
        counters.games = g;
        counters.wins += e.win;
        counters.updates += e.updates;
        ++block_games;
        block_wins += e.win;
        block_actions += e.actions;
        decisions += e.decisions;
        explorations += e.explorations;
        candidates += e.candidates;
        q_evaluations += e.q_evaluations;
        high = std::max(high, e.max_abs_prediction);
        target_high = std::max(target_high, e.max_target);
        delta_high = std::max(delta_high, e.max_delta);
        if (g % c.log_interval == 0 || g == c.games)
        {
            csv << g << ',' << counters.wins << ',' << counters.updates << ',' << block_games << ','
                << double(block_wins) / block_games << ',' << double(block_actions) / block_games
                << ',' << decisions << ',' << explorations << ',' << candidates << ','
                << q_evaluations << ',' << high << ',' << target_high << ',' << delta_high << '\n';
            csv.flush();
            std::cout << "games=" << g << " wins=" << counters.wins
                      << " max_log_prediction=" << high << std::endl;
            block_games = block_wins = block_actions = 0;
            decisions = explorations = candidates = q_evaluations = 0;
            high = target_high = delta_high = 0;
        }
        if (g == c.games || (c.checkpoint_interval && g % c.checkpoint_interval == 0) ||
            std::find(c.checkpoints.begin(), c.checkpoints.end(), g) != c.checkpoints.end())
        {
            checkpoint();
            if (!evaluate(net, c, base, output, g, false, stop))
            {
                stopped = true;
                break;
            }
        }
    }
    if (stopped && block_games)
    {
        csv << counters.games << ',' << counters.wins << ',' << counters.updates << ','
            << block_games << ',' << double(block_wins) / block_games << ','
            << double(block_actions) / block_games << ',' << decisions << ',' << explorations << ','
            << candidates << ',' << q_evaluations << ',' << high << ',' << target_high << ','
            << delta_high << '\n';
    }
    if (!stopped)
        stopped = !evaluate(net, c, base, output, counters.games, true, stop);
    if (stopped)
        checkpoint();
    else
        fs::copy_file(output / "latest.state", output / "final.state");
    csv.close();
    if (!csv)
        throw std::runtime_error("training log write failed");
    Values summary = configValues(c);
    summary.insert({{"status", stopped ? "INTERRUPTED" : "COMPLETE"},
                    {"completed_games", std::to_string(counters.games)},
                    {"wins", std::to_string(counters.wins)},
                    {"updates", std::to_string(counters.updates)},
                    {"method", "sampled_td"},
                    {"gamma", "1"},
                    {"lambda", "0"},
                    {"step_limit", "none"},
                    {"prediction_upper_clip", "none"},
                    {"update_clip", "none"}});
    writeValues((output / "summary.cfg").string(), summary);
    return {counters, stopped};
}
} // namespace proof_cost::training
