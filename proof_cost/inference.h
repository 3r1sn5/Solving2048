#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace proof_cost
{
struct InferenceInfo
{
    std::filesystem::path path;
    unsigned training_goal = 0, pattern_count = 0;
    std::uint32_t parameter_count = 0;
    std::string fingerprint;
    const char *architecture() const
    {
        return pattern_count == 8 ? "8x6" : "4x6";
    }
};
// Read-only, runtime-dispatched loader for existing PCLN0001 checkpoints.
class InferenceNetwork
{
  public:
    static InferenceNetwork load(const std::filesystem::path &path);
    InferenceNetwork(InferenceNetwork &&) = default;
    InferenceNetwork &operator=(InferenceNetwork &&) = default;
    InferenceNetwork(const InferenceNetwork &) = delete;
    InferenceNetwork &operator=(const InferenceNetwork &) = delete;
    const InferenceInfo &info() const
    {
        return info_;
    }
    double predict(std::uint64_t board) const;

  private:
    InferenceNetwork() = default;
    InferenceInfo info_;
    std::vector<float> weights_;
};
} // namespace proof_cost
