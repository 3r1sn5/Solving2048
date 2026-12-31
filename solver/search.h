#pragma once

#include "game_api.h"
#include "append_table.h"
#include "rzone.h"

#include <cstddef>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <string>
#include <unordered_map>
#include <vector>

namespace solver2048 {

class TtFile;
class CompactTrace;

enum class Outcome {
    Win,
    Loss,
    Unknown,
};

enum class Phase {
    Player,
    Environment,
};

enum class TerminalReason {
    None,
    WinningTile,
    NoLegalMove,
    NodeLimit,
    TranspositionTable,
};

enum class SolvedBy {
    None,
    Terminal,
    RZoneTable,
    TranspositionTable,
    Backpropagation,
    NodeLimit,
};

struct SearchAction {
    enum class Kind {
        Slide,
        Placement,
    };

    Kind kind = Kind::Slide;
    Direction direction = Direction::Up;
    int position = -1;
    unsigned tile = 0;

    static SearchAction slide(Direction direction);
    static SearchAction placement(int position, unsigned tile);

    int sgfId() const;
    char sgfPlayer() const;
    std::string name() const;
    std::string summaryToken() const;
};

struct TraceNode {
    std::uint64_t trace_id = 0;
    Phase phase = Phase::Player;
    Outcome outcome = Outcome::Unknown;
    TerminalReason terminal_reason = TerminalReason::None;
    SolvedBy solved_by = SolvedBy::None;
    bool expanded = false;
    bool tt_hit = false;
    std::size_t dfs_order = 0;
    std::size_t children_total = 0;
    std::optional<std::uint64_t> tt_source_trace_id;
    bool tt_persistent_hit = false;
    std::optional<std::uint64_t> tt_key;
    bool tt_symmetry_hit = false;
    std::optional<std::uint8_t> tt_transform;
    bool rzone_hit = false;
    bool rzone_symmetry_hit = false;
    // The referenced RZone certificate owns the pattern and derivation data.
    std::optional<std::uint8_t> rzone_transform;
    std::optional<RZoneCertificateId> rzone_certificate_id;
    // Other Environment proofs derived here, distinct from the selected proof.
    // Publication into the RZone table requires retaining their SGF provenance.
    std::vector<RZoneMatch> rzone_additional_sources;
    std::optional<SearchAction> incoming_action;
    std::optional<int> reward;
    std::optional<double> afterstate_value;
    std::optional<double> action_value;
    std::optional<SearchAction> selected_action;
    std::optional<double> selected_action_value;
    std::vector<std::unique_ptr<TraceNode>> children;
    std::vector<SearchAction> skipped_actions;
};

struct FirstAndPlacementStatistics {
    int position;
    unsigned tile;
    // A completed placement with zero visited nodes was resolved by active pruning.
    std::optional<Outcome> outcome;
    std::uint64_t visited = 0;
    double seconds = 0;
};

struct SearchStatistics {
    // History includes active-pruned leaves as well as visited search nodes.
    std::uint64_t trace_nodes = 0;
    std::uint64_t trace_storage_bytes = 0;
    // Nodes entered by the DFS control flow, including terminal, TT, RZone,
    // and node-limit leaves. Parent-level active-pruned proof leaves are not
    // visited search nodes even though they remain in the SGF trace.
    std::uint64_t player_nodes = 0;
    std::uint64_t environment_nodes = 0;
    std::uint64_t player_actions = 0;
    std::uint64_t placement_actions = 0;
    std::uint64_t node_limit_cutoffs = 0;
    std::uint64_t tt_lookups = 0, tt_key_comparisons = 0, tt_cas_retries = 0;
    std::uint64_t player_tt_hits = 0;
    std::uint64_t environment_tt_hits = 0;
    std::uint64_t player_tt_stores = 0;
    std::uint64_t environment_tt_stores = 0;
    // Separate from the Win-only TT and its snapshot counts.
    std::uint64_t player_loss_tt_hits = 0;
    std::uint64_t environment_loss_tt_hits = 0;
    std::uint64_t player_loss_tt_stores = 0;
    std::uint64_t environment_loss_tt_stores = 0;
    std::uint64_t loss_tt_replacements = 0;
    std::uint64_t player_tt_symmetry_hits = 0;
    std::uint64_t environment_tt_symmetry_hits = 0;
    std::uint64_t player_persistent_tt_hits = 0;
    std::uint64_t environment_persistent_tt_hits = 0;
    std::uint64_t player_tt_loaded_entries = 0;
    std::uint64_t environment_tt_loaded_entries = 0;
    std::uint64_t cost_ordered_nodes = 0;
    std::uint64_t cost_reordered_nodes = 0;
    std::uint64_t cost_evaluations = 0;
    std::uint64_t cost_eligible_nodes = 0;
    std::uint64_t cost_candidate_actions = 0;
    std::uint64_t cost_changed_first_nodes = 0;
    std::uint64_t base_value_evaluations = 0;
    std::size_t first_and_tasks_started = 0;
    std::size_t first_and_tasks_retained = 0;
    double first_and_max_task_seconds = 0;
    double setup_seconds = 0;
    std::optional<Board> first_and_afterstate;
    std::vector<FirstAndPlacementStatistics> first_and_placements;
    RZoneStatistics rzone;

    std::uint64_t combinedNodes() const { return player_nodes + environment_nodes; }
    std::uint64_t ttHits() const { return player_tt_hits + environment_tt_hits; }
    std::uint64_t ttStores() const { return player_tt_stores + environment_tt_stores; }
    std::uint64_t lossTtHits() const { return player_loss_tt_hits + environment_loss_tt_hits; }
    std::uint64_t lossTtStores() const { return player_loss_tt_stores + environment_loss_tt_stores; }
    std::uint64_t lossTtEntries() const { return lossTtStores() - loss_tt_replacements; }
    std::uint64_t ttSymmetryHits() const {
        return player_tt_symmetry_hits + environment_tt_symmetry_hits;
    }
    std::uint64_t persistentTtHits() const {
        return player_persistent_tt_hits + environment_persistent_tt_hits;
    }
    std::uint64_t playerTtEntries() const {
        return player_tt_loaded_entries + player_tt_stores;
    }
    std::uint64_t environmentTtEntries() const {
        return environment_tt_loaded_entries + environment_tt_stores;
    }
    std::uint64_t playerTtExactHits() const { return player_tt_hits - player_tt_symmetry_hits; }
    std::uint64_t environmentTtExactHits() const {
        return environment_tt_hits - environment_tt_symmetry_hits;
    }
};

struct SolverOptions {
    unsigned winning_tile = 8;
    std::uint64_t node_limit = 0;
    std::uint64_t progress_interval = 0;
    bool use_transposition_table = false;
    bool use_tt_symmetry = false;
    RZoneMode rzone_mode = RZoneMode::Disabled;
    RZoneLookupPolicy rzone_lookup_policy = RZoneLookupPolicy::FullScan;
    bool use_rzone_symmetry = false;
    unsigned rzone_max_cells = 16;
    bool rzone_active_pruning = false;
    bool rzone_trimming = true;
    bool rzone_full_board_placement_fallback = true;
    // Experimental. Parallel calls to the supplied Game must be thread-safe.
    unsigned first_and_workers = 1;
    bool search_only = false;
    // Bounded and append-only Loss tables are mutually exclusive.
    std::uint64_t loss_tt_mib = 0;
    bool loss_tt_unbounded = false;

    bool lossTtEnabled() const { return loss_tt_unbounded || loss_tt_mib != 0; }
    void validateLossTt() const;
};

struct SearchResult {
    std::shared_ptr<const CompactTrace> compact_trace;
    Outcome outcome = Outcome::Unknown;
    SearchStatistics statistics;
    // Root summary only. The complete history lives in compact_trace.
    std::unique_ptr<TraceNode> root;
    std::optional<Direction> root_action;
    std::optional<double> root_action_value;
    bool search_only = false;
};

enum class ProofCostOrdering { AllActions, RelativeQBand };

class Solver {
public:
    using ProgressCallback = std::function<void(const SearchStatistics&)>;

    Solver(const Game& game, SolverOptions options, ProgressCallback progress = {});
    // Moves a completed opening's proof tables into this fresh Solver. Entries
    // become persistent sources because their trace-local IDs belong to the
    // earlier SGF.
    void adoptPersistentProofs(Solver& completed);
    SearchResult solve(Phase initial_phase = Phase::Player);
    // Optional ordering only. AllActions bypasses base values entirely;
    // RelativeQBand reranks a prefix close to Qmax. Both retain every legal action.
    using ProofCostEvaluator = std::function<double(Board)>;
    void setProofCostEvaluator(ProofCostEvaluator evaluator,
                              ProofCostOrdering ordering,
                              double relative_q_band = 0) {
        if (solve_started_) throw std::logic_error("cost evaluator must be set before solve");
        if (evaluator && options_.first_and_workers > 1)
            throw std::invalid_argument("parallel first AND does not support proof-cost ordering");
        if (!std::isfinite(relative_q_band) || relative_q_band < 0)
            throw std::invalid_argument("relative Q band must be finite and nonnegative");
        proof_cost_evaluator_ = std::move(evaluator);
        proof_cost_ordering_ = ordering;
        relative_q_band_ = relative_q_band;
    }

private:
    friend class RzFile;
    friend class TtFile;

    Solver(const Game& game, SolverOptions options, ProgressCallback progress, Solver* parent);

    struct OrderedSlide {
        SlideResult slide;
        double afterstate_value = 0;
        double action_value = 0;
    };

    struct TranspositionEntry {
        Outcome outcome = Outcome::Unknown;
        std::uint64_t source_trace_id = 0;
        std::size_t children_total = 0;
        std::optional<SearchAction> selected_action;
        std::optional<double> selected_action_value;
        std::uint8_t source_transform = 0;
        bool persistent = false;
    };

    Outcome solvePlayer(Board board, TraceNode& trace);
    Outcome solveEnvironment(Board afterstate, TraceNode& trace);
    Outcome solveFirstAnd(Board afterstate, const std::vector<PlacementResult>& placements, TraceNode& trace);
    void collectWorkerStatistics(const SearchStatistics& worker);
    void sealChild(TraceNode& child);
    std::unique_ptr<TraceNode> appendBranch(const CompactTrace& source, std::uint64_t id);
    void assignTraceId(TraceNode& trace);
    void visitedNode(Phase phase);
    bool lookupPlayerTransposition(Board board, TraceNode& trace);
    bool lookupEnvironmentTransposition(Board afterstate, TraceNode& trace);
    std::atomic<std::uint64_t>& lossSlot(Phase phase, std::uint64_t key);
    bool lookupLoss(std::uint64_t key, TraceNode& trace);
    void storeLoss(Board board, const TraceNode& trace);
    bool lookupRZone(Board board, Phase phase, TraceNode& trace);
    void resolveRZoneMatch(
        Phase phase, const RZoneMatch& match, TraceNode& trace);
    void annotateRZone(
        TraceNode& trace,
        RZoneCertificateId id,
        bool hit,
        std::uint8_t transform = 0);
    void annotateRZone(TraceNode& trace, const RZoneCertificate& certificate,
                       bool hit, std::uint8_t transform);
    void createTerminalRZone(Board board, TraceNode& trace);
    void liftPlayerRZone(
        Board board, Direction direction, const TraceNode& child, TraceNode& trace);
    void liftEnvironmentRZone(Board board, TraceNode& trace);
    void storePlayerTransposition(Board board, const TraceNode& trace);
    void storeEnvironmentTransposition(Board afterstate, const TraceNode& trace);
    CanonicalBoard transpositionKey(Board board) const;
    static SearchAction transformAction(const SearchAction& action, std::uint8_t transform);
    double selectedSlideActionValue(Board board, Direction direction) const;
    bool atNodeLimit() const;

    ProofCostEvaluator proof_cost_evaluator_;
    ProofCostOrdering proof_cost_ordering_ = ProofCostOrdering::AllActions;
    double relative_q_band_ = 0;
    const Game& game_;
    SolverOptions options_;
    ProgressCallback progress_;
    RZoneTable rzone_table_;
    // Moved to SearchResult when solve finishes, so retaining proof tables for
    // the next opening cannot keep the previous opening's trace alive.
    std::shared_ptr<CompactTrace> compact_trace_;
    SearchStatistics statistics_;
    std::uint64_t next_trace_id_ = 0;
    bool solve_started_ = false;
    bool solve_finished_ = false;
    bool first_and_dispatched_ = false;
    using TT = AppendTable<std::uint64_t, TranspositionEntry>;
    TT player_tt_, environment_tt_;
    TT::Cursor player_cursor_, environment_cursor_;
    std::unique_ptr<std::atomic<std::uint64_t>[]> loss_slots_;
    std::size_t loss_slots_per_phase_ = 0;
    // Membership alone proves Loss. Workers share the tables, with private cursors.
    struct LossMarker {};
    using LossTT = AppendTable<std::uint64_t, LossMarker>;
    struct LossTables { LossTT player, environment; };
    std::shared_ptr<LossTables> loss_tables_;
    LossTT::Cursor player_loss_cursor_, environment_loss_cursor_;
    // Workers borrow the owner's tables for the duration of the split.
    Solver* parallel_parent_ = nullptr;
    std::atomic<std::uint64_t> budget_visits_{0};
    std::atomic<std::uint64_t>* shared_budget_ = nullptr;
    bool over_node_limit_ = false;
};

const char* outcomeName(Outcome outcome);
const char* phaseName(Phase phase);
const char* terminalReasonName(TerminalReason reason);
const char* solvedByName(SolvedBy solved_by);

} // namespace solver2048
