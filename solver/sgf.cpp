#include "sgf.h"
#include "compact_trace.h"
#include "config.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace solver2048 {
namespace {

std::string nodeComment(const TraceNode& node, const SgfMetadata* metadata)
{
    std::ostringstream comment;
    comment << std::setprecision(12);
    comment << "solver_status: " << outcomeName(node.outcome) << '\n'
            << "solved_by = " << solvedByName(node.solved_by) << '\n';

    if (node.tt_hit) {
        if (node.tt_source_trace_id) {
            comment << "tt_source_node_id = " << *node.tt_source_trace_id << '\n';
        }
    }

    if (node.rzone_certificate_id) {
        comment << "rzone_certificate_id = " << *node.rzone_certificate_id << '\n';
        const std::uint8_t transform = node.rzone_transform.value_or(0);
        comment << "rzone_transform = " << static_cast<unsigned>(transform) << '\n';
    }
    if (!node.rzone_additional_sources.empty()) {
        comment << "rzone_additional_sources =";
        for (const auto& source : node.rzone_additional_sources) {
            comment << ' ' << source.id << ':' << static_cast<unsigned>(source.transform);
        }
        comment << '\n';
    }

    if (!node.skipped_actions.empty()) {
        comment << "children_skipped_actions = ";
        for (std::size_t index = 0; index < node.skipped_actions.size(); ++index) {
            if (index != 0) comment << ' ';
            comment << node.skipped_actions[index].sgfId();
        }
        comment << '\n';
    }
    if (node.selected_action) {
        comment << "selected_action = " << node.selected_action->sgfId() << '\n';
    }

    if (metadata) {
        comment << "winning_tile = " << metadata->winning_tile
                << '\n' << "node_limit = " << metadata->node_limit
                << '\n' << "node_count_semantics = visited"
                << '\n' << "transposition_table = "
                << (metadata->use_transposition_table ? "enabled" : "disabled")
                << '\n' << "tt_symmetry = "
                << (metadata->use_tt_symmetry ? "enabled" : "disabled")
                << '\n' << "rzone_mode = " << rzoneModeName(metadata->rzone_mode)
                << '\n' << "rzone_lookup_policy = "
                << rzoneLookupPolicyName(metadata->rzone_lookup_policy)
                << '\n' << "rzone_symmetry = "
                << (metadata->use_rzone_symmetry ? "enabled" : "disabled")
                << '\n' << "rzone_max_cells = " << metadata->rzone_max_cells
                << '\n' << "rzone_active_pruning = "
                << (metadata->rzone_active_pruning ? "enabled" : "disabled")
                << '\n' << "rzone_trimming = "
                << (metadata->rzone_trimming ? "enabled" : "disabled")
                << '\n' << "rzone_full_board_placement_fallback = "
                << (metadata->rzone_full_board_placement_fallback ? "enabled" : "disabled")
                << '\n' << "persistent_tt_load = "
                << (metadata->load_tt ? "enabled" : "disabled")
                << '\n' << "persistent_tt_save = "
                << (metadata->save_tt ? "enabled" : "disabled")
                << '\n' << "tt_file = " << metadata->tt_path.string()
                << '\n' << "persistent_rz_load = "
                << (metadata->load_rz ? "enabled" : "disabled")
                << '\n' << "persistent_rz_save = "
                << (metadata->save_rz ? "enabled" : "disabled")
                << '\n' << "rz_file = " << metadata->rz_path.string()
                << '\n' << "config_file = " << metadata->config_path.string()
                << '\n' << "network = " << metadata->network
                << '\n' << "model = " << metadata->model_path
                << '\n' << "elapsed_seconds = " << metadata->elapsed_seconds
                << '\n' << "player_nodes = " << metadata->statistics.player_nodes
                << '\n' << "environment_nodes = " << metadata->statistics.environment_nodes
                << '\n' << "player_actions = " << metadata->statistics.player_actions
                << '\n' << "placement_actions = " << metadata->statistics.placement_actions
                << '\n' << "node_limit_cutoffs = " << metadata->statistics.node_limit_cutoffs
                << '\n' << "player_tt_hits = " << metadata->statistics.player_tt_hits
                << '\n' << "environment_tt_hits = " << metadata->statistics.environment_tt_hits
                << '\n' << "player_tt_symmetry_hits = "
                << metadata->statistics.player_tt_symmetry_hits
                << '\n' << "environment_tt_symmetry_hits = "
                << metadata->statistics.environment_tt_symmetry_hits
                << '\n' << "player_persistent_tt_hits = "
                << metadata->statistics.player_persistent_tt_hits
                << '\n' << "environment_persistent_tt_hits = "
                << metadata->statistics.environment_persistent_tt_hits
                << '\n' << "player_tt_loaded_entries = "
                << metadata->statistics.player_tt_loaded_entries
                << '\n' << "environment_tt_loaded_entries = "
                << metadata->statistics.environment_tt_loaded_entries
                << '\n' << "player_tt_new_entries = " << metadata->statistics.player_tt_stores
                << '\n' << "environment_tt_new_entries = "
                << metadata->statistics.environment_tt_stores
                << '\n' << "rzone_loaded_certificates = "
                << metadata->statistics.rzone.loaded_certificates
                << '\n' << "rzone_patterns_stored = "
                << metadata->statistics.rzone.patterns_stored
                << '\n' << "rzone_duplicate_patterns = "
                << metadata->statistics.rzone.duplicate_patterns
                << '\n' << "rzone_terminal_certificates = "
                << metadata->statistics.rzone.terminal_certificates
                << '\n' << "rzone_slide_lift_attempts = "
                << metadata->statistics.rzone.slide_lift_attempts
                << '\n' << "rzone_slide_lift_successes = "
                << metadata->statistics.rzone.slide_lift_successes
                << '\n' << "rzone_trim_attempts = " << metadata->statistics.rzone.trim_attempts
                << '\n' << "rzone_trim_cells_removed = " << metadata->statistics.rzone.trim_cells_removed
                << '\n' << "rzone_trimmed_certificates = " << metadata->statistics.rzone.trimmed_certificates
                << '\n' << "rzone_full_board_placement_certificates = "
                << metadata->statistics.rzone.full_board_placement_certificates
                << '\n' << "rzone_placement_lift_attempts = "
                << metadata->statistics.rzone.placement_lift_attempts
                << '\n' << "rzone_placement_lift_successes = "
                << metadata->statistics.rzone.placement_lift_successes
                << '\n' << "rzone_lookups = " << metadata->statistics.rzone.lookups
                << '\n' << "rzone_masks_indexed = "
                << metadata->statistics.rzone.masks_indexed
                << '\n' << "rzone_lookup_masks_tested = "
                << metadata->statistics.rzone.lookup_masks_tested
                << '\n' << "rzone_lookup_candidates = "
                << metadata->statistics.rzone.lookup_candidates
                << '\n' << "rzone_radix_nodes = " << metadata->statistics.rzone.radix_nodes
                << '\n' << "rzone_radix_node_visits = " << metadata->statistics.rzone.radix_node_visits
                << '\n' << "rzone_radix_prefix_rejects = " << metadata->statistics.rzone.radix_prefix_rejects
                << '\n' << "rzone_radix_bound_prunes = " << metadata->statistics.rzone.radix_bound_prunes
                << '\n' << "rzone_pattern_matches = "
                << metadata->statistics.rzone.pattern_matches
                << '\n' << "rzone_lookup_early_exits = "
                << metadata->statistics.rzone.lookup_early_exits
                << '\n' << "rzone_player_hits = " << metadata->statistics.rzone.player_hits
                << '\n' << "rzone_environment_hits = "
                << metadata->statistics.rzone.environment_hits
                << '\n' << "rzone_exact_orientation_hits = "
                << metadata->statistics.rzone.exact_orientation_hits
                << '\n' << "rzone_symmetry_hits = "
                << metadata->statistics.rzone.symmetry_hits
                << '\n' << "rzone_lookup_transforms_tested = "
                << metadata->statistics.rzone.lookup_transforms_tested
                << '\n' << "rzone_partial_hits = " << metadata->statistics.rzone.partial_hits
                << '\n' << "rzone_full_board_hits = "
                << metadata->statistics.rzone.full_board_hits
                << '\n' << "rzone_active_pruning_and_nodes = "
                << metadata->statistics.rzone.active_pruning_and_nodes
                << '\n' << "rzone_active_pruning_certificates_tested = "
                << metadata->statistics.rzone.active_pruning_certificates_tested
                << '\n' << "rzone_active_pruning_transform_tests = "
                << metadata->statistics.rzone.active_pruning_transform_tests
                << '\n' << "rzone_active_pruning_children_matched = "
                << metadata->statistics.rzone.active_pruning_children_matched
                << '\n' << "rzone_active_pruning_full_lookups_avoided = "
                << metadata->statistics.rzone.active_pruning_full_lookups_avoided
                << '\n' << "rzone_active_pruning_and_nodes_closed = "
                << metadata->statistics.rzone.active_pruning_and_nodes_closed
                << '\n' << "rzone_active_pruning_universal_lift_attempts = "
                << metadata->statistics.rzone.active_pruning_universal_lift_attempts
                << '\n' << "rzone_active_pruning_universal_lift_successes = "
                << metadata->statistics.rzone.active_pruning_universal_lift_successes;
        if (metadata->tt_format_version) {
            comment << '\n' << "tt_format_version = " << *metadata->tt_format_version;
        }
        if (metadata->tt_payload_checksum) {
            comment << '\n' << "tt_payload_checksum = 0x" << std::hex << std::setw(16)
                    << std::setfill('0') << *metadata->tt_payload_checksum << std::dec
                    << std::setfill(' ');
        }
        if (metadata->tt_file_size) {
            comment << '\n' << "tt_file_size = " << *metadata->tt_file_size;
        }
        if (metadata->tt_player_records) {
            comment << '\n' << "tt_player_records = " << *metadata->tt_player_records;
        }
        if (metadata->tt_environment_records) {
            comment << '\n' << "tt_environment_records = " << *metadata->tt_environment_records;
        }
        if (!metadata->action_ordering.empty()) {
            comment << '\n' << "action_ordering = " << metadata->action_ordering
                    << '\n' << "cost_ordered_nodes = " << metadata->statistics.cost_ordered_nodes
                    << '\n' << "cost_reordered_nodes = " << metadata->statistics.cost_reordered_nodes
                    << '\n' << "cost_evaluations = " << metadata->statistics.cost_evaluations;
        }
        if (!metadata->pcn_mode.empty()) {
            comment << '\n' << "pcn_mode = " << metadata->pcn_mode
                    << '\n' << "pcn_path = " << metadata->pcn_path
                    << '\n' << "pcn_architecture = " << metadata->pcn_architecture
                    << '\n' << "pcn_training_goal_id = " << metadata->pcn_training_goal
                    << '\n' << "pcn_fingerprint = " << metadata->pcn_fingerprint
                    << std::setprecision(17)
                    << '\n' << "pcn_q_band_percent = " << metadata->pcn_q_band
                    << '\n' << "pcn_q_band_fraction = " << metadata->pcn_q_band / 100.0
                    << std::setprecision(12)
                    << '\n' << "base_model_loaded = " << metadata->base_model_loaded
                    << '\n' << "base_value_evaluations = " << metadata->statistics.base_value_evaluations
                    << '\n' << "cost_eligible_nodes = " << metadata->statistics.cost_eligible_nodes
                    << '\n' << "cost_candidate_actions = " << metadata->statistics.cost_candidate_actions
                    << '\n' << "cost_changed_first_nodes = " << metadata->statistics.cost_changed_first_nodes;
        }
        if (metadata->rz_format_version) {
            comment << '\n' << "rz_format_version = " << *metadata->rz_format_version;
        }
        if (metadata->rz_semantics_version) {
            comment << '\n' << "rz_semantics_version = " << *metadata->rz_semantics_version;
        }
        if (metadata->rz_prefix_record_count) {
            comment << '\n' << "rz_prefix_record_count = "
                    << *metadata->rz_prefix_record_count;
        }
        if (metadata->rz_prefix_checksum) {
            comment << '\n' << "rz_prefix_checksum = 0x" << std::hex << std::setw(16)
                    << std::setfill('0') << *metadata->rz_prefix_checksum << std::dec
                    << std::setfill(' ');
        }
    }
    return comment.str();
}

void writeNode(std::ostream& output, const TraceNode& node)
{
    if (!node.incoming_action) throw std::logic_error("non-root SGF node is missing its incoming action");
    const SearchAction& action = *node.incoming_action;
    output << ';' << action.sgfPlayer() << '[' << action.sgfId() << ']'
           << "C[" << SgfWriter::escapeValue(nodeComment(node, nullptr)) << ']';
    for (const auto& child : node.children) {
        output << '(';
        writeNode(output, *child);
        output << ')';
    }
}

// Iterative traversal needs only one sibling ID per active depth. Export never
// reconstructs the complete object tree, even for very large histories.
void writeCompactChildren(std::ostream& output, const CompactTrace& compact,
                          std::uint64_t root_id)
{
    std::vector<std::uint64_t> siblings;
    auto id = compact.firstChild(root_id);
    while (id != 0) {
        const TraceNode node = compact.decode(id);
        if (!node.incoming_action) throw std::logic_error("compact child missing action");
        const auto& action = *node.incoming_action;
        output << "(;" << action.sgfPlayer() << '[' << action.sgfId() << "]C["
               << SgfWriter::escapeValue(nodeComment(node, nullptr)) << ']';
        siblings.push_back(compact.nextSibling(id));
        id = compact.firstChild(id);
        while (id == 0 && !siblings.empty()) {
            output << ')';
            id = siblings.back();
            siblings.pop_back();
        }
    }
}

} // namespace

std::string SgfWriter::escapeValue(const std::string& value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (char character : value) {
        if (character == '\\' || character == ']') escaped.push_back('\\');
        escaped.push_back(character);
    }
    return escaped;
}

void SgfWriter::write(const std::filesystem::path& output_path,
                      const TraceNode& root,
                      const SgfMetadata& metadata)
{
    writeTrace(output_path, root, metadata, nullptr);
}

void SgfWriter::write(const std::filesystem::path& output_path,
                      const SearchResult& result,
                      const SgfMetadata& metadata)
{
    if (result.search_only) throw std::invalid_argument("search-only result has no SGF proof history");
    if (!result.root) throw std::invalid_argument("SGF result has no root");
    writeTrace(output_path, *result.root, metadata, result.compact_trace.get());
}

void SgfWriter::writeTrace(const std::filesystem::path& output_path,
                           const TraceNode& root,
                           const SgfMetadata& metadata,
                           const CompactTrace* compact)
{
    if (output_path.empty()) throw std::invalid_argument("SGF output path cannot be empty");
    std::vector<SearchAction> opening_actions;
    for (std::size_t position = 0; position < metadata.opening.size(); ++position) {
        const unsigned tile = metadata.opening[position];
        if (tile != 2 && tile != 4) continue;
        opening_actions.push_back(SearchAction::placement(static_cast<int>(position), tile));
    }
    // Keep the original two-placement prefix for legacy Player openings.
    // Arbitrary boards are setup state, never encoded as fictitious game moves.
    const Board initial_board = boardFromTiles(metadata.opening);
    if (initial_board.raw == 0) throw std::invalid_argument("SGF opening cannot be empty");
    const bool legacy_opening = root.phase == Phase::Player && opening_actions.size() == 2 &&
        std::all_of(metadata.opening.begin(), metadata.opening.end(), [](unsigned tile) {
            return tile == 0 || tile == 2 || tile == 4;
        });
    if (!output_path.parent_path().empty()) {
        std::error_code directory_error;
        std::filesystem::create_directories(output_path.parent_path(), directory_error);
        if (directory_error) {
            throw std::runtime_error("cannot create SGF output directory: " + directory_error.message());
        }
    }

    std::filesystem::path temporary_path = output_path;
    temporary_path += ".tmp";
    {
        std::ofstream output(temporary_path, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!output) throw std::runtime_error("cannot open temporary SGF file: " + temporary_path.string());

        output << "(;FF[4]CA[UTF-8]SZ[4]AP[Solving2048:1]";
        if (!legacy_opening) {
            output << "IB[" << std::hex << std::setw(16) << std::setfill('0')
                   << initial_board.raw << std::dec << "]IP["
                   << (root.phase == Phase::Player ? "player" : "environment")
                   << "]C[" << escapeValue(nodeComment(root, &metadata)) << ']';
        }
        for (std::size_t index = 0; legacy_opening && index < opening_actions.size(); ++index) {
            output << ";W[" << opening_actions[index].sgfId() << ']';
            if (index + 1 == opening_actions.size()) {
                output << "C[" << escapeValue(nodeComment(root, &metadata)) << ']';
            }
        }
        if (compact) {
            writeCompactChildren(output, *compact, root.trace_id);
        } else {
            for (const auto& child : root.children) {
                output << '(';
                writeNode(output, *child);
                output << ')';
            }
        }
        output << ")\n";
        output.flush();
        if (!output) throw std::runtime_error("failed while writing SGF file: " + temporary_path.string());
    }

    std::error_code rename_error;
    std::filesystem::rename(temporary_path, output_path, rename_error);
    if (rename_error) {
        std::error_code cleanup_error;
        std::filesystem::remove(temporary_path, cleanup_error);
        throw std::runtime_error("cannot publish SGF file: " + rename_error.message());
    }
}

} // namespace solver2048
