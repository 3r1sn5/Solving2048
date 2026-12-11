#include "proof_cost/log_delta_update.h"
#include <iostream>
namespace ld = proof_cost::log_delta;
void near(double a, double b, double tolerance = 1e-4)
{
    if (!std::isfinite(a) || std::abs(a - b) > tolerance)
        throw std::runtime_error("mismatch");
}
int main()
try
{
    proof_cost::Network net(std::log(100.));
    const auto f = proof_cost::Network::features(0x11);
    const double old = net.predict(f), target = std::log(10000.);
    const double result = ld::apply(net, f, target, .01);
    near(result, old + .01 * (target - old), 1e-6);
    if (std::abs(result - std::log(.99 * std::exp(old) + .01 * std::exp(target))) < .1)
        throw std::runtime_error("still using raw-cost EMA");
    near(ld::apply(net, f, 600, 1), 600, 1e-4);
    if (net.predict(f) <= 512)
        throw std::runtime_error("hidden output cap");
    const auto symmetric = proof_cost::Network::features(0);
    const auto before = net.predict(symmetric);
    near(ld::apply(net, symmetric, 10, .1), before + .1 * (10 - before));
    const auto unchanged = net.predict(f);
    near(ld::apply(net, f, 123, 0), unchanged);
    for (double bad : {-.1, 1.1, std::numeric_limits<double>::infinity()})
    {
        bool rejected = false;
        try
        {
            ld::apply(net, f, 10, bad);
        }
        catch (const std::invalid_argument &)
        {
            rejected = true;
        }
        if (!rejected)
            throw std::runtime_error("invalid alpha accepted");
    }
    std::cout << "PASS: direct log delta, distinction from raw EMA, multiplicities, alpha "
                 "endpoints, uncapped output above512, invalid rates\n";
}
catch (const std::exception &e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
