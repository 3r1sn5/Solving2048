#include "pcn.h"
#include "proof_cost/goals.h"
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace solver2048
{
namespace
{
class PhysicsGame final : public Game
{
    Board opening_;

  public:
    explicit PhysicsGame(const std::array<unsigned, 16> &tiles) : opening_(boardFromTiles(tiles)) {}
    Board fixedOpening() const override
    {
        return opening_;
    }
    bool hasWinningTile(Board b, unsigned target) const override
    {
        return boardHasWinningTile(b, target);
    }
    std::vector<SlideResult> legalSlides(Board b) const override
    {
        return generateLegalSlides(b);
    }
    std::vector<PlacementResult> legalPlacements(Board b) const override
    {
        return generateLegalPlacements(b);
    }
    std::array<unsigned, 16> tileValues(Board b) const override
    {
        return boardTileValues(b);
    }
    double evaluateAfterstate(Board) const override
    {
        throw std::logic_error("main PCN mode must not query Q");
    }
};
} // namespace
PcnSupport::PcnSupport(const SolverConfig &config) : config_(config)
{
    if (config_.pcn_mode != PcnMode::Off)
        network_ = std::make_unique<proof_cost::InferenceNetwork>(
            proof_cost::InferenceNetwork::load(config_.pcn_path));
}
std::unique_ptr<Game> PcnSupport::makeGame(const std::array<unsigned, 16> &opening) const
{
    if (config_.pcn_mode == PcnMode::Main)
        return std::make_unique<PhysicsGame>(opening);
    return std::make_unique<GameApi>(config_.network, config_.model_path, opening);
}
void PcnSupport::attach(Solver &solver, const Game &game) const
{
    if (!network_)
        return;
    solver.setProofCostEvaluator(
        [this, game_ptr = &game](Board board)
        {
            if (game_ptr->hasWinningTile(board, config_.winning_tile))
                return 0.;
            return std::max(0., network_->predict(board.raw));
        },
        config_.pcn_mode == PcnMode::Main ? ProofCostOrdering::AllActions
                                          : ProofCostOrdering::RelativeQBand,
        config_.pcnRelativeQBand());
}
std::string PcnSupport::networkName() const
{
    return config_.pcn_mode == PcnMode::Main ? std::string("pcn-") + network_->info().architecture()
                                             : config_.network;
}
std::string PcnSupport::modelPath() const
{
    return config_.pcn_mode == PcnMode::Main ? network_->info().path.string() : config_.model_path;
}
void PcnSupport::annotate(SgfMetadata &metadata) const
{
    if (!network_)
        return;
    const auto &info = network_->info();
    metadata.pcn_mode = pcnModeName(config_.pcn_mode);
    metadata.pcn_path = info.path.string();
    metadata.pcn_architecture = info.architecture();
    metadata.pcn_training_goal = info.training_goal;
    metadata.pcn_fingerprint = info.fingerprint;
    metadata.pcn_q_band = config_.pcn_q_band;
    metadata.base_model_loaded = config_.pcn_mode != PcnMode::Main;
    metadata.network = networkName();
    metadata.model_path = modelPath();
    metadata.action_ordering =
        config_.pcn_mode == PcnMode::Main ? "pcn_all_actions" : "q_band_then_pcn";
}
void PcnSupport::printConfiguration(std::ostream &out) const
{
    out << "PCN mode: " << pcnModeName(config_.pcn_mode) << '\n';
    if (!network_)
        return;
    const auto &info = network_->info();
    std::ostringstream text;
    text << std::setprecision(17);
    text << "loaded PCN: " << info.path.string() << '\n'
         << "PCN architecture: " << info.architecture() << '\n'
         << "PCN training goal: " << proof_cost::training::goalName(info.training_goal) << '\n'
         << "PCN fingerprint: " << info.fingerprint << '\n'
         << "PCN Q band percent: " << config_.pcn_q_band << '\n'
         << "PCN Q band fraction: " << config_.pcnRelativeQBand() << '\n'
         << "base Q model loaded: " << (config_.pcn_mode == PcnMode::Main ? "false" : "true")
         << '\n';
    out << text.str();
}
void PcnSupport::printStatistics(const SearchStatistics &s, std::ostream &out) const
{
    if (!network_)
        return;
    out << "PCN evaluations: " << s.cost_evaluations << '\n'
        << "PCN candidate nodes: " << s.cost_eligible_nodes << '\n'
        << "PCN candidate actions: " << s.cost_candidate_actions << '\n'
        << "PCN reordered nodes: " << s.cost_reordered_nodes << '\n'
        << "PCN changed first nodes: " << s.cost_changed_first_nodes << '\n'
        << "base Q evaluations: " << s.base_value_evaluations << '\n';
}
} // namespace solver2048
