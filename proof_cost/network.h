#pragma once
#include <cmath>
#include "features.h"
#include "patterns.h"
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace proof_cost
{
// Own parameter storage; never touches TDL2048's process-global base weights.
// Default: original4x6/khyeh. Isolated 8x6 builds opt in at compile time.
// Both use eight D4 views; checkpoint parameter_count rejects cross-architecture loads.
class Network
{
  public:
    static constexpr std::uint32_t table_size = 1u << 24;
#ifdef PROOF_COST_8X6
    static constexpr unsigned pattern_count = 8;
    static constexpr const char *base_network = "8x6patt";
    static constexpr const auto &patterns = patterns8x6;
#else
    static constexpr unsigned pattern_count = 4;
    static constexpr const char *base_network = "4x6patt";
    static constexpr const auto &patterns = patterns4x6;
#endif
    static constexpr unsigned feature_count = 8 * pattern_count;
    static constexpr std::uint32_t parameter_count = pattern_count * table_size;
    using Features = std::array<std::uint32_t, feature_count>;
    static Features features(std::uint64_t raw)
    {
        Features ids{};
        unsigned k = 0;
        for (const auto view : symmetries(raw))
            for (unsigned p = 0; p < pattern_count; ++p)
            {
                std::uint32_t index = 0;
                for (unsigned j = 0; j < 6; ++j)
                    index |= ((view >> (4 * patterns[p][j])) & 15ull) << (4 * j);
                ids[k++] = p * table_size + index;
            }
        return ids;
    }
    explicit Network(double initial_log_cost = 0)
        : initial_(static_cast<float>(initial_log_cost / feature_count)),
          weights_(parameter_count, initial_)
    {
        if (!std::isfinite(initial_log_cost) || !std::isfinite(initial_))
            throw std::invalid_argument("invalid initialization");
    }
    double predict(const Features &f) const
    {
        double result = 0;
        for (auto id : f)
            result += weights_.at(id);
        return result;
    }
    double predict(std::uint64_t raw) const
    {
        return predict(features(raw));
    }
    // Adjust the output for Sampled TD, accounting for shared-feature multiplicity.
    double moveOutput(const Features &f, double delta)
    {
        if (!std::isfinite(delta))
            throw std::invalid_argument("nonfinite output delta");
        auto ids = f;
        std::sort(ids.begin(), ids.end());
        unsigned denominator = 0;
        for (unsigned i = 0; i < feature_count;)
        {
            unsigned end = i + 1;
            while (end < feature_count && ids[end] == ids[i])
                ++end;
            denominator += (end - i) * (end - i);
            i = end;
        }
        for (unsigned i = 0; i < feature_count;)
        {
            unsigned end = i + 1;
            while (end < feature_count && ids[end] == ids[i])
                ++end;
            weights_[ids[i]] += static_cast<float>((end - i) * delta / denominator);
            i = end;
        }
        const double result = predict(f);
        if (!std::isfinite(result))
            throw std::runtime_error("nonfinite network output");
        return result;
    }
    // Compact sparse checkpoint of deviations from initial value. This is a
    // distinct, versioned cost format; it is NOT a pretrained TDL2048 .w file.
    void save(const std::string &path, unsigned target) const
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            throw std::runtime_error("checkpoint open failed");
        out.write("PCLN0001", 8);
        put(out, std::uint32_t(target));
        put(out, parameter_count);
        putFloat(out, initial_);
        std::uint32_t count = 0;
        for (float w : weights_)
            if (w != initial_)
                ++count;
        put(out, count);
        for (std::uint32_t i = 0; i < parameter_count; ++i)
            if (weights_[i] != initial_)
            {
                put(out, i);
                putFloat(out, weights_[i]);
            }
        out.flush();
        if (!out)
            throw std::runtime_error("checkpoint write failed");
    }
    static Network load(const std::string &path, unsigned expected_target)
    {
        std::ifstream in(path, std::ios::binary);
        char magic[8];
        in.read(magic, 8);
        if (!in || std::memcmp(magic, "PCLN0001", 8))
            throw std::runtime_error("bad cost checkpoint magic");
        const auto target = get(in), size = get(in);
        if (target != expected_target || size != parameter_count)
            throw std::runtime_error("checkpoint target/architecture mismatch");
        const auto initial = getFloat(in);
        const auto count = get(in);
        if (!std::isfinite(initial) || count > parameter_count)
            throw std::runtime_error("bad checkpoint header");
        Network result(double(initial) * feature_count);
        std::uint32_t previous = 0;
        for (std::uint32_t n = 0; n < count; ++n)
        {
            const auto i = get(in);
            const auto w = getFloat(in);
            if (i >= parameter_count || (n && i <= previous) || !std::isfinite(w))
                throw std::runtime_error("bad checkpoint parameter");
            result.weights_[i] = w;
            previous = i;
        }
        if (in.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("checkpoint trailing bytes");
        return result;
    }

  private:
    float initial_;
    std::vector<float> weights_;
    static void put(std::ostream &out, std::uint32_t n)
    {
        for (unsigned i = 0; i < 4; ++i)
            out.put(char(n >> (i * 8)));
    }
    static std::uint32_t get(std::istream &in)
    {
        std::uint32_t n = 0;
        for (unsigned i = 0; i < 4; ++i)
        {
            int c = in.get();
            if (c < 0)
                throw std::runtime_error("truncated checkpoint");
            n |= std::uint32_t(c) << (8 * i);
        }
        return n;
    }
    static void putFloat(std::ostream &out, float w)
    {
        std::uint32_t bits;
        std::memcpy(&bits, &w, 4);
        put(out, bits);
    }
    static float getFloat(std::istream &in)
    {
        auto bits = get(in);
        float w;
        std::memcpy(&w, &bits, 4);
        return w;
    }
};
} // namespace proof_cost
