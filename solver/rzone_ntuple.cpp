#include "rzone.h"

#include <tuple>
#if defined(__BMI2__) && defined(__x86_64__)
#include <immintrin.h>
#endif

namespace solver2048 {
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

} // namespace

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

std::pair<RZoneCertificateId, bool> RZoneTable::internNTuple(RZoneCertificate certificate)
{
    // The identity entry owns the sole certificate copy. The ID directory only
    // points at it; ID assignment can be completed by any contending helper.
    certificate.id.store(kNoRZoneCertificate, std::memory_order_relaxed);
    auto [owner, fresh] = shared_->identities.insertEntry(identity_cursor_, certificate);
    for (;;) {
        auto previous = shared_->count.load(std::memory_order_acquire);
        const auto assigned = owner->key.id.load(std::memory_order_acquire);
        if (assigned) {
            if (assigned > previous) {
                auto predecessor = assigned - 1;
                shared_->count.compare_exchange_strong(predecessor, assigned);
            }
            return {assigned, fresh};
        }
        if (previous == UINT32_MAX) throw std::overflow_error("RZone certificate ID space exhausted");
        const auto id = previous + 1;
        auto* record = shared_->records.install(id, owner);
        RZoneCertificateId expected = kNoRZoneCertificate;
        if (!record->key.id.compare_exchange_strong(expected, id, std::memory_order_acq_rel) &&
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

void RZoneTable::indexNTuple(const RZoneCertificate& certificate)
{
    prepareNTuple();
    auto& bits = *ntuple_;
    const auto orientation = bits.orientations[certificate.mask];
    const auto& shape = bits.shapes[orientation.shape];
    const auto raw = transformBoard(Board{certificate.masked_board}, orientation.transform).raw;
    const auto key = bits.base12Key(tupleKey(raw, shape.nibble_mask));
    const auto address = shape.base + key;
    const auto phase = phaseIndex(certificate.phase);
    // Pack the witness ID and the transform together; depth belongs to the
    // immutable certificate. A lookup may see either complete witness.
    const std::uint64_t desired = (std::uint64_t{certificate.id} << 3) | orientation.transform;
    auto* slot = bits.witnesses[phase].insert(witness_cursors_[phase], address, desired).first;
    auto current = slot->load(std::memory_order_acquire);
    while (current != desired) {
        const auto* old = find(current >> 3);
        if (std::tie(old->depth, old->id) <= std::tie(certificate.depth, certificate.id)) break;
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
        unsigned best_depth = UINT32_MAX;
        RZoneMatch best{};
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
                    const auto* certificate = find(witness >> 3);
                    const auto transform = bits.query_to_stored[t][witness & 7];
                    ++statistics_.lookup_candidates;
                    ++statistics_.pattern_matches;
                    if (!best.id || std::tie(certificate->depth, certificate->id, transform) <
                                        std::tie(best_depth, best.id, best.transform)) {
                        best_depth = certificate->depth;
                        best = {certificate->id, transform};
                    }
                }
            }
        }
        if (best.id) {
            ++statistics_.lookup_early_exits;
            return recordLookupHit(find(best.id), phase, best.transform);
        }
    }
    return std::nullopt;
}

} // namespace solver2048
