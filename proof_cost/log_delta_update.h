#pragma once
#include "proof_cost/network.h"

namespace proof_cost::log_delta
{
// Maintained Sampled TD update: move the prediction toward the target in log space.
inline double apply(Network &network, const Network::Features &features, double target,
                    double alpha)
{
    if (!std::isfinite(target) || !std::isfinite(alpha) || alpha < 0 || alpha > 1)
        throw std::invalid_argument("invalid log-delta target/rate");
    const double old = network.predict(features);
    if (!std::isfinite(old))
        throw std::runtime_error("nonfinite log prediction");
    return network.moveOutput(features, alpha * (target - old));
}
} // namespace proof_cost::log_delta
