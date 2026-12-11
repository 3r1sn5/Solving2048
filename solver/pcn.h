#pragma once
#include "config.h"
#include "sgf.h"
#include "proof_cost/inference.h"
#include <memory>
#include <ostream>

namespace solver2048
{
// One immutable model per process/run, shared by all openings in a batch.
class PcnSupport
{
  public:
    explicit PcnSupport(const SolverConfig &config);
    std::unique_ptr<Game> makeGame(const std::array<unsigned, 16> &opening) const;
    void attach(Solver &solver, const Game &game) const;
    void annotate(SgfMetadata &metadata) const;
    void printConfiguration(std::ostream &out) const;
    void printStatistics(const SearchStatistics &stats, std::ostream &out) const;
    std::string networkName() const;
    std::string modelPath() const;

  private:
    SolverConfig config_;
    std::unique_ptr<proof_cost::InferenceNetwork> network_;
};
} // namespace solver2048
