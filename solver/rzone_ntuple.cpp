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
    if (lookup_policy_ == RZoneLookupPolicy::NTuple && !ntuple_)
        ntuple_ = std::make_unique<RZoneNTupleIndex>(max_cells_);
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
            shapes.push_back({nibble_mask, bit_count, cells});
            std::uint64_t states = 1;
            for (unsigned i = 0; i < cells; ++i)
                states *= rank_count;
            bit_count += states;
        } else {
            orientations[mask] = {orientations[representative].shape, to_rep};
        }
    }
    phase_words = (bit_count + 63) / 64;
    words.resize(2 * phase_words, 0);
    for (auto& flags : used)
        flags.resize(shapes.size(), false);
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
    RZoneNTupleIndex::Witness witness{certificate.depth, certificate.id, orientation.transform};
    auto [it, fresh] = bits.witnesses[phase].try_emplace(address, witness);
    if (!fresh && std::tie(certificate.depth, certificate.id) < std::tie(it->second.depth, it->second.id))
        it->second = witness;
    bits.words[phase * bits.phase_words + (address >> 6)] |= 1ull << (address & 63);
    if (!bits.used[phase][orientation.shape]) {
        bits.active[phase][shape.cells].push_back(shape);
        bits.used[phase][orientation.shape] = true;
    }
}

std::optional<RZoneMatch> RZoneTable::lookupNTuple(const std::array<Board, 8>& boards, Phase phase)
{
    if (!ntuple_) return std::nullopt;
    const auto& bits = *ntuple_;
    const auto p = phaseIndex(phase);
    const auto* words = bits.words.data() + p * bits.phase_words;
    for (unsigned cells = 1; cells <= max_cells_; ++cells) {
        unsigned best_depth = UINT32_MAX;
        RZoneMatch best{};
        for (const auto& shape : bits.active[p][cells]) {
            for (std::uint8_t t = 0; t < 8; ++t) {
                ++statistics_.lookup_masks_tested;
                const auto key = bits.base12Key(tupleKey(boards[t].raw, shape.nibble_mask));
                if (key == UINT32_MAX) continue;
                const auto address = shape.base + key;
                if (!(words[address >> 6] & (1ull << (address & 63)))) continue;
                const auto& witness = bits.witnesses[p].at(address);
                const auto transform = bits.query_to_stored[t][witness.transform];
                ++statistics_.lookup_candidates;
                ++statistics_.pattern_matches;
                if (!best.id || std::tie(witness.depth, witness.id, transform) <
                                    std::tie(best_depth, best.id, best.transform)) {
                    best_depth = witness.depth;
                    best = {witness.id, transform};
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
