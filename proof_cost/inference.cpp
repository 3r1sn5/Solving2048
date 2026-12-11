#include "inference.h"
#include "features.h"
#include "patterns.h"
#include "goals.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace proof_cost
{
namespace
{
constexpr std::uint32_t table_size = 1u << 24;
struct Reader
{
    std::ifstream stream;
    std::uint64_t hash = 14695981039346656037ull;
    explicit Reader(const std::filesystem::path &path) : stream(path, std::ios::binary)
    {
        if (!stream)
            throw std::runtime_error("cannot open PCN checkpoint: " + path.string());
    }
    void read(char *buffer, std::size_t size)
    {
        stream.read(buffer, size);
        if (!stream)
            throw std::runtime_error("truncated PCN checkpoint");
        for (std::size_t i = 0; i < size; ++i)
        {
            hash ^= static_cast<unsigned char>(buffer[i]);
            hash *= 1099511628211ull;
        }
    }
    std::uint32_t integer()
    {
        char bytes[4];
        read(bytes, 4);
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i)
            value |= std::uint32_t(static_cast<unsigned char>(bytes[i])) << (8 * i);
        return value;
    }
    float number()
    {
        auto bits = integer();
        float value;
        std::memcpy(&value, &bits, 4);
        if (!std::isfinite(value))
            throw std::runtime_error("nonfinite PCN checkpoint parameter");
        return value;
    }
};
} // namespace
InferenceNetwork InferenceNetwork::load(const std::filesystem::path &path)
{
    if (!std::filesystem::is_regular_file(path))
        throw std::runtime_error("PCN checkpoint is not a regular file: " + path.string());
    Reader reader(path);
    char magic[8];
    reader.read(magic, 8);
    if (std::memcmp(magic, "PCLN0001", 8))
        throw std::runtime_error("unsupported PCN checkpoint format");
    InferenceNetwork model;
    model.info_.path = std::filesystem::absolute(path).lexically_normal();
    model.info_.training_goal = reader.integer();
    training::parseGoal(training::goalName(model.info_.training_goal));
    const auto count = reader.integer();
    if (count != 4 * table_size && count != 8 * table_size)
        throw std::runtime_error("unsupported PCN parameter count");
    model.info_.parameter_count = count;
    model.info_.pattern_count = count / table_size;
    const float initial = reader.number();
    const auto changed = reader.integer();
    if (changed > count || std::filesystem::file_size(path) != 24ull + 8ull * changed)
        throw std::runtime_error("PCN checkpoint length/count mismatch");
    model.weights_.assign(count, initial);
    std::uint32_t previous = 0;
    for (std::uint32_t n = 0; n < changed; ++n)
    {
        const auto index = reader.integer();
        const float value = reader.number();
        if (index >= count || (n && index <= previous))
            throw std::runtime_error("invalid PCN sparse parameter index");
        model.weights_[index] = value;
        previous = index;
    }
    if (reader.stream.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("trailing PCN checkpoint data");
    std::ostringstream hash;
    hash << "fnv1a64:" << std::hex << std::setw(16) << std::setfill('0') << reader.hash;
    model.info_.fingerprint = hash.str();
    return model;
}
double InferenceNetwork::predict(std::uint64_t board) const
{
    double value = 0;
    const unsigned(*patterns)[6] = info_.pattern_count == 8 ? patterns8x6 : patterns4x6;
    for (auto view : symmetries(board))
        for (unsigned p = 0; p < info_.pattern_count; ++p)
        {
            std::uint32_t index = 0;
            for (unsigned j = 0; j < 6; ++j)
                index |= ((view >> (4 * patterns[p][j])) & 15ull) << (4 * j);
            value += weights_[p * table_size + index];
        }
    if (!std::isfinite(value))
        throw std::runtime_error("nonfinite PCN prediction");
    return value;
}
} // namespace proof_cost
