#include "rzone.h"

#include <algorithm>
#include <cassert>
#include <tuple>
#if defined(__BMI2__) && defined(__x86_64__)
#include <immintrin.h>
#endif

namespace solver2048 {
static_assert(RZoneNTupleIndex::max_cells_supported == 8 && RZoneNTupleIndex::rank_count == 12,
              "update the compact pattern codec when the n-tuple domain changes");
namespace {

std::uint32_t tupleKey(std::uint64_t board, std::uint64_t nibble_mask)
{
#if defined(__BMI2__) && defined(__x86_64__)
    return static_cast<std::uint32_t>(_pext_u64(board, nibble_mask));
#else
    std::uint32_t key = 0;
    unsigned shift = 0;
    for (unsigned position = 0; position < 16; ++position) {
        if ((nibble_mask >> (4 * position)) & 15) {
            key |= static_cast<std::uint32_t>((board >> (4 * position)) & 15) << shift;
            shift += 4;
        }
    }
    return key;
#endif
}

bool connectedMask(std::uint16_t mask)
{
    if (!mask) return false;
    // Flood from the lowest set bit, adding orthogonal neighbours in the mask.
    const unsigned cells = mask;
    unsigned reached = cells & (~cells + 1u);
    while (true) {
        const unsigned horizontal = ((reached & 0x7777u) << 1) | ((reached & 0xeeeeu) >> 1);
        const unsigned vertical = (reached << 4) | (reached >> 4);
        const unsigned expanded = (reached | horizontal | vertical) & cells;
        if (expanded == reached) return reached == cells;
        reached = expanded;
    }
}

struct PatternCatalog {
    struct Shape {
        std::uint64_t base = 0;
        std::uint16_t mask = 0;
        std::array<std::uint16_t, 8> original_masks{};
    };
    std::array<std::uint16_t, 65536> orientations;
    std::array<Shape, 512> shapes{};
    unsigned count = 0;
    std::uint64_t states = 0;

    PatternCatalog() {
        orientations.fill(UINT16_MAX);
        for (unsigned mask = 1; mask < 65536; ++mask) {
            const auto cells = RZoneTable::countCells(mask);
            if (cells > 8 || !connectedMask(mask)) continue;
            unsigned representative = mask;
            std::uint8_t to_rep = 0;
            for (unsigned t = 1; t < 8; ++t) {
                unsigned other = 0;
                for (unsigned p = 0; p < 16; ++p)
                    if (mask & (1u << p)) other |= 1u << transformPosition(p, t);
                if (other < representative) { representative = other; to_rep = t; }
            }
            if (mask == representative) {
                if (count == shapes.size()) throw std::logic_error("pattern catalog is full");
                auto& shape = shapes[count];
                shape.base = states;
                shape.mask = mask;
                for (unsigned t = 0; t < 8; ++t)
                    for (unsigned p = 0; p < 16; ++p)
                        if (mask & (1u << p))
                            shape.original_masks[t] |= 1u << transformPosition(p, inverseTransform(t));
                orientations[mask] = count++ << 3;
                std::uint64_t combinations = 1;
                for (unsigned c = 0; c < cells; ++c) combinations *= 12;
                states += combinations;
            } else {
                orientations[mask] = (orientations[representative] & ~7u) | to_rep;
            }
        }
        if (states > (1ull << RZonePatternCodec::address_bits))
            throw std::logic_error("pattern address exceeds compact encoding");
    }
};

const PatternCatalog& patternCatalog() {
    static const PatternCatalog catalog;
    return catalog;
}

} // namespace

void RZonePatternCodec::prepare() { (void)patternCatalog(); }

std::uint64_t RZonePatternCodec::addressCount() { return patternCatalog().states; }

std::optional<RZonePatternCodec::Address> RZonePatternCodec::encode(RZonePatternData pattern)
{
    const auto& catalog = patternCatalog();
    const auto packed = catalog.orientations[pattern.mask];
    if (packed == UINT16_MAX || RZoneTable::maskedBoard(Board{pattern.masked_board}, pattern.mask) != pattern.masked_board)
        return std::nullopt;
    const auto orientation = static_cast<std::uint8_t>(packed & 7);
    const auto& shape = catalog.shapes[packed >> 3];
    const auto raw = transformBoard(Board{pattern.masked_board}, orientation).raw;
    std::uint64_t key = 0, factor = 1;
    for (unsigned mask = shape.mask; mask; mask &= mask - 1) {
        const auto rank = (raw >> (4 * __builtin_ctz(mask))) & 15;
        if (rank >= 12) return std::nullopt;
        key += factor * rank;
        factor *= 12;
    }
    return Address{shape.base + key, orientation};
}

RZonePatternData RZonePatternCodec::decode(std::uint64_t address, std::uint8_t orientation)
{
    const auto& catalog = patternCatalog();
    if (address >= catalog.states || orientation >= 8)
        throw std::out_of_range("invalid pattern address or orientation");
    const auto* end = catalog.shapes.data() + catalog.count;
    const auto* shape = std::upper_bound(catalog.shapes.data(), end, address,
        [](std::uint64_t value, const PatternCatalog::Shape& candidate) { return value < candidate.base; }) - 1;
    auto key = address - shape->base;
    Board canonical{};
    for (unsigned mask = shape->mask; mask; mask &= mask - 1) {
        canonical.raw |= (key % 12) << (4 * __builtin_ctz(mask));
        key /= 12;
    }
    return {transformBoard(canonical, inverseTransform(orientation)).raw, shape->original_masks[orientation]};
}

bool RZoneTable::canIndex(const RZoneCertificate& certificate) const
{
    if (countCells(certificate.mask) > max_cells_) return false;
    if (lookup_policy_ != RZoneLookupPolicy::NTuple) return true;
    if (!connectedMask(certificate.mask)) return false;
    // A snapshot or custom opening may contain tiles beyond the base-12 alphabet.
    for (auto ranks = certificate.masked_board; ranks; ranks >>= 4)
        if ((ranks & 15) >= RZoneNTupleIndex::rank_count) return false;
    return true;
}

void RZoneTable::prepareNTuple()
{
    if (!shared_ || ntuple_) return;
    RZonePatternCodec::prepare();
    std::call_once(shared_->initialize, [&] {
        shared_->index = std::make_unique<RZoneNTupleIndex>(max_cells_);
    });
    ntuple_ = shared_->index.get();
}

RZoneTable RZoneTable::workerView(const Game& game) const
{
    if (!shared_) throw std::logic_error("worker views require static nTuple lookup");
    RZoneTable view(game, winning_tile_, max_cells_, lookup_policy_, use_symmetry_, trimming_,
                    full_board_placement_fallback_);
    view.shared_ = shared_;
    view.prepareNTuple();
    return view;
}

CompactRZoneProof RZoneTable::encodeProof(const RZoneCertificate& certificate, bool allow_fallback)
{
    CompactRZoneProof result{};
    const RZonePatternData pattern{certificate.masked_board, certificate.mask};
    if (const auto encoded = RZonePatternCodec::encode(pattern)) {
        result.location = encoded->value | (std::uint64_t(encoded->orientation) << 38);
    } else {
        if (!allow_fallback) throw std::logic_error("runtime RZone proof is outside the codec domain");
        if (shared_->fallback_patterns.size() == UINT32_MAX)
            throw std::overflow_error("fallback pattern ID space exhausted");
        auto [it, fresh] = shared_->fallback_ids.try_emplace(
            pattern, static_cast<std::uint32_t>(shared_->fallback_patterns.size() + 1));
        if (fresh) shared_->fallback_patterns.push_back(pattern);
        result.location = CompactRZoneProof::fallback_flag | it->second;
    }
    result.location |= std::uint64_t(phaseIndex(certificate.phase)) << 37;
    result.location |= std::uint64_t(certificate.kind) << 41;
    if (certificate.kind == RZoneStepKind::FixedSlide) {
        if (!certificate.slide) throw std::logic_error("slide proof has no action");
        result.location |= std::uint64_t(*certificate.slide) << 43;
    }
    result.child = certificate.child;
    result.depth = certificate.depth;
    return result;
}

RZoneCertificate RZoneTable::decodeProof(RZoneCertificateId id, const CompactRZoneProof& proof) const
{
    const auto pattern = proof.fallback()
        ? shared_->fallback_patterns.at(proof.address() - 1)
        : RZonePatternCodec::decode(proof.address(), proof.orientation());
    RZoneCertificate result{};
    result.id = id;
    result.kind = proof.kind();
    result.phase = static_cast<Phase>(proof.phase());
    result.winning_tile = winning_tile_;
    result.mask = pattern.mask;
    result.masked_board = pattern.masked_board;
    if (result.kind == RZoneStepKind::FixedSlide) result.slide = proof.slide();
    if (result.kind == RZoneStepKind::Terminal) result.terminal_position = __builtin_ctz(result.mask);
    result.child = proof.child;
    result.depth = proof.depth;
    result.validated = true;
    return result;
}

RZoneTable::Publication RZoneTable::internNTuple(
    const RZoneCertificate& certificate, bool allow_fallback)
{
    const auto proof = encodeProof(certificate, allow_fallback);
    auto [owner, fresh] = shared_->identities.insertEntry(identity_cursor_, proof, 0u);
    for (;;) {
        auto previous = shared_->count.load(std::memory_order_acquire);
        const auto assigned = owner->value.load(std::memory_order_acquire);
        if (assigned) {
            if (assigned > previous) {
                auto predecessor = assigned - 1;
                shared_->count.compare_exchange_strong(predecessor, assigned);
            }
            return {assigned, fresh, &owner->key};
        }
        if (previous == UINT32_MAX) throw std::overflow_error("RZone certificate ID space exhausted");
        const auto id = previous + 1;
        auto* record = shared_->records.install(id, owner);
        RZoneCertificateId expected = kNoRZoneCertificate;
        if (!record->value.compare_exchange_strong(expected, id, std::memory_order_acq_rel) &&
            expected != id) {
            throw std::logic_error("RZone identity assigned to two certificate IDs");
        }
        // A visible, complete certificate always precedes the dense prefix.
        shared_->count.compare_exchange_strong(previous, id);
    }
}

RZoneNTupleIndex::RZoneNTupleIndex(unsigned max_cells)
{
    for (unsigned packed = 0; packed < four_digits.size(); ++packed) {
        unsigned value = 0;
        for (int shift = 12; shift >= 0; shift -= 4) {
            const unsigned digit = (packed >> shift) & 15;
            if (digit >= rank_count) {
                value = invalid_digits;
                break;
            }
            value = rank_count * value + digit;
        }
        four_digits[packed] = value;
    }

    // If Q -> canonical is q, and stored -> canonical is s,
    // find the witness w for which applying w and then s equals q.
    Board labels{0xfedcba9876543210ull};
    for (unsigned q = 0; q < 8; ++q)
        for (unsigned s = 0; s < 8; ++s)
            for (unsigned w = 0; w < 8; ++w)
                if (transformBoard(transformBoard(labels, w), s).raw == transformBoard(labels, q).raw)
                    query_to_stored[q][s] = w;

    std::uint64_t bit_count = 0;
    for (unsigned mask = 1; mask < 65536; ++mask) {
        const unsigned cells = RZoneTable::countCells(mask);
        if (cells > max_cells || !connectedMask(mask)) continue;
        unsigned representative = mask;
        std::uint8_t to_rep = 0;
        for (unsigned t = 1; t < 8; ++t) {
            unsigned other = 0;
            for (int p = 0; p < 16; ++p)
                if (mask & (1u << p)) other |= 1u << transformPosition(p, t);
            if (other < representative) {
                representative = other;
                to_rep = t;
            }
        }
        if (mask == representative) {
            std::uint64_t nibble_mask = 0;
            for (int p = 0; p < 16; ++p)
                if (mask & (1u << p)) nibble_mask |= 15ull << (4 * p);
            orientations[mask] = {static_cast<unsigned>(shapes.size()), 0};
            auto& group = groups[cells];
            group.push_back(shapes.size());
            shapes.push_back({nibble_mask, bit_count, cells, static_cast<unsigned>(group.size() - 1)});
            std::uint64_t states = 1;
            for (unsigned i = 0; i < cells; ++i)
                states *= rank_count;
            bit_count += states;
        } else {
            orientations[mask] = {orientations[representative].shape, to_rep};
        }
    }
    phase_words = (bit_count + 63) / 64;
    words = std::make_unique<std::atomic<std::uint64_t>[]>(2 * phase_words);
    for (auto& phase : active)
        for (unsigned cells = 1; cells <= max_cells; ++cells)
            phase[cells] = std::make_unique<std::atomic<std::uint64_t>[]>((groups[cells].size() + 63) / 64);
}

void RZoneTable::indexNTuple(const RZoneCertificate& certificate, const CompactRZoneProof* encoded)
{
    prepareNTuple();
    auto& bits = *ntuple_;
    const auto orientation = bits.orientations[certificate.mask];
    const auto& shape = bits.shapes[orientation.shape];
    std::uint64_t address;
    if (encoded && max_cells_ == RZoneNTupleIndex::max_cells_supported) {
        // The full bitmap and codec share exactly the same address layout.
        address = encoded->address();
    } else {
        const auto raw = transformBoard(Board{certificate.masked_board}, orientation.transform).raw;
        address = shape.base + bits.base12Key(tupleKey(raw, shape.nibble_mask));
    }
    const auto phase = phaseIndex(certificate.phase);
    // Depth/ID form one atomic ordering key. Original orientation belongs to
    // the compact proof, so candidate ranking never decodes a certificate.
    const std::uint64_t desired = (std::uint64_t{certificate.depth} << 32) | certificate.id;
    auto* slot = bits.witnesses[phase].insert(witness_cursors_[phase], address, desired).first;
    auto current = slot->load(std::memory_order_acquire);
    while (current != desired) {
        if (current <= desired) break;
        if (slot->compare_exchange_weak(current, desired, std::memory_order_acq_rel)) break;
    }
    bits.words[phase * bits.phase_words + (address >> 6)].fetch_or(1ull << (address & 63), std::memory_order_release);
    bits.active[phase][shape.cells][shape.group_offset / 64].fetch_or(
        1ull << (shape.group_offset % 64), std::memory_order_release);
    const auto mask_bit = 1ull << (certificate.mask % 64);
    if (!(shared_->seen_masks[certificate.mask / 64].fetch_or(mask_bit, std::memory_order_relaxed) & mask_bit)) {
        ++statistics_.masks_indexed;
        shared_->mask_count.fetch_add(1, std::memory_order_relaxed);
    }
}

std::optional<RZoneMatch> RZoneTable::lookupNTuple(const std::array<Board, 8>& boards, Phase phase)
{
    prepareNTuple();
    const auto& bits = *ntuple_;
    const auto p = phaseIndex(phase);
    const auto* words = bits.words.get() + p * bits.phase_words;
    for (unsigned cells = 1; cells <= max_cells_; ++cells) {
        std::uint64_t best = 0;
        std::uint8_t query_transforms = 0;
        const auto& group = bits.groups[cells];
        for (unsigned base = 0; base < group.size(); base += 64) {
            auto active = bits.active[p][cells][base / 64].load(std::memory_order_acquire);
            while (active) {
                const auto offset = __builtin_ctzll(active);
                active &= active - 1;
                const auto& shape = bits.shapes[group[base + offset]];
                for (std::uint8_t t = 0; t < 8; ++t) {
                    ++statistics_.lookup_masks_tested;
                    const auto key = bits.base12Key(tupleKey(boards[t].raw, shape.nibble_mask));
                    if (key == UINT32_MAX) continue;
                    const auto address = shape.base + key;
                    if (!(words[address >> 6].load(std::memory_order_acquire) & (1ull << (address & 63))))
                        continue;
                    const auto witness = bits.witnesses[p].find(address)->load(std::memory_order_acquire);
                    ++statistics_.lookup_candidates;
                    ++statistics_.pattern_matches;
                    if (!query_transforms || witness < best) { best = witness; query_transforms = 1u << t; }
                    else if (witness == best) query_transforms |= 1u << t;
                }
            }
        }
        if (query_transforms) {
            const auto id = static_cast<RZoneCertificateId>(best);
            const auto* record = shared_->records.find(id);
            assert(record && record->value.load(std::memory_order_acquire) == id);
            std::uint8_t transform = 7;
            for (unsigned q = 0; q < 8; ++q)
                if (query_transforms & (1u << q))
                    transform = std::min(transform, bits.query_to_stored[q][record->key.orientation()]);
            ++statistics_.lookup_early_exits;
            return recordLookupHit({id, transform}, phase, cells);
        }
    }
    return std::nullopt;
}

} // namespace solver2048
