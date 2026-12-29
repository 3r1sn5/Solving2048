#pragma once

#include "game_api.h"
#include "paged_directory.h"
#include "rzone_ntuple.h"
#include "rzone_pattern.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace solver2048 {

enum class Phase;
class RzFile;
class Solver;

enum class RZoneMode {
    Disabled,
    Generate,
    Lookup,
};

enum class RZoneStepKind {
    Terminal,
    FixedSlide,
    UniversalPlacement,
    FullBoardPlacement,
};

enum class RZoneLookupPolicy {
    FullScan,
    SmallestFirst,
    RadixTree,
    NTuple,
};

using RZoneCertificateId = std::uint32_t;
inline constexpr RZoneCertificateId kNoRZoneCertificate = 0;

struct RZoneMatch {
    RZoneCertificateId id = kNoRZoneCertificate;
    // Current candidate orientation -> stored certificate orientation.
    std::uint8_t transform = 0;
};

struct RZoneCertificate {
    // Expanded value used by inference/export. Static n-tuple tables persist
    // CompactRZoneProof instead and reconstruct this value on demand.
    RZoneCertificateId id = kNoRZoneCertificate;
    RZoneStepKind kind = RZoneStepKind::Terminal;
    Phase phase;
    unsigned winning_tile = 0;
    std::uint16_t mask = 0;
    std::uint64_t masked_board = 0;
    std::optional<Direction> slide;
    int terminal_position = -1;
    // FullBoardPlacement uses this as an inclusive proof-prefix ID bound.
    RZoneCertificateId child = kNoRZoneCertificate;
    unsigned depth = 0;
    bool validated = false;

};

struct CompactRZoneProof {
    static constexpr std::uint64_t address_mask = (1ull << RZonePatternCodec::address_bits) - 1;
    static constexpr std::uint64_t fallback_flag = 1ull << 63;
    // 37 address bits, phase, original->representative orientation, kind,
    // and slide. Terminal position comes from the reconstructed singleton mask.
    std::uint64_t location = 0;
    RZoneCertificateId child = 0;
    std::uint32_t depth = 0;
    std::uint64_t address() const { return location & address_mask; }
    unsigned phase() const { return (location >> 37) & 1; }
    std::uint8_t orientation() const { return (location >> 38) & 7; }
    RZoneStepKind kind() const { return static_cast<RZoneStepKind>((location >> 41) & 3); }
    Direction slide() const { return static_cast<Direction>((location >> 43) & 3); }
    bool fallback() const { return location & fallback_flag; }
};
static_assert(sizeof(CompactRZoneProof) == 16, "compact proof must remain 16 bytes");

// Dense IDs are part of the .rz format. A writer that races for the next ID
// can finish publishing the winner before retrying its own certificate.
struct SharedRZoneProofs {
    struct Hash {
        std::size_t operator()(const CompactRZoneProof& c) const {
            return c.location ^ (std::uint64_t(c.child) << 32) ^ c.depth;
        }
    };
    struct Equal {
        bool operator()(const RZoneCertificate&, const RZoneCertificate&) const;
        bool operator()(const CompactRZoneProof& a, const CompactRZoneProof& b) const {
            return a.location == b.location && a.child == b.child && a.depth == b.depth;
        }
    };
    using Identity = AppendTable<CompactRZoneProof, std::atomic<RZoneCertificateId>, Hash, Equal>;
    using Record = Identity::Entry;
    Identity identities{65536};
    PagedDirectory<Record> records;
    struct FallbackHash {
        std::size_t operator()(const RZonePatternData& p) const {
            return p.masked_board ^ (std::uint64_t(p.mask) << 32);
        }
    };
    // Loaded snapshot dependencies outside the codec domain. Built only while
    // loading an empty, quiescent table; runtime publication is domain-checked.
    std::vector<RZonePatternData> fallback_patterns;
    std::unordered_map<RZonePatternData, std::uint32_t, FallbackHash> fallback_ids;
    std::atomic<RZoneCertificateId> count{0};
    std::array<std::atomic<std::uint64_t>, 1024> seen_masks{};
    std::atomic<unsigned> mask_count{0};
    std::once_flag initialize;
    std::unique_ptr<RZoneNTupleIndex> index;
};

struct RZoneStatistics {
    std::uint64_t loaded_certificates = 0;
    std::uint64_t terminal_certificates = 0;
    std::uint64_t slide_lift_attempts = 0;
    std::uint64_t slide_lift_successes = 0;
    std::uint64_t slide_lift_failures = 0;
    std::uint64_t trim_attempts = 0;
    std::uint64_t trim_cells_removed = 0;
    std::uint64_t trimmed_certificates = 0;
    std::uint64_t placement_lift_attempts = 0;
    std::uint64_t placement_lift_successes = 0;
    std::uint64_t placement_lift_blocked = 0;
    std::uint64_t full_board_placement_certificates = 0;
    std::uint64_t patterns_stored = 0;
    std::uint64_t duplicate_patterns = 0;
    std::uint64_t lookups = 0;
    std::uint64_t masks_indexed = 0;
    std::uint64_t lookup_masks_tested = 0;
    std::uint64_t lookup_candidates = 0;
    std::uint64_t pattern_matches = 0;
    std::uint64_t lookup_early_exits = 0;
    std::uint64_t radix_nodes = 0;
    std::uint64_t radix_node_visits = 0;
    std::uint64_t radix_prefix_rejects = 0;
    std::uint64_t radix_bound_prunes = 0;
    std::uint64_t player_hits = 0;
    std::uint64_t environment_hits = 0;
    std::uint64_t exact_orientation_hits = 0;
    std::uint64_t symmetry_hits = 0;
    std::uint64_t lookup_transforms_tested = 0;
    std::uint64_t partial_hits = 0;
    std::uint64_t full_board_hits = 0;
    std::uint64_t active_pruning_and_nodes = 0;
    std::uint64_t active_pruning_certificates_tested = 0;
    std::uint64_t active_pruning_transform_tests = 0;
    std::uint64_t active_pruning_children_matched = 0;
    std::uint64_t active_pruning_full_lookups_avoided = 0;
    std::uint64_t active_pruning_and_nodes_closed = 0;
    std::uint64_t active_pruning_universal_lift_attempts = 0;
    std::uint64_t active_pruning_universal_lift_successes = 0;

    std::uint64_t hits() const { return player_hits + environment_hits; }
};

class RZoneTable {
public:
    RZoneTable(const Game& game,
               unsigned winning_tile,
               unsigned max_cells = 16,
               RZoneLookupPolicy lookup_policy = RZoneLookupPolicy::FullScan,
               bool use_symmetry = false,
               bool trimming = true,
               bool full_board_placement_fallback = true);

    // The ordered index borrows bucket addresses. Map moves preserve them,
    // but a shallow copy would leave the index pointing into the source table.
    RZoneTable(const RZoneTable&) = delete;
    RZoneTable& operator=(const RZoneTable&) = delete;
    RZoneTable(RZoneTable&&) = default;

    std::optional<RZoneCertificateId> createTerminal(Board board, Phase phase);
    std::optional<RZoneCertificateId> liftFixedSlide(
        Board parent,
        Direction slide,
        RZoneCertificateId child);
    std::optional<RZoneCertificateId> liftUniversalPlacement(
        Board parent,
        RZoneCertificateId child);
    std::optional<RZoneCertificateId> liftFullBoardPlacement(
        Board parent,
        const std::vector<RZoneMatch>& children);

    std::optional<RZoneMatch> lookup(Board board, Phase phase);
    std::optional<RZoneMatch> matchCertificate(
        Board board,
        Phase phase,
        RZoneCertificateId id,
        std::optional<std::uint8_t> preferred_transform = std::nullopt);
    // Returns an owned expanded value, never a pointer into a decoded cache.
    std::optional<RZoneCertificate> find(RZoneCertificateId id) const;

    void recordActivePruningAndNode() { ++statistics_.active_pruning_and_nodes; }
    void recordActivePruningHit(Phase phase, const RZoneMatch& match);
    void recordActivePruningAndNodeClosed() {
        ++statistics_.active_pruning_and_nodes_closed;
    }
    void recordActivePruningUniversalLift(bool success) {
        ++statistics_.active_pruning_universal_lift_attempts;
        if (success) ++statistics_.active_pruning_universal_lift_successes;
    }
    const RZoneStatistics& statistics() const { return statistics_; }
    // A worker view shares the static index and certificates, with private
    // counters, allocation cursors and game access. One caller per view.
    RZoneTable workerView(const Game& game) const;
    std::size_t size() const { return shared_ ? shared_->count.load() : certificates_.size(); }
    unsigned winningTile() const { return winning_tile_; }
    bool usesSymmetry() const { return use_symmetry_; }

    static std::uint64_t maskedBoard(Board board, std::uint16_t mask);
    static unsigned countCells(std::uint16_t mask);
    std::uint16_t deriveSlidePreimageMask(
        Board parent,
        Direction slide,
        std::uint16_t child_mask) const;

private:
    friend class RzFile;
    friend class Solver;

    using PatternBucket =
        std::unordered_map<std::uint64_t, std::vector<RZoneCertificateId>>;

    struct MaskIndexEntry {
        std::uint64_t nibble_mask = 0;
        const PatternBucket* bucket = nullptr;
    };

    // Path-compressed trie over 16 tile ranks plus a distinct wildcard symbol.
    // Prefixes are checked with a single masked comparison. Leaves retain the
    // best certificate for their exact (mask, board) key; all proofs still live
    // in certificates_ and the publication/deduplication index.
    using RadixNodeId = std::uint32_t;
    struct RadixNode {
        std::uint64_t prefix_mask = 0;
        std::uint64_t prefix_value = 0;
        RZoneCertificateId key = 0;
        RZoneCertificateId best = 0;
        unsigned best_depth = 0;
        std::array<RadixNodeId, 17> children{};
        unsigned split = 16;
    };

    bool canIndex(const RZoneCertificate& certificate) const;
    void prepareNTuple();
    void indexCertificate(const RZoneCertificate& certificate);
    void indexNTuple(const RZoneCertificate& certificate, const CompactRZoneProof* encoded = nullptr);
    std::optional<RZoneMatch> lookupNTuple(const std::array<Board, 8>& candidates, Phase phase);
    std::shared_ptr<SharedRZoneProofs> shared_;
    RZoneNTupleIndex* ntuple_ = nullptr;
    SharedRZoneProofs::Identity::Cursor identity_cursor_;
    std::array<RZoneNTupleIndex::WitnessTable::Cursor, 2> witness_cursors_;
    CompactRZoneProof encodeProof(const RZoneCertificate& certificate, bool allow_fallback);
    RZoneCertificate decodeProof(RZoneCertificateId id, const CompactRZoneProof& proof) const;
    struct Publication { RZoneCertificateId id; bool fresh; const CompactRZoneProof* proof; };
    Publication internNTuple(
        const RZoneCertificate& certificate, bool allow_fallback = false);
    const RZoneCertificate* findStored(RZoneCertificateId id) const;
    RadixNodeId makeRadixNode(const RZoneCertificate& certificate, unsigned split);
    RadixNodeId insertRadixNode(RadixNodeId node, const RZoneCertificate& certificate);
    void searchRadixNode(RadixNodeId node, Board board, std::uint8_t transform,
                         const RZoneCertificate*& best, std::uint8_t& best_transform);
    std::optional<RZoneMatch> lookupRadix(
        const std::array<Board, 8>& candidates, unsigned transform_count, Phase phase);

    static std::size_t phaseIndex(Phase phase);
    std::vector<RZoneCertificateId>& patternIds(const RZoneCertificate& certificate);
    std::optional<RZoneCertificateId> publish(RZoneCertificate certificate);
    bool maskContainsOnlyNonEmpty(Board board, std::uint16_t mask) const;
    const SlideResult* findSlide(
        const std::vector<SlideResult>& slides,
        Direction direction) const;
    std::optional<RZoneMatch> lookupFullScan(
        const std::array<Board, 8>& candidates,
        unsigned transform_count,
        Phase phase);
    std::optional<RZoneMatch> lookupSmallestFirst(
        const std::array<Board, 8>& candidates,
        unsigned transform_count,
        Phase phase);
    std::optional<RZoneMatch> recordLookupHit(
        const RZoneCertificate* certificate,
        Phase phase,
        std::uint8_t transform);
    std::optional<RZoneMatch> recordLookupHit(RZoneMatch match, Phase phase, unsigned cells);
    std::optional<RZoneMatch> matchCertificateImpl(
        Board board,
        Phase phase,
        RZoneCertificateId id,
        std::optional<std::uint8_t> preferred_transform);
    static std::uint64_t expandNibbleMask(std::uint16_t mask);

    const Game& game_;
    unsigned winning_tile_ = 0;
    unsigned max_cells_ = 16;
    RZoneLookupPolicy lookup_policy_ = RZoneLookupPolicy::FullScan;
    bool use_symmetry_ = false;
    bool trimming_ = true;
    bool full_board_placement_fallback_ = true;
    // Reference lookup policies retain expanded certificates. Static n-tuple
    // storage keeps only compact records in shared_->identities.
    std::deque<RZoneCertificate> certificates_;
    // A mask is counted once globally, but each phase owns its pattern bucket
    // and ordered mask list. unordered_map rehash preserves bucket addresses;
    // no buckets are erased while their index entries remain in use.
    std::unordered_map<std::uint16_t, std::array<PatternBucket, 2>> patterns_;
    std::array<std::array<std::vector<MaskIndexEntry>, 17>, 2> masks_by_phase_;
    // Integer links survive vector growth, snapshot rebuilding, and handoff.
    // Zero is the null link; the sentinel is allocated only in radix mode.
    std::vector<RadixNode> radix_nodes_;
    std::array<std::array<RadixNodeId, 17>, 2> radix_roots_{};
    RZoneStatistics statistics_;
};

const char* rzoneModeName(RZoneMode mode);
const char* rzoneStepKindName(RZoneStepKind kind);
const char* rzoneLookupPolicyName(RZoneLookupPolicy policy);

} // namespace solver2048
