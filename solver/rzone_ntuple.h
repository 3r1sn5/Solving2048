#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace solver2048 {

// D4-canonical base-12 index. Every bit address is
// fixed before search; only occupied addresses need certificate provenance.
struct RZoneNTupleIndex {
    static constexpr unsigned max_cells_supported = 8;
    static constexpr unsigned rank_count = 12;
    static constexpr std::uint16_t invalid_digits = UINT16_MAX;

    struct Shape {
        std::uint64_t nibble_mask;
        std::uint64_t base;
        unsigned cells;
    };
    struct Orientation {
        unsigned shape;
        std::uint8_t transform;
    };
    struct Witness {
        unsigned depth;
        std::uint32_t id;
        std::uint8_t transform;
    };

    std::array<Orientation, 65536> orientations{};
    std::array<std::array<std::uint8_t, 8>, 8> query_to_stored{};
    std::array<std::uint16_t, 65536> four_digits{};
    std::vector<Shape> shapes;
    std::vector<std::uint64_t> words;
    std::array<std::unordered_map<std::uint64_t, Witness>, 2> witnesses;
    std::array<std::array<std::vector<Shape>, max_cells_supported + 1>, 2> active;
    std::array<std::vector<bool>, 2> used;
    std::uint64_t phase_words = 0;

    explicit RZoneNTupleIndex(unsigned max_cells);
    std::uint32_t base12Key(std::uint32_t packed) const
    {
        const unsigned low = four_digits[packed & 0xffffu];
        const unsigned high = four_digits[packed >> 16];
        if (low == invalid_digits || high == invalid_digits) return UINT32_MAX;
        return low + (rank_count * rank_count * rank_count * rank_count) * high;
    }
};
} // namespace solver2048
