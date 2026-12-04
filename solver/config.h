#pragma once

#include "search.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace solver2048 {

struct SolverConfig {
    unsigned winning_tile = 0;
    std::uint64_t node_limit = 0;
    std::uint64_t progress_interval = 0;
    bool use_transposition_table = false;
    bool use_tt_symmetry = false;
    bool load_tt = false;
    bool save_tt = false;
    std::filesystem::path tt_path;
    bool use_rzone = false;
    bool use_rzone_symmetry = false;
    unsigned rzone_max_cells = 16;
    bool rzone_active_pruning = false;
    bool rzone_trimming = true;
    bool rzone_full_board_placement_fallback = true;
    bool load_rz = false;
    bool save_rz = false;
    std::filesystem::path rz_path;
    std::array<unsigned, 16> opening{};
    Phase initial_phase = Phase::Player;
    std::string network;
    std::string model_path;
    std::filesystem::path sgf_path;
};

namespace config {

inline constexpr const char* kDefaultConfigPath = "solver/solver.cfg";

} // namespace config

SolverConfig loadSolverConfig(
    const std::filesystem::path& path,
    bool require_single_run_fields = true);
void validateSolverConfig(
    const SolverConfig& config,
    bool require_single_run_fields = true);
// Disable dependent options when their cache is off (TT normalization is batch-only).
void normalizeSolverConfig(SolverConfig& config, bool require_single_run_fields = true);
Phase parseInitialPhase(const std::string& value);
std::array<unsigned, 16> parseOpeningSpec(const std::string& value);
std::vector<std::array<unsigned, 16>> loadOpeningsFile(
    const std::filesystem::path& path);
std::string formatOpening(const std::array<unsigned, 16>& opening);

} // namespace solver2048
