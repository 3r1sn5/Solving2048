#include "config.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace solver2048 {
namespace {

std::string trim(std::string value)
{
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char character) {
        return std::isspace(character) != 0;
    });
    if (first == value.end()) return {};
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char character) {
        return std::isspace(character) != 0;
    }).base();
    return std::string(first, last);
}

std::runtime_error configError(const std::filesystem::path& path,
                               std::size_t line,
                               const std::string& message)
{
    std::ostringstream detail;
    detail << path.string();
    if (line != 0) detail << ':' << line;
    detail << ": " << message;
    return std::runtime_error(detail.str());
}

std::uint64_t parseUnsigned(const std::string& value,
                            const std::filesystem::path& path,
                            std::size_t line,
                            const std::string& key)
{
    if (value.empty() || !std::all_of(value.begin(), value.end(), [](unsigned char character) {
            return std::isdigit(character) != 0;
        })) {
        throw configError(path, line, key + " requires a non-negative integer");
    }
    try {
        std::size_t consumed = 0;
        const std::uint64_t parsed = std::stoull(value, &consumed, 10);
        if (consumed != value.size()) throw std::invalid_argument("trailing data");
        return parsed;
    } catch (const std::exception&) {
        throw configError(path, line, key + " requires a non-negative 64-bit integer");
    }
}

double parsePercentage(const std::string& value,
                       const std::filesystem::path& path,
                       std::size_t line,
                       const std::string& key)
{
    try {
        std::size_t consumed = 0;
        const double result = std::stod(value, &consumed);
        if (consumed != value.size() || !std::isfinite(result) || result < 0) {
            throw std::invalid_argument("invalid percentage");
        }
        return result;
    } catch (const std::exception&) {
        throw configError(path, line, key + " requires a finite non-negative percentage (10 means 10%)");
    }
}

bool parseBool(std::string value,
               const std::filesystem::path& path,
               std::size_t line,
               const std::string& key)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (value == "true" || value == "1") return true;
    if (value == "false" || value == "0") return false;
    throw configError(path, line, key + " requires true, false, 1, or 0");
}

std::array<unsigned, 16> parseOpening(const std::string& value,
                                      const std::filesystem::path& path,
                                      std::size_t line)
{
    if (value.empty() || value.front() == ',' || value.back() == ',') {
        throw configError(path, line, "opening entries must use tile@position");
    }
    std::array<unsigned, 16> opening{};
    std::array<bool, 16> occupied{};
    std::istringstream stream(value);
    std::string placement;
    std::size_t count = 0;
    while (std::getline(stream, placement, ',')) {
        placement = trim(placement);
        const std::size_t separator = placement.find('@');
        if (separator == std::string::npos || separator == 0 ||
            separator + 1 == placement.size() || placement.find('@', separator + 1) != std::string::npos) {
            throw configError(path, line, "opening entries must use tile@position");
        }
        const std::uint64_t tile = parseUnsigned(
            trim(placement.substr(0, separator)), path, line, "opening tile");
        const std::uint64_t position = parseUnsigned(
            trim(placement.substr(separator + 1)), path, line, "opening position");
        if (position >= opening.size()) {
            throw configError(path, line, "opening position must be in [0, 15]");
        }
        if (tile < 2 || tile > 32768 || (tile & (tile - 1)) != 0) {
            throw configError(path, line, "opening tiles must be powers of two in [2, 32768]");
        }
        if (occupied[position]) {
            throw configError(path, line,
                              "opening contains duplicate position " + std::to_string(position));
        }
        occupied[position] = true;
        opening[position] = static_cast<unsigned>(tile);
        ++count;
    }
    if (count == 0) {
        throw configError(path, line, "opening requires at least one tile");
    }
    return opening;
}

} // namespace

PcnMode parsePcnMode(const std::string& value)
{
    if (value == "off") return PcnMode::Off;
    if (value == "supporting") return PcnMode::Supporting;
    if (value == "main") return PcnMode::Main;
    throw std::invalid_argument("pcn_mode must be off, supporting, or main");
}

const char* pcnModeName(PcnMode mode)
{
    switch (mode) {
    case PcnMode::Off: return "off";
    case PcnMode::Supporting: return "supporting";
    case PcnMode::Main: return "main";
    }
    throw std::invalid_argument("invalid PCN mode");
}

void normalizeSolverConfig(SolverConfig& value, bool require_single_run_fields)
{
    if (!require_single_run_fields && !value.use_transposition_table) {
        value.use_tt_symmetry = false;
        value.load_tt = false;
        value.save_tt = false;
        value.tt_path.clear();
    }
    if (!value.use_rzone) {
        value.rzone_active_pruning = false;
        value.load_rz = false;
        value.save_rz = false;
    }
}

void validateSolverConfig(const SolverConfig& value, bool require_single_run_fields)
{
    if (value.winning_tile < 2 ||
        (value.winning_tile & (value.winning_tile - 1)) != 0 ||
        value.winning_tile > 32768) {
        throw std::invalid_argument("winning_tile must be a power of two in [2, 32768]");
    }
    if (value.use_tt_symmetry && !value.use_transposition_table) {
        throw std::invalid_argument("use_tt_symmetry=true requires use_transposition_table=true");
    }
    if ((value.load_tt || value.save_tt) && !value.use_transposition_table) {
        throw std::invalid_argument("load_tt/save_tt require use_transposition_table=true");
    }
    if ((value.load_tt || value.save_tt) && value.tt_path.empty()) {
        throw std::invalid_argument("tt_path cannot be empty when persistent TT is enabled");
    }
    if (value.rzone_max_cells == 0 || value.rzone_max_cells > 16) {
        throw std::invalid_argument("rzone_max_cells must be in [1, 16]");
    }
    if (value.use_rzone && value.rzone_lookup_policy == RZoneLookupPolicy::NTuple &&
        (!value.use_rzone_symmetry || value.winning_tile > 2048)) {
        throw std::invalid_argument("nTuple requires use_rzone_symmetry=true and winning_tile <= 2048");
    }
    if (value.rzone_active_pruning && !value.use_rzone) {
        throw std::invalid_argument("rzone_active_pruning=true requires use_rzone=true");
    }
    if ((value.load_rz || value.save_rz) && !value.use_rzone) {
        throw std::invalid_argument(
            "load_rz/save_rz require use_rzone=true");
    }
    if ((value.load_rz || value.save_rz) && value.rz_path.empty()) {
        throw std::invalid_argument("rz_path cannot be empty when persistent RZone is enabled");
    }
    if (require_single_run_fields) {
        std::size_t opening_tiles = 0;
        for (const unsigned tile : value.opening) {
            if (tile == 0) continue;
            if (tile < 2 || tile > 32768 || (tile & (tile - 1)) != 0) {
                throw std::invalid_argument("opening tiles must be powers of two in [2, 32768]");
            }
            ++opening_tiles;
        }
        if (opening_tiles == 0) {
            throw std::invalid_argument("opening requires at least one tile");
        }
        if (value.initial_phase == Phase::Environment && opening_tiles == 16 &&
            !boardHasWinningTile(boardFromTiles(value.opening), value.winning_tile)) {
            throw std::invalid_argument("Environment opening requires an empty cell");
        }
        if (value.sgf_path.empty()) throw std::invalid_argument("sgf_path cannot be empty");
    }
    (void)pcnModeName(value.pcn_mode);
    if (!std::isfinite(value.pcn_q_band) || value.pcn_q_band < 0) {
        throw std::invalid_argument("pcn_q_band requires a finite non-negative percentage (10 means 10%)");
    }
    if (value.pcn_mode != PcnMode::Off && value.pcn_path.empty()) {
        throw std::invalid_argument("pcn_path is required when pcn_mode is supporting or main");
    }
    if (value.pcn_mode != PcnMode::Main) {
        if (value.network.empty()) throw std::invalid_argument("network cannot be empty");
        if (value.model_path.empty()) throw std::invalid_argument("model_path cannot be empty");
    }
}

SolverConfig loadSolverConfig(
    const std::filesystem::path& path,
    bool require_single_run_fields)
{
    std::ifstream input(path);
    if (!input) throw configError(path, 0, "cannot open configuration file");

    SolverConfig result;
    std::unordered_set<std::string> seen;
    static const std::unordered_set<std::string> known = {
        "winning_tile",
        "node_limit",
        "progress_interval",
        "use_transposition_table",
        "use_tt_symmetry",
        "load_tt",
        "save_tt",
        "tt_path",
        "use_rzone",
        "use_rzone_symmetry",
        "rzone_max_cells",
        "rzone_active_pruning",
        "rzone_lookup_policy",
        "rzone_trimming",
        "rzone_full_board_placement_fallback",
        "load_rz",
        "save_rz",
        "rz_path",
        "opening",
        "initial_phase",
        "network",
        "model_path",
        "pcn_mode",
        "pcn_path",
        "pcn_q_band",
        "sgf_path",
    };
    static const std::unordered_set<std::string> optional = {
        "pcn_mode",
        "pcn_path",
        "pcn_q_band",
        "initial_phase",
        // Added after the original strict cfg format. Keep older experiment
        // files usable; absent keys retain their SolverConfig defaults.
        "rzone_active_pruning",
        "rzone_lookup_policy",
        "rzone_trimming",
        "rzone_full_board_placement_fallback",
    };

    std::string line_text;
    std::size_t line_number = 0;
    while (std::getline(input, line_text)) {
        ++line_number;
        const std::size_t comment = line_text.find('#');
        if (comment != std::string::npos) line_text.erase(comment);
        line_text = trim(line_text);
        if (line_text.empty()) continue;

        const std::size_t separator = line_text.find('=');
        if (separator == std::string::npos || line_text.find('=', separator + 1) != std::string::npos) {
            throw configError(path, line_number, "expected exactly one key=value assignment");
        }
        const std::string key = trim(line_text.substr(0, separator));
        const std::string value = trim(line_text.substr(separator + 1));
        if (key.empty()) throw configError(path, line_number, "configuration key cannot be empty");
        if (known.count(key) == 0) {
            throw configError(path, line_number, "unknown configuration key: " + key);
        }
        if (!seen.insert(key).second) {
            throw configError(path, line_number, "duplicate configuration key: " + key);
        }

        if (key == "winning_tile") {
            const std::uint64_t parsed = parseUnsigned(value, path, line_number, key);
            if (parsed > std::numeric_limits<unsigned>::max()) {
                throw configError(path, line_number, "winning_tile exceeds unsigned range");
            }
            result.winning_tile = static_cast<unsigned>(parsed);
        } else if (key == "node_limit") {
            result.node_limit = parseUnsigned(value, path, line_number, key);
        } else if (key == "progress_interval") {
            result.progress_interval = parseUnsigned(value, path, line_number, key);
        } else if (key == "use_transposition_table") {
            result.use_transposition_table = parseBool(value, path, line_number, key);
        } else if (key == "use_tt_symmetry") {
            result.use_tt_symmetry = parseBool(value, path, line_number, key);
        } else if (key == "load_tt") {
            result.load_tt = parseBool(value, path, line_number, key);
        } else if (key == "save_tt") {
            result.save_tt = parseBool(value, path, line_number, key);
        } else if (key == "tt_path") {
            result.tt_path = value;
        } else if (key == "use_rzone") {
            result.use_rzone = parseBool(value, path, line_number, key);
        } else if (key == "use_rzone_symmetry") {
            result.use_rzone_symmetry = parseBool(value, path, line_number, key);
        } else if (key == "rzone_lookup_policy") {
            if (value == "radix") result.rzone_lookup_policy = RZoneLookupPolicy::RadixTree;
            else if (value == "nTuple") result.rzone_lookup_policy = RZoneLookupPolicy::NTuple;
            else throw configError(path, line_number, "rzone_lookup_policy requires radix or nTuple");
        } else if (key == "rzone_max_cells") {
            const std::uint64_t parsed = parseUnsigned(value, path, line_number, key);
            if (parsed > std::numeric_limits<unsigned>::max()) {
                throw configError(path, line_number, "rzone_max_cells exceeds unsigned range");
            }
            result.rzone_max_cells = static_cast<unsigned>(parsed);
        } else if (key == "rzone_active_pruning") {
            result.rzone_active_pruning = parseBool(value, path, line_number, key);
        } else if (key == "rzone_trimming") {
            result.rzone_trimming = parseBool(value, path, line_number, key);
        } else if (key == "rzone_full_board_placement_fallback") {
            result.rzone_full_board_placement_fallback = parseBool(value, path, line_number, key);
        } else if (key == "load_rz") {
            result.load_rz = parseBool(value, path, line_number, key);
        } else if (key == "save_rz") {
            result.save_rz = parseBool(value, path, line_number, key);
        } else if (key == "rz_path") {
            result.rz_path = value;
        } else if (key == "initial_phase") {
            try {
                result.initial_phase = parseInitialPhase(value);
            } catch (const std::exception& error) {
                throw configError(path, line_number, error.what());
            }
        } else if (key == "opening") {
            result.opening = parseOpening(value, path, line_number);
        } else if (key == "network") {
            result.network = value;
        } else if (key == "model_path") {
            result.model_path = value;
        } else if (key == "pcn_mode") {
            try {
                result.pcn_mode = parsePcnMode(value);
            } catch (const std::exception& error) {
                throw configError(path, line_number, error.what());
            }
        } else if (key == "pcn_path") {
            result.pcn_path = value;
        } else if (key == "pcn_q_band") {
            result.pcn_q_band = parsePercentage(value, path, line_number, key);
        } else if (key == "sgf_path") {
            result.sgf_path = value;
        }
    }
    if (!input.eof()) throw configError(path, line_number, "failed while reading configuration file");

    for (const std::string& key : known) {
        if (optional.count(key) != 0) continue;
        if (result.pcn_mode == PcnMode::Main && (key == "network" || key == "model_path")) continue;
        if (!require_single_run_fields &&
            (key == "opening" || key == "sgf_path")) {
            continue;
        }
        if (!require_single_run_fields && !result.use_transposition_table &&
            (key == "use_tt_symmetry" || key == "load_tt" ||
             key == "save_tt" || key == "tt_path")) {
            continue;
        }
        if (seen.count(key) == 0) throw configError(path, 0, "missing required key: " + key);
    }
    try {
        normalizeSolverConfig(result, require_single_run_fields);
        validateSolverConfig(result, require_single_run_fields);
    } catch (const std::exception& error) {
        throw configError(path, 0, error.what());
    }
    return result;
}

std::string formatOpening(const std::array<unsigned, 16>& opening)
{
    std::ostringstream formatted;
    bool first = true;
    for (std::size_t position = 0; position < opening.size(); ++position) {
        if (opening[position] == 0) continue;
        if (!first) formatted << ',';
        formatted << opening[position] << '@' << position;
        first = false;
    }
    return formatted.str();
}

Phase parseInitialPhase(const std::string& value)
{
    if (value == "player") return Phase::Player;
    if (value == "environment") return Phase::Environment;
    throw std::invalid_argument("initial_phase requires player or environment");
}

std::array<unsigned, 16> parseOpeningSpec(const std::string& value)
{
    return parseOpening(value, "<command line>", 0);
}

std::vector<std::array<unsigned, 16>> loadOpeningsFile(
    const std::filesystem::path& path)
{
    std::ifstream input(path);
    if (!input) throw configError(path, 0, "cannot open openings file");

    std::vector<std::array<unsigned, 16>> openings;
    std::unordered_set<std::uint64_t> seen;
    std::string line_text;
    std::size_t line_number = 0;
    while (std::getline(input, line_text)) {
        ++line_number;
        const std::size_t comment = line_text.find('#');
        if (comment != std::string::npos) line_text.erase(comment);
        line_text = trim(line_text);
        if (line_text.empty()) continue;
        const auto opening = parseOpening(line_text, path, line_number);
        const std::uint64_t key = boardFromTiles(opening).raw;
        if (!seen.insert(key).second) {
            throw configError(path, line_number, "duplicate opening");
        }
        openings.push_back(opening);
    }
    if (!input.eof()) {
        throw configError(path, line_number, "failed while reading openings file");
    }
    if (openings.empty()) throw configError(path, 0, "openings file is empty");
    return openings;
}

} // namespace solver2048
