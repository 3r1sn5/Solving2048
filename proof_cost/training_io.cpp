#include "proof_cost/training.h"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>

namespace proof_cost::training
{
namespace
{
std::string trim(const std::string &text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == std::string::npos
               ? ""
               : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
Count integer(const std::string &text)
{
    if (text.empty() || text.front() == '-')
        throw std::invalid_argument("invalid unsigned integer: " + text);
    std::size_t used = 0;
    auto n = std::stoull(text, &used, 0);
    if (used != text.size())
        throw std::invalid_argument("invalid unsigned integer: " + text);
    return n;
}
double number(const std::string &text)
{
    std::size_t used = 0;
    auto n = std::stod(text, &used);
    if (used != text.size() || !std::isfinite(n))
        throw std::invalid_argument("invalid number: " + text);
    return n;
}
std::string real(double n)
{
    std::ostringstream s;
    s << std::setprecision(17) << n;
    return s.str();
}
} // namespace
void validate(const Config &c)
{
    parseGoal(goalName(c.goal));
    if (c.source_goal)
        parseGoal(goalName(c.source_goal));
    if (!c.games || c.games == std::numeric_limits<Count>::max() || !c.log_interval ||
        c.seed_offset > std::numeric_limits<Count>::max() - c.games)
        throw std::invalid_argument("invalid game count, log interval, or seed offset");
    if (!std::isfinite(c.alpha) || c.alpha <= 0 || c.alpha > 1 || !std::isfinite(c.q_band) ||
        c.q_band < 0 || !std::isfinite(c.failure_power) || c.failure_power <= 0 ||
        !std::isfinite(c.failure_power * std::log(10.)) || !std::isfinite(c.initial_log_cost))
        throw std::invalid_argument(
            "invalid learning rate, Q band, failure power, or initialization");
    if (!std::isfinite(c.epsilon_start) || !std::isfinite(c.epsilon_end) || c.epsilon_start < 0 ||
        c.epsilon_start > 1 || c.epsilon_end < 0 || c.epsilon_end > 1 || !c.epsilon_decay_games)
        throw std::invalid_argument("invalid exploration schedule");
    for (auto n : c.checkpoints)
        if (!n || n > c.games)
            throw std::invalid_argument("checkpoint outside stage");
}
Values configValues(const Config &c)
{
    std::string points;
    for (auto n : c.checkpoints)
    {
        if (!points.empty())
            points += ',';
        points += std::to_string(n);
    }
    return {{"architecture", architecture()},
            {"goal", goalName(c.goal)},
            {"policy", c.policy == Policy::Pure ? "pure" : "qband"},
            {"exploration_scope", c.exploration == Exploration::Candidates ? "candidates" : "all"},
            {"q_band", real(c.q_band)},
            {"alpha", real(c.alpha)},
            {"failure_power", real(c.failure_power)},
            {"initial_log_cost", real(c.initial_log_cost)},
            {"epsilon_start", real(c.epsilon_start)},
            {"epsilon_end", real(c.epsilon_end)},
            {"epsilon_decay_games", std::to_string(c.epsilon_decay_games)},
            {"seed", std::to_string(c.seed)},
            {"seed_offset", std::to_string(c.seed_offset)},
            {"games", std::to_string(c.games)},
            {"checkpoint_interval", std::to_string(c.checkpoint_interval)},
            {"checkpoints", points},
            {"log_interval", std::to_string(c.log_interval)},
            {"validation_games", std::to_string(c.validation_games)},
            {"test_games", std::to_string(c.test_games)},
            {"environment", c.uniform ? "uniform" : "natural90_10"},
            {"opening", c.fixed_opening ? "fixed" : "random"},
            {"q_model", c.q_model},
            {"source_checkpoint", c.source_checkpoint},
            {"source_goal", std::to_string(c.source_goal)}};
}
Config parseConfig(const Values &values)
{
    Config c;
    for (const auto &[key, value] : values)
    {
        if (key == "architecture")
        {
            if (value != architecture())
                throw std::invalid_argument("wrong executable architecture");
        }
        else if (key == "goal")
            c.goal = parseGoal(value);
        else if (key == "policy")
        {
            if (value == "pure")
                c.policy = Policy::Pure;
            else if (value == "qband")
                c.policy = Policy::QBand;
            else
                throw std::invalid_argument("policy must be pure or qband");
        }
        else if (key == "exploration_scope")
        {
            if (value == "candidates")
                c.exploration = Exploration::Candidates;
            else if (value == "all")
                c.exploration = Exploration::All;
            else
                throw std::invalid_argument("exploration_scope must be candidates or all");
        }
        else if (key == "q_band")
            c.q_band = number(value);
        else if (key == "alpha")
            c.alpha = number(value);
        else if (key == "failure_power")
            c.failure_power = number(value);
        else if (key == "initial_log_cost")
            c.initial_log_cost = number(value);
        else if (key == "epsilon_start")
            c.epsilon_start = number(value);
        else if (key == "epsilon_end")
            c.epsilon_end = number(value);
        else if (key == "epsilon_decay_games")
            c.epsilon_decay_games = integer(value);
        else if (key == "seed")
            c.seed = integer(value);
        else if (key == "seed_offset")
            c.seed_offset = integer(value);
        else if (key == "games")
            c.games = integer(value);
        else if (key == "checkpoint_interval")
            c.checkpoint_interval = integer(value);
        else if (key == "log_interval")
            c.log_interval = integer(value);
        else if (key == "validation_games")
            c.validation_games = integer(value);
        else if (key == "test_games")
            c.test_games = integer(value);
        else if (key == "q_model")
            c.q_model = value;
        else if (key == "source_checkpoint")
            c.source_checkpoint = value;
        else if (key == "source_goal")
            c.source_goal = value == "0" ? 0 : parseGoal(value);
        else if (key == "checkpoints")
        {
            std::istringstream stream(value);
            std::string point;
            while (std::getline(stream, point, ','))
                c.checkpoints.push_back(integer(trim(point)));
        }
        else if (key == "environment")
        {
            if (value != "uniform" && value != "natural90_10")
                throw std::invalid_argument("invalid environment");
            c.uniform = value == "uniform";
        }
        else if (key == "opening")
        {
            if (value != "fixed" && value != "random")
                throw std::invalid_argument("invalid opening");
            c.fixed_opening = value == "fixed";
        }
        else
            throw std::invalid_argument("unknown training setting: " + key);
    }
    validate(c);
    return c;
}
Values readValues(const std::string &path)
{
    std::ifstream input(path);
    if (!input)
        throw std::runtime_error("cannot read settings: " + path);
    Values result;
    std::string line;
    while (std::getline(input, line))
    {
        line = trim(line);
        if (line.empty() || line.front() == '#')
            continue;
        const auto equal = line.find('=');
        if (equal == std::string::npos)
            throw std::invalid_argument("expected key=value in " + path);
        const auto key = trim(line.substr(0, equal));
        if (key.empty() || !result.emplace(key, trim(line.substr(equal + 1))).second)
            throw std::invalid_argument("empty or duplicate setting: " + key);
    }
    if (!input.eof())
        throw std::runtime_error("settings read failed: " + path);
    return result;
}
void writeValues(const std::string &path, const Values &values)
{
    const std::string pending = path + ".pending";
    std::ofstream out(pending);
    if (!out)
        throw std::runtime_error("cannot write settings: " + pending);
    for (const auto &[key, value] : values)
    {
        if (value.find_first_of("\r\n") != std::string::npos)
            throw std::invalid_argument("newline in setting");
        out << key << '=' << value << '\n';
    }
    out.close();
    if (!out)
        throw std::runtime_error("settings write failed: " + pending);
    std::filesystem::rename(pending, path);
}
std::string fileHash(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot hash file: " + path);
    std::uint64_t hash = 14695981039346656037ull;
    std::array<char, 65536> block{};
    while (in.read(block.data(), block.size()) || in.gcount())
        for (std::streamsize i = 0; i < in.gcount(); ++i)
        {
            hash ^= static_cast<unsigned char>(block[i]);
            hash *= 1099511628211ull;
        }
    if (!in.eof())
        throw std::runtime_error("hash read failed: " + path);
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << hash;
    return out.str();
}
void writeState(const std::string &path, const State &state)
{
    Values values = configValues(state.config);
    values.insert({{"state_schema", "pcn-training-1"},
                   {"state_checkpoint", state.checkpoint},
                   {"state_checkpoint_hash", state.checkpoint_hash},
                   {"state_q_model_hash", state.q_model_hash},
                   {"state_games", std::to_string(state.counters.games)},
                   {"state_wins", std::to_string(state.counters.wins)},
                   {"state_updates", std::to_string(state.counters.updates)}});
    writeValues(path, values);
}
State loadState(const std::string &path)
{
    auto values = readValues(path);
    Values metadata;
    for (auto it = values.begin(); it != values.end();)
    {
        if (it->first.rfind("state_", 0) == 0)
        {
            metadata.insert(*it);
            it = values.erase(it);
        }
        else
            ++it;
    }
    const std::set<std::string> expected = {
        "state_schema", "state_checkpoint", "state_checkpoint_hash", "state_q_model_hash",
        "state_games",  "state_wins",       "state_updates"};
    if (metadata.size() != expected.size())
        throw std::runtime_error("incomplete state metadata");
    for (const auto &key : expected)
        if (!metadata.count(key))
            throw std::runtime_error("missing state field: " + key);
    if (metadata.at("state_schema") != "pcn-training-1")
        throw std::runtime_error("unsupported state version");
    const auto expected_config = configValues(Config{});
    if (values.size() != expected_config.size())
        throw std::runtime_error("incomplete checkpoint settings");
    for (const auto &item : expected_config)
        if (!values.count(item.first))
            throw std::runtime_error("missing checkpoint setting: " + item.first);
    State s;
    s.config = parseConfig(values);
    s.counters = {integer(metadata.at("state_games")), integer(metadata.at("state_wins")),
                  integer(metadata.at("state_updates"))};
    if (s.counters.games > s.config.games || s.counters.wins > s.counters.games)
        throw std::runtime_error("inconsistent state counters");
    s.checkpoint = (std::filesystem::absolute(path).parent_path() / metadata.at("state_checkpoint"))
                       .lexically_normal()
                       .string();
    s.checkpoint_hash = metadata.at("state_checkpoint_hash");
    s.q_model_hash = metadata.at("state_q_model_hash");
    if (fileHash(s.checkpoint) != s.checkpoint_hash)
        throw std::runtime_error("checkpoint/state checksum mismatch");
    if (s.config.policy == Policy::QBand && fileHash(s.config.q_model) != s.q_model_hash)
        throw std::runtime_error("Q model changed since checkpoint");
    return s;
}
} // namespace proof_cost::training
