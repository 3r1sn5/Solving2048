#include "proof_cost/training.h"
#include "2048_api.h"
#include <csignal>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <set>

namespace tr = proof_cost::training;
namespace fs = std::filesystem;
namespace
{
volatile std::sig_atomic_t stop_requested = 0;
void onSignal(int)
{
    stop_requested = 1;
}
tr::Count count(const std::string &text)
{
    if (text.empty() || text.front() == '-')
        throw std::invalid_argument("invalid counter: " + text);
    std::size_t used = 0;
    const auto n = std::stoull(text, &used);
    if (used != text.size())
        throw std::invalid_argument("invalid counter: " + text);
    return n;
}
void help()
{
    std::cout << "PCN Sampled TD trainer (" << tr::architecture() << ")\n"
              << "Usage: pcn-train train|resume|curriculum --output DIR [options]\n"
              << "  --config FILE              key=value settings; command-line values override\n"
              << "  --goal TILE_OR_COMPOSITE    e.g. 32, 2048, 1024+512+256\n"
              << "  --policy pure|qband        Q-assisted default: 10% candidate-only exploration\n"
              << "  --q-model FILE --q-band FRACTION --exploration-scope candidates|all\n"
              << "  --games N                  total games in this stage (not additional games)\n"
              << "  --alpha RATE --failure-power K    failure cost is 10^K, computed in log space\n"
              << "  --epsilon-start P --epsilon-end P --epsilon-decay-games N\n"
              << "  --seed N --seed-offset N --checkpoint-interval N --checkpoints N,N,...\n"
              << "  --log-interval N --validation-games N --test-games N\n"
              << "  --environment uniform|natural90_10 --opening random|fixed\n"
              << "  --state FILE               resume from a checkpoint .state sidecar\n"
              << "  --input FILE --source-goal GOAL   import an existing PCLN0001 checkpoint\n"
              << "  --completed-games N --wins N --updates N   legacy resume counters only\n"
              << "  --print-config             validate and print settings without training\n"
              << "Resume preserves learning settings. Curriculum resets stage counters and\n"
              << "continues the parent seed/epsilon index. Neither workflow changes .pcn format.\n";
}
} // namespace
int main(int argc, char **argv)
try
{
    if (argc == 1 || (argc == 2 && std::string(argv[1]) == "--help"))
    {
        help();
        return 0;
    }
    const std::string mode = argv[1];
    if (mode != "train" && mode != "resume" && mode != "curriculum")
        throw std::invalid_argument("unknown command");
    tr::Values supplied;
    bool print = false;
    for (int i = 2; i < argc; ++i)
    {
        std::string key = argv[i];
        if (key == "--help")
        {
            help();
            return 0;
        }
        if (key == "--print-config")
        {
            print = true;
            continue;
        }
        if (key.rfind("--", 0) != 0 || ++i >= argc)
            throw std::invalid_argument("expected --option VALUE");
        key.erase(0, 2);
        std::replace(key.begin(), key.end(), '-', '_');
        if (!supplied.emplace(key, argv[i]).second)
            throw std::invalid_argument("duplicate option: " + key);
    }
    tr::Values options;
    if (supplied.count("config"))
    {
        options = tr::readValues(supplied.at("config"));
        supplied.erase("config");
        if (options.count("config"))
            throw std::invalid_argument("nested config files are not supported");
    }
    for (const auto &item : supplied)
        options[item.first] = item.second;
    auto take = [&](const char *key)
    {
        const auto found = options.find(key);
        if (found == options.end())
            return std::string{};
        auto result = found->second;
        options.erase(found);
        return result;
    };
    const auto output = take("output"), state_file = take("state"), legacy_input = take("input");
    const auto completed = take("completed_games"), wins = take("wins"), updates = take("updates");
    if (!state_file.empty() && !legacy_input.empty())
        throw std::invalid_argument("choose --state or --input");
    if (!print && output.empty())
        throw std::invalid_argument("--output is required");
    if (!output.empty() && fs::exists(output))
        throw std::invalid_argument("output directory already exists");
    if (mode == "train" && (!state_file.empty() || !legacy_input.empty()))
        throw std::invalid_argument("use resume or curriculum to load existing weights");
    if (mode != "train" && state_file.empty() && legacy_input.empty())
        throw std::invalid_argument("resume/curriculum requires --state or --input");
    if (mode != "resume" && (!completed.empty() || !wins.empty() || !updates.empty()))
        throw std::invalid_argument("legacy counters are only valid for resume");
    if (!state_file.empty() && (!completed.empty() || !wins.empty() || !updates.empty()))
        throw std::invalid_argument("state already contains resume counters");

    tr::Config config;
    tr::Counters counters;
    std::string input;
    unsigned input_goal = 0;
    std::optional<tr::Config> resume_reference;
    if (!state_file.empty())
    {
        const auto state = tr::loadState(state_file);
        auto settings = tr::configValues(state.config);
        input = state.checkpoint;
        input_goal = state.config.goal;
        if (mode == "resume")
        {
            resume_reference = state.config;
            counters = state.counters;
        }
        else
        {
            if (!options.count("goal"))
                throw std::invalid_argument("curriculum requires an explicit --goal");
            if (options.count("seed_offset"))
                throw std::invalid_argument(
                    "state-based curriculum derives seed_offset automatically");
            settings["seed_offset"] =
                std::to_string(state.config.seed_offset + state.counters.games);
            settings["checkpoints"] = "";
            settings["source_goal"] = std::to_string(input_goal);
            settings["source_checkpoint"] = input;
        }
        for (const auto &item : options)
            settings[item.first] = item.second;
        config = tr::parseConfig(settings);
    }
    else
    {
        if (!legacy_input.empty())
        {
            if (!options.count("source_goal") || !options.count("seed_offset"))
                throw std::invalid_argument(
                    "legacy checkpoints require --source-goal and --seed-offset");
            if (mode == "curriculum" && !options.count("goal"))
                throw std::invalid_argument("curriculum requires an explicit --goal");
            input = fs::absolute(legacy_input).string();
            input_goal = tr::parseGoal(options.at("source_goal"));
            options["source_checkpoint"] = input;
            if (mode == "resume")
            {
                if (completed.empty() || wins.empty() || updates.empty())
                    throw std::invalid_argument(
                        "legacy resume requires completed-games, wins and updates");
                counters = {count(completed), count(wins), count(updates)};
            }
        }
        config = tr::parseConfig(options);
    }
    if (!config.q_model.empty())
        config.q_model = fs::absolute(config.q_model).lexically_normal().string();
    if (resume_reference)
    {
        const std::set<std::string> allowed = {"games",        "checkpoint_interval", "checkpoints",
                                               "log_interval", "validation_games",    "test_games"};
        const auto previous = tr::configValues(*resume_reference);
        for (const auto &[key, value] : tr::configValues(config))
            if (!allowed.count(key) && previous.at(key) != value)
                throw std::invalid_argument("resume cannot change learning setting: " + key +
                                            "; use curriculum");
    }
    if (mode == "train" && (config.source_goal || !config.source_checkpoint.empty()))
        throw std::invalid_argument("blank training cannot declare a source checkpoint");
    if (mode == "curriculum")
    {
        config.source_goal = input_goal;
        config.source_checkpoint = input;
    }
    if (mode == "resume" && config.goal != input_goal)
        throw std::invalid_argument("resume must keep the checkpoint goal");
    if (counters.wins > counters.games || counters.games > config.games)
        throw std::invalid_argument("inconsistent counters");
    if (config.policy == tr::Policy::QBand)
    {
        if (config.q_model.empty())
            throw std::invalid_argument("Q-assisted training requires --q-model");
        config.q_model = fs::absolute(config.q_model).lexically_normal().string();
        if (!fs::is_regular_file(config.q_model))
            throw std::invalid_argument("Q model file does not exist");
    }
    if (print)
    {
        for (const auto &[key, value] : tr::configValues(config))
            std::cout << key << '=' << value << '\n';
        std::cout << "completed_games=" << counters.games << '\n';
        return 0;
    }
    tr::BaseEvaluator base;
    if (config.policy == tr::Policy::QBand)
    {
        moporgic::solver_api::initializeNetwork(proof_cost::Network::base_network, config.q_model);
        base = [](auto b) { return moporgic::solver_api::evaluateAfterstate(b); };
    }
    auto network = input.empty() ? proof_cost::Network(config.initial_log_cost)
                                 : proof_cost::Network::load(input, input_goal);
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    const auto result =
        tr::run(network, config, counters, output, base, [] { return stop_requested != 0; });
    return result.interrupted ? 2 : 0;
}
catch (const std::exception &error)
{
    std::cerr << "pcn-train: " << error.what() << '\n';
    return 1;
}
