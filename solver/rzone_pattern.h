#pragma once

#include "game_api.h"
#include <cstdint>
#include <optional>

namespace solver2048 {

struct RZonePatternData {
    std::uint64_t masked_board = 0;
    std::uint16_t mask = 0;
    bool operator==(const RZonePatternData& other) const {
        return masked_board == other.masked_board && mask == other.mask;
    }
};

// Addresses use the complete <=8-cell layout, independently of a particular
// table's bitmap size. Only this shared, read-only shape catalog is prebuilt;
// proof metadata is allocated solely for actual published proofs.
class RZonePatternCodec {
public:
    struct Address { std::uint64_t value; std::uint8_t orientation; };
    static constexpr unsigned address_bits = 37;
    static void prepare();
    static std::optional<Address> encode(RZonePatternData pattern);
    static RZonePatternData decode(std::uint64_t address, std::uint8_t orientation);
    static std::uint64_t addressCount();
};

} // namespace solver2048
