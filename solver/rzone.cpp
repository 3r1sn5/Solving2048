#include "rzone.h"
#include "rzone_slide.h"

#include "search.h"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace solver2048 {
namespace {

constexpr int kBoardSize = 4;
constexpr int kBoardCells = 16;

unsigned cellRank(Board board, int position)
{
    return static_cast<unsigned>((board.raw >> (position * 4)) & 0xfu);
}

std::array<int, kBoardSize> linePositions(Direction direction, int line)
{
    std::array<int, kBoardSize> positions{};
    for (int offset = 0; offset < kBoardSize; ++offset) {
        switch (direction) {
            case Direction::Up:
                positions[offset] = offset * kBoardSize + line;
                break;
            case Direction::Right:
                positions[offset] = line * kBoardSize + (kBoardSize - 1 - offset);
                break;
            case Direction::Down:
                positions[offset] = (kBoardSize - 1 - offset) * kBoardSize + line;
                break;
            case Direction::Left:
                positions[offset] = line * kBoardSize + offset;
                break;
        }
    }
    return positions;
}

} // namespace

RZoneTable::RZoneTable(const Game& game,
                       unsigned winning_tile,
                       unsigned max_cells,
                       RZoneLookupPolicy lookup_policy,
                       bool use_symmetry,
                       bool trimming,
                       bool full_board_placement_fallback)
    : game_(game),
      winning_tile_(winning_tile),
      max_cells_(max_cells),
      lookup_policy_(lookup_policy),
      use_symmetry_(use_symmetry),
      trimming_(trimming),
      full_board_placement_fallback_(full_board_placement_fallback)
{
    if (winning_tile_ < 2 || (winning_tile_ & (winning_tile_ - 1)) != 0) {
        throw std::invalid_argument("RZone winning tile must be a power of two");
    }
    if (max_cells_ == 0 || max_cells_ > kBoardCells) {
        throw std::invalid_argument("RZone max cells must be in [1, 16]");
    }
    if (lookup_policy_ == RZoneLookupPolicy::NTuple) {
        if (!use_symmetry_ || winning_tile_ > 2048)
            throw std::invalid_argument("nTuple RZone lookup requires symmetry and winning_tile <= 2048");
        shared_ = std::make_shared<SharedRZoneProofs>();
        max_cells_ = std::min(max_cells_, RZoneNTupleIndex::max_cells_supported);
    }
}

std::uint64_t RZoneTable::maskedBoard(Board board, std::uint16_t mask)
{
    return board.raw & expandNibbleMask(mask);
}

std::uint64_t RZoneTable::expandNibbleMask(std::uint16_t mask)
{
    std::uint64_t nibble_mask = 0;
    for (int position = 0; position < kBoardCells; ++position) {
        if ((mask & (std::uint16_t{1} << position)) != 0) {
            nibble_mask |= std::uint64_t{0xf} << (position * 4);
        }
    }
    return nibble_mask;
}

unsigned RZoneTable::countCells(std::uint16_t mask)
{
    unsigned count = 0;
    while (mask != 0) {
        count += mask & 1u;
        mask = static_cast<std::uint16_t>(mask >> 1);
    }
    return count;
}

const SlideResult* RZoneTable::findSlide(
    const std::vector<SlideResult>& slides,
    Direction direction) const
{
    const auto found = std::find_if(slides.begin(), slides.end(), [&](const SlideResult& slide) {
        return slide.direction == direction;
    });
    return found == slides.end() ? nullptr : &*found;
}

bool RZoneTable::maskContainsOnlyNonEmpty(Board board, std::uint16_t mask) const
{
    for (int position = 0; position < kBoardCells; ++position) {
        if ((mask & (std::uint16_t{1} << position)) != 0 && cellRank(board, position) == 0) {
            return false;
        }
    }
    return true;
}

bool SharedRZoneProofs::Equal::operator()(
    const RZoneCertificate& lhs,
    const RZoneCertificate& rhs) const
{
    return lhs.kind == rhs.kind &&
           lhs.phase == rhs.phase &&
           lhs.winning_tile == rhs.winning_tile &&
           lhs.mask == rhs.mask &&
           lhs.masked_board == rhs.masked_board &&
           lhs.slide == rhs.slide &&
           lhs.terminal_position == rhs.terminal_position &&
           lhs.child == rhs.child &&
           lhs.depth == rhs.depth &&
           lhs.validated == rhs.validated;
}

std::size_t RZoneTable::phaseIndex(Phase phase)
{
    switch (phase) {
        case Phase::Player: return 0;
        case Phase::Environment: return 1;
    }
    throw std::invalid_argument("invalid RZone phase");
}

std::vector<RZoneCertificateId>& RZoneTable::patternIds(
    const RZoneCertificate& certificate)
{
    const std::size_t phase = phaseIndex(certificate.phase);
    const auto [mask_entry, new_mask] = patterns_.try_emplace(certificate.mask);
    if (new_mask) ++statistics_.masks_indexed;
    PatternBucket& bucket = mask_entry->second[phase];
    if (bucket.empty()) {
        masks_by_phase_[phase][countCells(certificate.mask)].push_back(
            MaskIndexEntry{expandNibbleMask(certificate.mask), &bucket});
    }
    return bucket[certificate.masked_board];
}

std::optional<RZoneCertificateId> RZoneTable::publish(RZoneCertificate certificate)
{
    if (!certificate.validated || certificate.mask == 0 ||
        !canIndex(certificate) || certificate.depth == 0) {
        return std::nullopt;
    }

    if (shared_) {
        const auto [id, inserted, proof] = internNTuple(certificate);
        certificate.id = id;
        indexNTuple(certificate, proof);
        if (inserted) ++statistics_.patterns_stored;
        else ++statistics_.duplicate_patterns;
        return id;
    }

    auto& ids = patternIds(certificate);
    for (const RZoneCertificateId id : ids) {
        const RZoneCertificate* existing = findStored(id);
        if (existing && SharedRZoneProofs::Equal{}(*existing, certificate)) {
            ++statistics_.duplicate_patterns;
            return id;
        }
    }
    if (certificates_.size() >= std::numeric_limits<RZoneCertificateId>::max()) {
        throw std::overflow_error("RZone certificate ID space exhausted");
    }
    certificate.id = static_cast<RZoneCertificateId>(certificates_.size() + 1);
    certificates_.push_back(certificate);
    ids.push_back(certificate.id);
    indexCertificate(certificate);
    ++statistics_.patterns_stored;
    return certificate.id;
}

RZoneTable::RadixNodeId RZoneTable::makeRadixNode(
    const RZoneCertificate& certificate, unsigned split)
{
    if (radix_nodes_.size() >= std::numeric_limits<RadixNodeId>::max()) {
        throw std::overflow_error("RZone radix index exceeds its node ID space");
    }
    RadixNode node;
    node.split = split;
    node.key = node.best = certificate.id;
    node.best_depth = certificate.depth;
    node.prefix_mask = expandNibbleMask(
        static_cast<std::uint16_t>(certificate.mask & ((1u << split) - 1)));
    node.prefix_value = certificate.masked_board & node.prefix_mask;
    const auto id = static_cast<RadixNodeId>(radix_nodes_.size());
    radix_nodes_.push_back(node);
    ++statistics_.radix_nodes;
    return id;
}

RZoneTable::RadixNodeId RZoneTable::insertRadixNode(
    RadixNodeId id, const RZoneCertificate& certificate)
{
    if (!id) return makeRadixNode(certificate, 16);
    const RZoneCertificate& key = *findStored(radix_nodes_[id].key);
    const unsigned mask_difference = key.mask ^ certificate.mask;
    const std::uint64_t value_difference = (key.masked_board ^ certificate.masked_board) &
        expandNibbleMask(key.mask & certificate.mask);
    const unsigned first_difference = std::min(
        mask_difference ? static_cast<unsigned>(__builtin_ctz(mask_difference)) : 16u,
        value_difference ? static_cast<unsigned>(__builtin_ctzll(value_difference) / 4) : 16u);
    auto symbol = [](const RZoneCertificate& value, unsigned position) {
        return (value.mask & (1u << position))
            ? cellRank(Board{value.masked_board}, position) : 16u;
    };
    if (first_difference < radix_nodes_[id].split) {
        const auto parent = makeRadixNode(certificate, first_difference);
        const auto leaf = makeRadixNode(certificate, 16);
        // Allocations can relocate the vector: retain only IDs across them.
        radix_nodes_[parent].children[symbol(key, first_difference)] = id;
        radix_nodes_[parent].children[symbol(certificate, first_difference)] = leaf;
        if (std::tie(radix_nodes_[id].best_depth, radix_nodes_[id].best) <
            std::tie(radix_nodes_[parent].best_depth, radix_nodes_[parent].best)) {
            radix_nodes_[parent].best_depth = radix_nodes_[id].best_depth;
            radix_nodes_[parent].best = radix_nodes_[id].best;
        }
        return parent;
    }
    if (radix_nodes_[id].split < 16) {
        const auto branch = symbol(certificate, radix_nodes_[id].split);
        const auto child = insertRadixNode(radix_nodes_[id].children[branch], certificate);
        radix_nodes_[id].children[branch] = child;
    }
    if (std::tie(certificate.depth, certificate.id) <
        std::tie(radix_nodes_[id].best_depth, radix_nodes_[id].best)) {
        radix_nodes_[id].best_depth = certificate.depth;
        radix_nodes_[id].best = certificate.id;
    }
    return id;
}

void RZoneTable::indexCertificate(const RZoneCertificate& certificate)
{
    if (lookup_policy_ == RZoneLookupPolicy::NTuple) {
        indexNTuple(certificate);
        return;
    }
    if (lookup_policy_ != RZoneLookupPolicy::RadixTree) return;
    if (radix_nodes_.empty()) radix_nodes_.emplace_back();
    auto& root = radix_roots_[phaseIndex(certificate.phase)][countCells(certificate.mask)];
    root = insertRadixNode(root, certificate);
}

void RZoneTable::searchRadixNode(
    RadixNodeId id, Board board, std::uint8_t transform,
    const RZoneCertificate*& best, std::uint8_t& best_transform)
{
    if (!id) return;
    ++statistics_.radix_node_visits;
    const RadixNode& node = radix_nodes_[id];
    // The subtree's minimum rank is a lower bound, even if its certificate
    // doesn't match this board. Equal/worse bounds cannot improve the answer.
    if (best && std::tie(node.best_depth, node.best, transform) >=
                    std::tie(best->depth, best->id, best_transform)) {
        ++statistics_.radix_bound_prunes;
        return;
    }
    if ((board.raw & node.prefix_mask) != node.prefix_value) {
        ++statistics_.radix_prefix_rejects;
        return;
    }
    if (node.split == 16) {
        // A leaf's prefix is the entire pattern, including constrained zeros.
        ++statistics_.lookup_candidates;
        ++statistics_.pattern_matches;
        best = findStored(node.best);
        best_transform = transform;
        return;
    }
    auto first = node.children[cellRank(board, node.split)];
    auto second = node.children[16]; // Wildcard is distinct from empty (rank 0).
    if (second && (!first ||
        std::tie(radix_nodes_[second].best_depth, radix_nodes_[second].best) <
        std::tie(radix_nodes_[first].best_depth, radix_nodes_[first].best))) {
        std::swap(first, second);
    }
    searchRadixNode(first, board, transform, best, best_transform);
    searchRadixNode(second, board, transform, best, best_transform);
}

std::optional<RZoneMatch> RZoneTable::lookupRadix(
    const std::array<Board, 8>& candidates, unsigned transform_count, Phase phase)
{
    const auto& roots = radix_roots_[phaseIndex(phase)];
    for (unsigned cells = 1; cells <= max_cells_; ++cells) {
        if (!roots[cells]) continue;
        const RZoneCertificate* best = nullptr;
        std::uint8_t best_transform = 0;
        for (unsigned transform = 0; transform < transform_count; ++transform) {
            searchRadixNode(roots[cells], candidates[transform],
                            static_cast<std::uint8_t>(transform), best, best_transform);
        }
        if (best) {
            ++statistics_.lookup_early_exits;
            return recordLookupHit(best, phase, best_transform);
        }
    }
    return std::nullopt;
}

std::optional<RZoneCertificate> RZoneTable::find(RZoneCertificateId id) const
{
    if (shared_) {
        const auto* record = shared_->records.find(id);
        if (!record || record->value.load(std::memory_order_acquire) != id) return std::nullopt;
        return decodeProof(id, record->key);
    }
    const auto* stored = findStored(id);
    return stored ? std::optional<RZoneCertificate>(*stored) : std::nullopt;
}

const RZoneCertificate* RZoneTable::findStored(RZoneCertificateId id) const
{
    if (id == kNoRZoneCertificate || id > certificates_.size()) return nullptr;
    return &certificates_[static_cast<std::size_t>(id - 1)];
}

std::optional<RZoneCertificateId> RZoneTable::createTerminal(Board board, Phase phase)
{
    if (!game_.hasWinningTile(board, winning_tile_)) return std::nullopt;
    const std::array<unsigned, 16> tiles = game_.tileValues(board);
    for (int position = 0; position < kBoardCells; ++position) {
        if (tiles[static_cast<std::size_t>(position)] < winning_tile_) continue;
        const std::uint16_t mask = static_cast<std::uint16_t>(std::uint16_t{1} << position);
        RZoneCertificate certificate;
        certificate.kind = RZoneStepKind::Terminal;
        certificate.phase = phase;
        certificate.winning_tile = winning_tile_;
        certificate.mask = mask;
        certificate.masked_board = maskedBoard(board, mask);
        certificate.terminal_position = position;
        certificate.depth = 1;
        certificate.validated = true;
        const std::optional<RZoneCertificateId> id = publish(certificate);
        if (id) ++statistics_.terminal_certificates;
        return id;
    }
    return std::nullopt;
}

std::uint16_t RZoneTable::deriveSlidePreimageMask(
    Board parent,
    Direction direction,
    std::uint16_t child_mask) const
{
    if (child_mask == 0) return 0;
    const std::vector<SlideResult> slides = game_.legalSlides(parent);
    const SlideResult* selected = findSlide(slides, direction);
    if (!selected) return 0;

    const Board child = selected->afterstate;
    std::uint16_t parent_mask = 0;
    for (int line = 0; line < kBoardSize; ++line) {
        const std::array<int, kBoardSize> positions = linePositions(direction, line);
        int maximum_required_offset = -1;
        bool requires_empty_output = false;
        for (int offset = 0; offset < kBoardSize; ++offset) {
            const int position = positions[offset];
            if ((child_mask & (std::uint16_t{1} << position)) == 0) continue;
            maximum_required_offset = std::max(maximum_required_offset, offset);
            requires_empty_output = requires_empty_output || cellRank(child, position) == 0;
        }
        if (maximum_required_offset < 0) continue;

        int consumed_offset = kBoardSize - 1;
        if (!requires_empty_output) {
            int emitted_tiles = 0;
            unsigned pending_tile = 0;
            for (int offset = 0; offset < kBoardSize; ++offset) {
                const unsigned tile = cellRank(parent, positions[offset]);
                if (tile != 0) {
                    if (pending_tile == 0) {
                        pending_tile = tile;
                    } else if (pending_tile == tile) {
                        pending_tile = 0;
                        ++emitted_tiles;
                    } else {
                        pending_tile = tile;
                        ++emitted_tiles;
                    }
                }
                if (emitted_tiles > maximum_required_offset) {
                    consumed_offset = offset;
                    break;
                }
            }
        }
        for (int offset = 0; offset <= consumed_offset; ++offset) {
            parent_mask |= static_cast<std::uint16_t>(std::uint16_t{1} << positions[offset]);
        }
    }

    const Board witness{maskedBoard(parent, parent_mask)};
    if (!findSlide(game_.legalSlides(witness), direction)) {
        for (int line = 0; line < kBoardSize; ++line) {
            const std::array<int, kBoardSize> positions = linePositions(direction, line);
            bool changed = false;
            for (const int position : positions) {
                changed = changed || cellRank(parent, position) != cellRank(child, position);
            }
            if (!changed) continue;
            for (const int position : positions) {
                parent_mask |= static_cast<std::uint16_t>(std::uint16_t{1} << position);
            }
            break;
        }
    }
    return parent_mask;
}

std::optional<RZoneCertificateId> RZoneTable::liftFixedSlide(
    Board parent,
    Direction direction,
    RZoneCertificateId child_id)
{
    ++statistics_.slide_lift_attempts;
    const auto child = find(child_id);
    if (!child || !child->validated || child->phase != Phase::Environment ||
        child->winning_tile != winning_tile_) {
        ++statistics_.slide_lift_failures;
        return std::nullopt;
    }
    const std::vector<SlideResult> slides = game_.legalSlides(parent);
    const SlideResult* selected = findSlide(slides, direction);
    if (!selected) {
        ++statistics_.slide_lift_failures;
        return std::nullopt;
    }
    std::uint16_t parent_mask = deriveSlidePreimageMask(parent, direction, child->mask);
    if (parent_mask == 0 ||
        maskedBoard(selected->afterstate, child->mask) != child->masked_board) {
        ++statistics_.slide_lift_failures;
        return std::nullopt;
    }

    const auto original_mask = parent_mask;
    if (trimming_) {
        // Freeze the merge sources from the original slide. Empty constrained cells
        // and non-merged tiles are candidates; removed cells remain free variables.
        std::uint16_t merged_mask = 0;
        for (int line = 0; line < kBoardSize; ++line) {
            std::array<int, kBoardSize> occupied{};
            int size = 0;
            for (int p : linePositions(direction, line))
                if (cellRank(parent, p)) occupied[size++] = p;
            for (int i = 0; i + 1 < size; ++i) {
                if (cellRank(parent, occupied[i]) != cellRank(parent, occupied[i + 1])) continue;
                merged_mask |= static_cast<std::uint16_t>((1u << occupied[i]) | (1u << occupied[i + 1]));
                ++i;
            }
        }
        while (true) {
            bool removed = false;
            for (int p = 0; p < kBoardCells; ++p) {
                const auto bit = static_cast<std::uint16_t>(1u << p);
                if (!(parent_mask & bit) || (merged_mask & bit)) continue;
                const auto candidate = static_cast<std::uint16_t>(parent_mask & ~bit);
                if (!candidate) continue;
                ++statistics_.trim_attempts;
                if (!improvedSlideImplies(parent.raw, candidate, direction, winning_tile_,
                                         child->masked_board, child->mask)) continue;
                parent_mask = candidate;
                ++statistics_.trim_cells_removed;
                removed = true;
                break;
            }
            if (!removed) break;
        }
    }
    if (countCells(parent_mask) > max_cells_) {
        ++statistics_.slide_lift_failures;
        return std::nullopt;
    }
    if (parent_mask != original_mask) ++statistics_.trimmed_certificates;

    RZoneCertificate certificate;
    certificate.kind = RZoneStepKind::FixedSlide;
    certificate.phase = Phase::Player;
    certificate.winning_tile = winning_tile_;
    certificate.mask = parent_mask;
    certificate.masked_board = maskedBoard(parent, parent_mask);
    certificate.slide = direction;
    certificate.child = child_id;
    certificate.depth = child->depth + 1;
    certificate.validated = true;
    const std::optional<RZoneCertificateId> id = publish(certificate);
    if (id) ++statistics_.slide_lift_successes;
    else ++statistics_.slide_lift_failures;
    return id;
}

std::optional<RZoneCertificateId> RZoneTable::liftUniversalPlacement(
    Board parent,
    RZoneCertificateId child_id)
{
    ++statistics_.placement_lift_attempts;
    const auto child = find(child_id);
    if (!child || !child->validated || child->phase != Phase::Player ||
        child->winning_tile != winning_tile_ ||
        !maskContainsOnlyNonEmpty(parent, child->mask) ||
        maskedBoard(parent, child->mask) != child->masked_board) {
        ++statistics_.placement_lift_blocked;
        return std::nullopt;
    }

    const std::vector<PlacementResult> placements = game_.legalPlacements(parent);
    if (placements.empty() ||
        !std::all_of(placements.begin(), placements.end(), [&](const PlacementResult& placement) {
            return maskedBoard(placement.board, child->mask) == child->masked_board;
        })) {
        ++statistics_.placement_lift_blocked;
        return std::nullopt;
    }

    RZoneCertificate certificate;
    certificate.kind = RZoneStepKind::UniversalPlacement;
    certificate.phase = Phase::Environment;
    certificate.winning_tile = winning_tile_;
    certificate.mask = child->mask;
    certificate.masked_board = child->masked_board;
    certificate.child = child_id;
    certificate.depth = child->depth + 1;
    certificate.validated = true;
    const std::optional<RZoneCertificateId> id = publish(certificate);
    if (id) ++statistics_.placement_lift_successes;
    else ++statistics_.placement_lift_blocked;
    return id;
}

std::optional<RZoneCertificateId> RZoneTable::liftFullBoardPlacement(
    Board parent, const std::vector<RZoneMatch>& children)
{
    if (!full_board_placement_fallback_ || max_cells_ < 16) return std::nullopt;
    const auto placements = game_.legalPlacements(parent);
    if (placements.empty() || placements.size() != children.size()) return std::nullopt;
    RZoneCertificate certificate;
    certificate.kind = RZoneStepKind::FullBoardPlacement;
    certificate.phase = Phase::Environment;
    certificate.winning_tile = winning_tile_;
    certificate.mask = 0xffff;
    certificate.masked_board = parent.raw;
    for (std::size_t index = 0; index < placements.size(); ++index) {
        const auto& match = children[index];
        const auto child = find(match.id);
        if (!child || !child->validated || child->phase != Phase::Player ||
            child->winning_tile != winning_tile_ || match.transform >= 8 ||
            maskedBoard(transformBoard(placements[index].board, match.transform), child->mask) !=
                child->masked_board || child->depth == std::numeric_limits<unsigned>::max()) {
            return std::nullopt;
        }
        certificate.child = std::max(certificate.child, child->id);
        certificate.depth = std::max(certificate.depth, child->depth + 1);
    }
    certificate.validated = true;
    const auto id = publish(certificate);
    if (id) ++statistics_.full_board_placement_certificates;
    return id;
}

std::optional<RZoneMatch> RZoneTable::lookup(Board board, Phase phase)
{
    ++statistics_.lookups;
    std::array<Board, 8> candidates{};
    const unsigned transform_count = use_symmetry_ ? 8 : 1;
    for (unsigned transform = 0; transform < transform_count; ++transform) {
        candidates[transform] = transform == 0
            ? board
            : transformBoard(board, static_cast<std::uint8_t>(transform));
    }
    statistics_.lookup_transforms_tested += transform_count;
    if (lookup_policy_ == RZoneLookupPolicy::NTuple) return lookupNTuple(candidates, phase);
    if (lookup_policy_ == RZoneLookupPolicy::RadixTree) {
        return lookupRadix(candidates, transform_count, phase);
    }
    if (lookup_policy_ == RZoneLookupPolicy::SmallestFirst) {
        return lookupSmallestFirst(candidates, transform_count, phase);
    }
    return lookupFullScan(candidates, transform_count, phase);
}

std::optional<RZoneMatch> RZoneTable::matchCertificate(
    Board board,
    Phase phase,
    RZoneCertificateId id,
    std::optional<std::uint8_t> preferred_transform)
{
    return matchCertificateImpl(board, phase, id, preferred_transform);
}

std::optional<RZoneMatch> RZoneTable::matchCertificateImpl(
    Board board,
    Phase phase,
    RZoneCertificateId id,
    std::optional<std::uint8_t> preferred_transform)
{
    ++statistics_.active_pruning_certificates_tested;
    const auto certificate = find(id);
    if (!certificate || !certificate->validated || certificate->phase != phase ||
        certificate->winning_tile != winning_tile_) {
        return std::nullopt;
    }
    if (preferred_transform && *preferred_transform >= 8) {
        throw std::invalid_argument("preferred RZone transform must be in [0, 7]");
    }

    std::array<std::uint8_t, 8> transforms{};
    unsigned transform_count = 0;
    auto append_transform = [&](std::uint8_t transform) {
        if (!use_symmetry_ && transform != 0) return;
        for (unsigned index = 0; index < transform_count; ++index) {
            if (transforms[index] == transform) return;
        }
        transforms[transform_count++] = transform;
    };
    if (preferred_transform) append_transform(*preferred_transform);
    const unsigned available_transforms = use_symmetry_ ? 8 : 1;
    for (unsigned transform = 0; transform < available_transforms; ++transform) {
        append_transform(static_cast<std::uint8_t>(transform));
    }

    for (unsigned index = 0; index < transform_count; ++index) {
        const std::uint8_t transform = transforms[index];
        ++statistics_.active_pruning_transform_tests;
        const Board candidate = transform == 0 ? board : transformBoard(board, transform);
        if (maskedBoard(candidate, certificate->mask) != certificate->masked_board) continue;
        ++statistics_.active_pruning_children_matched;
        return RZoneMatch{certificate->id, transform};
    }
    return std::nullopt;
}

void RZoneTable::recordActivePruningHit(Phase phase, const RZoneMatch& match)
{
    const auto certificate = find(match.id);
    if (!certificate || !certificate->validated || certificate->phase != phase ||
        certificate->winning_tile != winning_tile_ || match.transform >= 8) {
        throw std::logic_error("attempted to record an invalid active-pruning RZone hit");
    }
    ++statistics_.active_pruning_full_lookups_avoided;
    (void)recordLookupHit(&*certificate, phase, match.transform);
}

std::optional<RZoneMatch> RZoneTable::recordLookupHit(
    const RZoneCertificate* certificate,
    Phase phase,
    std::uint8_t transform)
{
    if (!certificate) return std::nullopt;
    return recordLookupHit({certificate->id, transform}, phase, countCells(certificate->mask));
}

std::optional<RZoneMatch> RZoneTable::recordLookupHit(RZoneMatch match, Phase phase, unsigned cells)
{
    if (phase == Phase::Player) ++statistics_.player_hits;
    else ++statistics_.environment_hits;
    if (match.transform == 0) ++statistics_.exact_orientation_hits;
    else ++statistics_.symmetry_hits;
    if (cells == 16) {
        ++statistics_.full_board_hits;
    } else {
        ++statistics_.partial_hits;
    }
    return match;
}

std::optional<RZoneMatch> RZoneTable::lookupFullScan(
    const std::array<Board, 8>& candidates,
    unsigned transform_count,
    Phase phase)
{
    const auto& masks_by_cell_count = masks_by_phase_[phaseIndex(phase)];
    const RZoneCertificate* best = nullptr;
    std::uint8_t best_transform = 0;
    for (unsigned cells = 1; cells <= max_cells_; ++cells) {
        for (unsigned transform = 0; transform < transform_count; ++transform) {
            for (const MaskIndexEntry& indexed : masks_by_cell_count[cells]) {
                ++statistics_.lookup_masks_tested;
                const auto found = indexed.bucket->find(
                    candidates[transform].raw & indexed.nibble_mask);
                if (found == indexed.bucket->end()) continue;
                statistics_.lookup_candidates += found->second.size();
                for (const RZoneCertificateId id : found->second) {
                    const RZoneCertificate* certificate = findStored(id);
                    if (!certificate || !certificate->validated || certificate->phase != phase ||
                        certificate->winning_tile != winning_tile_) {
                        continue;
                    }
                    ++statistics_.pattern_matches;
                    const unsigned certificate_cells = countCells(certificate->mask);
                    if (!best || certificate_cells < countCells(best->mask) ||
                        (certificate_cells == countCells(best->mask) &&
                         certificate->depth < best->depth) ||
                        (certificate_cells == countCells(best->mask) &&
                         certificate->depth == best->depth && certificate->id < best->id) ||
                        (certificate_cells == countCells(best->mask) &&
                         certificate->depth == best->depth && certificate->id == best->id &&
                         transform < best_transform)) {
                        best = certificate;
                        best_transform = static_cast<std::uint8_t>(transform);
                    }
                }
            }
        }
    }
    return recordLookupHit(best, phase, best_transform);
}

std::optional<RZoneMatch> RZoneTable::lookupSmallestFirst(
    const std::array<Board, 8>& candidates,
    unsigned transform_count,
    Phase phase)
{
    const auto& masks_by_cell_count = masks_by_phase_[phaseIndex(phase)];
    for (unsigned cells = 1; cells <= max_cells_; ++cells) {
        const RZoneCertificate* best = nullptr;
        std::uint8_t best_transform = 0;
        for (unsigned transform = 0; transform < transform_count; ++transform) {
            for (const MaskIndexEntry& indexed : masks_by_cell_count[cells]) {
                ++statistics_.lookup_masks_tested;
                const auto found = indexed.bucket->find(
                    candidates[transform].raw & indexed.nibble_mask);
                if (found == indexed.bucket->end()) continue;
                statistics_.lookup_candidates += found->second.size();

                for (const RZoneCertificateId id : found->second) {
                    const RZoneCertificate* certificate = findStored(id);
                    if (!certificate || !certificate->validated || certificate->phase != phase ||
                        certificate->winning_tile != winning_tile_) {
                        continue;
                    }
                    ++statistics_.pattern_matches;
                    if (!best || certificate->depth < best->depth ||
                        (certificate->depth == best->depth && certificate->id < best->id) ||
                        (certificate->depth == best->depth && certificate->id == best->id &&
                         transform < best_transform)) {
                        best = certificate;
                        best_transform = static_cast<std::uint8_t>(transform);
                    }
                }
            }
        }
        if (best) {
            ++statistics_.lookup_early_exits;
            return recordLookupHit(best, phase, best_transform);
        }
    }
    return std::nullopt;
}

const char* rzoneModeName(RZoneMode mode)
{
    switch (mode) {
        case RZoneMode::Disabled: return "disabled";
        case RZoneMode::Generate: return "generate";
        case RZoneMode::Lookup: return "lookup";
    }
    return "disabled";
}

const char* rzoneStepKindName(RZoneStepKind kind)
{
    switch (kind) {
        case RZoneStepKind::Terminal: return "TERMINAL";
        case RZoneStepKind::FixedSlide: return "FIXED_SLIDE";
        case RZoneStepKind::UniversalPlacement: return "UNIVERSAL_PLACEMENT";
        case RZoneStepKind::FullBoardPlacement: return "FULL_BOARD_PLACEMENT";
    }
    return "TERMINAL";
}

const char* rzoneLookupPolicyName(RZoneLookupPolicy policy)
{
    switch (policy) {
        case RZoneLookupPolicy::FullScan: return "full_scan";
        case RZoneLookupPolicy::SmallestFirst: return "smallest_first";
        case RZoneLookupPolicy::RadixTree: return "radix_tree";
        case RZoneLookupPolicy::NTuple: return "nTuple";
    }
    return "full_scan";
}

} // namespace solver2048
