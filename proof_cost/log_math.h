#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace proof_cost
{
// ln(exp(a) + exp(b)), without expanding large costs into floating point.
inline double logAdd(double a, double b)
{
    if (!std::isfinite(a) || !std::isfinite(b))
        throw std::invalid_argument("nonfinite log cost");
    return std::max(a, b) + std::log1p(std::exp(std::min(a, b) - std::max(a, b)));
}
} // namespace proof_cost
