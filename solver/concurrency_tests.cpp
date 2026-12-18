#include "search.h"
#include "rz_file.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>

using namespace solver2048;

namespace {
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
struct Gate {
    std::atomic<unsigned> count{0};
    void wait(unsigned parties) {
        count.fetch_add(1);
        while (count.load() < parties)
            std::this_thread::yield();
    }
};
struct Payload {
    std::uint64_t key, check;
    Payload(std::uint64_t k, Gate* gate, unsigned workers) : key(k), check(~k) {
        // All builders have scanned the same empty bucket before publication.
        if (gate)
            gate->wait(workers);
    }
};
void testTT() {
    constexpr unsigned writers = 8, keys = 512;
    AppendTable<std::uint64_t, Payload> table(1);
    Gate constructing, start;
    std::atomic<unsigned> done{0}, unique{0};
    std::array<decltype(table)::Cursor, writers> cursors;
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < writers; ++i)
        threads.emplace_back([&, i] {
            auto& cursor = cursors[i];
            start.wait(writers + 1);
            auto insert = [&](unsigned key, Gate* gate) {
                auto [v, fresh] = table.insert(cursor, key, key, gate, writers);
                require(v->key == key && v->check == ~v->key, "torn insertion");
                if (fresh)
                    ++unique;
            };
            insert(0, &constructing);
            for (unsigned j = 0; j < keys; ++j)
                insert(1 + (j + 37 * i) % keys, nullptr);
            ++done;
        });
    start.wait(writers + 1);
    decltype(table)::Cursor reader;
    unsigned rounds = 0;
    do {
        for (unsigned key = 0; key <= keys; ++key)
            if (const auto* v = table.find(key, &reader))
                require(v->key == key && v->check == ~v->key,
                        "reader observed a wrong key or partial payload");
        ++rounds;
    } while (done.load() != writers);
    for (auto& t : threads)
        t.join();
    std::uint64_t retries = 0;
    for (const auto& cursor : cursors)
        retries += cursor.retries;
    require(retries >= writers - 1 && unique == keys + 1 && table.size() == keys + 1,
            "duplicate or missing TT entry");
    for (unsigned key = 0; key <= keys; ++key)
        require(table.find(key) != nullptr, "lost collision");
    std::cout << "TT keys=" << table.size() << " buckets=1 CAS_retries=" << retries
              << " reader_passes=" << rounds << " comparisons=" << reader.comparisons
              << " lookups=" << reader.lookups << '\n';
}

class TestGame final : public Game {
  public:
    Board fixedOpening() const override { return {}; }
    bool hasWinningTile(Board b, unsigned t) const override { return boardHasWinningTile(b, t); }
    std::array<unsigned, 16> tileValues(Board b) const override { return boardTileValues(b); }
    std::vector<SlideResult> legalSlides(Board b) const override { return generateLegalSlides(b); }
    std::vector<PlacementResult> legalPlacements(Board b) const override {
        return generateLegalPlacements(b);
    }
    double evaluateAfterstate(Board) const override { return 0; }
};
void testRZ(const std::filesystem::path& snapshot) {
    constexpr unsigned writers = 8, ranks = 11;
    TestGame game;
    RZoneTable owner(game, 2, 3, RZoneLookupPolicy::NTuple, true);
    std::array<Gate, ranks> stages;
    Gate ready;
    std::atomic<unsigned> done{0};
    std::vector<std::thread> threads;
    auto board = [](unsigned pos, unsigned rank) { return Board{std::uint64_t(rank) << (4 * pos)}; };
    auto check_hit = [&](RZoneTable& view, Board b, Phase phase, const RZoneMatch& hit) {
        const auto* cert = view.find(hit.id);
        require(cert && cert->phase == phase && cert->validated && hit.transform < 8,
                "incomplete RZ witness");
        require(RZoneTable::maskedBoard(transformBoard(b, hit.transform), cert->mask) ==
                    cert->masked_board,
                "wrong RZ lookup transform");
    };
    for (unsigned i = 0; i < writers; ++i)
        threads.emplace_back([&, i] {
            TestGame local_game;
            auto view = owner.workerView(local_game);
            ready.wait(writers + 1);
            for (unsigned r = 0; r < ranks; ++r) {
                stages[r].wait(writers);
                // Race the exact same certificate, then distinct bits/placements
                // in the same word and equivalent orientations at the same address.
                for (auto phase : {Phase::Player, Phase::Environment}) {
                    require(view.createTerminal(board(0, r + 1), phase).has_value(),
                            "no duplicate certificate");
                    for (unsigned k = 0; k < 16; ++k) {
                        const auto b = board((k + 3 * i) % 16, 1 + (r + i) % ranks);
                        require(view.createTerminal(b, phase).has_value(), "no terminal");
                        auto hit = view.lookup(b, phase);
                        require(bool(hit), "published bit lost");
                        check_hit(view, b, phase, *hit);
                    }
                }
            }
            ++done;
        });
    auto reader = owner.workerView(game);
    ready.wait(writers + 1);
    do {
        for (unsigned r = 1; r <= ranks; ++r)
            for (unsigned p = 0; p < 16; ++p)
                for (auto phase : {Phase::Player, Phase::Environment})
                    if (auto hit = reader.lookup(board(p, r), phase))
                        check_hit(reader, board(p, r), phase, *hit);
    } while (done.load() != writers);
    for (auto& t : threads)
        t.join();
    require(owner.size() == 2 * 16 * ranks, "duplicate or missing RZ identity");
    RzFile::save(snapshot, owner);
    RZoneTable oracle(game, 2, 3, RZoneLookupPolicy::RadixTree, true);
    RzFile::load(snapshot, oracle);
    for (unsigned r = 1; r <= ranks; ++r)
        for (unsigned p = 0; p < 16; ++p)
            for (auto phase : {Phase::Player, Phase::Environment}) {
                const auto a = owner.lookup(board(p, r), phase), b = oracle.lookup(board(p, r), phase);
                require(a && b && a->id == b->id && a->transform == b->transform,
                        "RZ best witness differs from radix oracle");
            }
    std::cout << "RZ certificates=" << owner.size() << " exact-ID/transform checks=" << 2 * 16 * ranks
              << '\n';
}
} // namespace

int main() {
    const auto path =
        std::filesystem::temp_directory_path() /
        ("solver-race-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
         ".rz");
    try {
        testTT();
        testRZ(path);
        std::filesystem::remove(path);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        std::filesystem::remove(path);
        return 1;
    }
}
