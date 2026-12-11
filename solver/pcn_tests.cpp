#include "pcn_tests.h"
#include "pcn.h"
#include "proof_cost/inference.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace solver2048
{
namespace
{
void expect(bool yes, const char *message)
{
    if (!yes)
        throw std::runtime_error(message);
}
template <class F> void rejects(F f)
{
    bool rejected = false;
    try
    {
        f();
    }
    catch (const std::exception &)
    {
        rejected = true;
    }
    expect(rejected, "invalid PCN checkpoint was accepted");
}
void integer(std::ostream &out, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        out.put(static_cast<char>((n >> (8 * i)) & 255));
}
void number(std::ostream &out, float f)
{
    std::uint32_t n;
    std::memcpy(&n, &f, 4);
    integer(out, n);
}
void fixture(const std::filesystem::path &path, unsigned patterns, unsigned goal, float initial,
             const std::vector<std::pair<std::uint32_t, float>> &entries = {})
{
    std::ofstream out(path, std::ios::binary);
    out.write("PCLN0001", 8);
    integer(out, goal);
    integer(out, patterns * (1u << 24));
    number(out, initial);
    integer(out, entries.size());
    for (auto [index, value] : entries)
    {
        integer(out, index);
        number(out, value);
    }
    if (!out)
        throw std::runtime_error("cannot write PCN fixture");
}
struct TempDirectory
{
    std::filesystem::path path;
    TempDirectory()
    {
        static unsigned sequence = 0;
        path = std::filesystem::temp_directory_path() /
               ("pcn-solver-test-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(++sequence));
        std::filesystem::create_directory(path);
    }
    ~TempDirectory()
    {
        std::error_code error;
        for (const auto &file : std::filesystem::directory_iterator(path))
            std::filesystem::remove(file.path(), error);
        std::filesystem::remove(path, error);
    }
};
} // namespace
void testRuntimePcn()
{
    TempDirectory scratch;
    const auto path = scratch.path / "model.pcn";
    for (unsigned patterns : {4u, 8u})
    {
        fixture(path, patterns, 512, .25f, {{0, 1.25f}});
        auto net = proof_cost::InferenceNetwork::load(path);
        expect(net.info().pattern_count == patterns && net.info().training_goal == 512,
               "runtime PCN metadata mismatch");
        expect(net.predict(0) == 8 * patterns * .25 + 8,
               "runtime sparse/repeated-feature evaluation mismatch");
        expect(net.info().fingerprint.rfind("fnv1a64:", 0) == 0, "missing model fingerprint");
    }
    fixture(path, 3, 32, 1);
    rejects([&] { proof_cost::InferenceNetwork::load(path); });
    fixture(path, 4, 0, 1);
    rejects([&] { proof_cost::InferenceNetwork::load(path); });
    fixture(path, 4, 32, std::numeric_limits<float>::quiet_NaN());
    rejects([&] { proof_cost::InferenceNetwork::load(path); });
    fixture(path, 4, 32, 1, {{1, 2}, {1, 3}});
    rejects([&] { proof_cost::InferenceNetwork::load(path); });
    fixture(path, 4, 32, 1, {{4u * (1u << 24), 2}});
    rejects([&] { proof_cost::InferenceNetwork::load(path); });
    fixture(path, 4, 32, 1);
    {
        std::ofstream extra(path, std::ios::binary | std::ios::app);
        extra.put('x');
    }
    rejects([&] { proof_cost::InferenceNetwork::load(path); });
    {
        std::ofstream invalid(path, std::ios::binary | std::ios::trunc);
        invalid << "not-a-pcn";
    }
    rejects([&] { proof_cost::InferenceNetwork::load(path); });
    rejects([&] { proof_cost::InferenceNetwork::load(scratch.path / "missing"); });
}
void testPcnSolverSession()
{
    TempDirectory scratch;
    const auto path = scratch.path / "large-cost.pcn";
    for (unsigned patterns : {4u, 8u})
    {
        fixture(path, patterns, 2048, 32.f);
        {
            auto model = proof_cost::InferenceNetwork::load(path);
            expect(model.predict(0x11) > 512, "inference unexpectedly clips high log costs");
        }
        SolverConfig config;
        config.pcn_mode = PcnMode::Main;
        config.pcn_path = path;
        config.winning_tile = 32;
        config.opening[0] = config.opening[1] = 16;
        PcnSupport pcn(config);
        auto game = pcn.makeGame(config.opening);
        rejects([&] { game->evaluateAfterstate(game->fixedOpening()); });
        SolverOptions options;
        options.winning_tile = 32;
        options.use_transposition_table = false;
        options.rzone_mode = RZoneMode::Disabled;
        Solver solver(*game, options);
        pcn.attach(solver, *game);
        const auto result = solver.solve();
        expect(result.outcome == Outcome::Win && result.statistics.combinedNodes() == 2,
               "main PCN must use actual solving target for exact terminal cost");
        expect(result.statistics.base_value_evaluations == 0 &&
                   result.statistics.cost_evaluations > 0,
               "main PCN queried Q or failed to rank actions");
        SgfMetadata metadata;
        metadata.winning_tile = 32;
        metadata.opening = config.opening;
        metadata.statistics = result.statistics;
        pcn.annotate(metadata);
        expect(metadata.pcn_training_goal == 2048 && !metadata.base_model_loaded,
               "cross-target PCN metadata lost");
        const auto sgf = scratch.path / "proof.sgf";
        SgfWriter::write(sgf, result, metadata);
        std::ifstream in(sgf);
        std::string text((std::istreambuf_iterator<char>(in)), {});
        expect(text.find("pcn_mode = main") != std::string::npos &&
                   text.find("pcn_q_band_percent = 10") != std::string::npos &&
                   text.find("base_model_loaded = 0") != std::string::npos,
               "missing SGF PCN configuration");
    }
    SolverConfig off;
    off.pcn_path = scratch.path / "unused-missing.pcn";
    PcnSupport ignored(off); // off never opens even a configured PCN path.
}
} // namespace solver2048
