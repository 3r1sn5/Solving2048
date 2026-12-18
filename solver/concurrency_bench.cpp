#include "search.h"
#include "rz_file.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <latch>
#include <numeric>
#include <random>
#include <sched.h>
#include <sstream>
#include <thread>
#include <sys/resource.h>

using namespace solver2048;
using Clock = std::chrono::steady_clock;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
std::uint64_t mix(std::uint64_t x) {
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
double cpuSeconds() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return u.ru_utime.tv_sec + u.ru_stime.tv_sec +
           (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
}
long peakRss() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return u.ru_maxrss;
}
std::vector<unsigned> parseList(const std::string& text) {
    std::vector<unsigned> result;
    std::stringstream in(text);
    for (std::string s; std::getline(in, s, ',');) result.push_back(std::stoul(s));
    require(!result.empty(), "empty list");
    return result;
}
struct Options {
    std::string suite = "tt";
    std::filesystem::path snapshot, output;
    std::vector<unsigned> threads{1, 2, 4, 8, 16, 20, 40}, cpus;
    unsigned repeats = 3, max_cells = 8, lanes = 64;
    std::uint64_t tt_entries = 262144, append_entries = 2097152;
    double seconds = 2;
};
struct alignas(128) Counts {
    std::uint64_t ops = 0, reads = 0, hits = 0, writes = 0, inserted = 0;
    std::uint64_t comparisons = 0, retries = 0, rejected = 0, probes = 0;
    std::exception_ptr error;
};
struct Measurement {
    Counts counts;
    double seconds, cpu;
};
// Thread creation, pinning and per-worker setup happen outside the timer.
// Each caller's finish function returns its private counters only once.
template<class Setup, class Work>
Measurement parallel(const Options& o, unsigned n, Setup setup, Work work) {
    std::latch ready(n), go(1);
    std::vector<Counts> counts(n);
    std::vector<std::thread> workers;
    Clock::time_point deadline;
    for (unsigned tid = 0; tid < n; ++tid) workers.emplace_back([&, tid] {
        bool announced = false;
        try {
            cpu_set_t affinity;
            CPU_ZERO(&affinity);
            CPU_SET(o.cpus[tid], &affinity);
            require(sched_setaffinity(0, sizeof(affinity), &affinity) == 0, "pin failed");
            auto state = setup(tid);
            ready.count_down();
            announced = true;
            go.wait();
            work(tid, state, deadline, counts[tid]);
        } catch (...) {
            counts[tid].error = std::current_exception();
            if (!announced) ready.count_down();
        }
    });
    ready.wait();
    const auto start = Clock::now();
    const auto cpu = cpuSeconds();
    deadline = start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(o.seconds));
    go.count_down();
    for (auto& t : workers) t.join();
    Measurement result{{}, elapsed(start), cpuSeconds() - cpu};
    for (const auto& c : counts) {
        if (c.error) std::rethrow_exception(c.error);
        result.counts.ops += c.ops;
        result.counts.reads += c.reads;
        result.counts.hits += c.hits;
        result.counts.writes += c.writes;
        result.counts.inserted += c.inserted;
        result.counts.comparisons += c.comparisons;
        result.counts.retries += c.retries;
        result.counts.rejected += c.rejected;
        result.counts.probes += c.probes;
    }
    return result;
}
template<class F> void timedLoop(Clock::time_point deadline, F operation) {
    do {
        for (unsigned batch = 0; batch < 128; ++batch) operation();
    } while (Clock::now() < deadline);
}
void emit(const std::string& name, unsigned threads, unsigned repeat,
          const Measurement& m, std::size_t entries, double setup = 0) {
    const auto& c = m.counts;
    std::cout << std::setprecision(12)
              << "{\"workload\":\"" << name << "\",\"threads\":" << threads
              << ",\"repeat\":" << repeat << ",\"seconds\":" << m.seconds
              << ",\"cpu_seconds\":" << m.cpu << ",\"operations\":" << c.ops
              << ",\"ops_per_second\":" << c.ops / m.seconds
              << ",\"reads\":" << c.reads << ",\"hits\":" << c.hits
              << ",\"writes\":" << c.writes << ",\"inserted\":" << c.inserted
              << ",\"comparisons\":" << c.comparisons << ",\"cas_retries\":" << c.retries
              << ",\"rejected\":" << c.rejected << ",\"tuple_probes\":" << c.probes
              << ",\"entries\":" << entries << ",\"setup_seconds\":" << setup
              << ",\"process_peak_rss_kib\":" << peakRss()
              << ",\"validation\":\"PASS\"}" << std::endl;
}

// Same fields as Solver::TranspositionEntry, using the actual production
// AppendTable implementation. These are complete-board TT keys, without DFS.
struct TTPayload {
    Outcome outcome = Outcome::Win;
    std::uint64_t source_trace_id = 0;
    std::size_t children_total = 0;
    std::optional<SearchAction> selected_action;
    std::optional<double> selected_action_value;
    std::uint8_t source_transform = 0;
    bool persistent = false;
};
using TT = AppendTable<std::uint64_t, TTPayload>;
TTPayload payload(std::uint64_t key, unsigned phase) {
    TTPayload v;
    v.source_trace_id = key ^ UINT64_C(0x2048204820482048);
    v.children_total = phase ? 8 : 4;
    if (!phase) { SearchAction a; a.direction = Direction::Left; v.selected_action = a; }
    return v;
}
void checkPayload(const TTPayload& v, std::uint64_t key, unsigned phase) {
    require(v.outcome == Outcome::Win &&
            v.source_trace_id == (key ^ UINT64_C(0x2048204820482048)) &&
            v.children_total == (phase ? 8u : 4u) &&
            bool(v.selected_action) == !phase &&
            (phase || v.selected_action->direction == Direction::Left), "wrong/torn TT payload");
}
std::uint64_t ttKey(std::uint64_t number) { return mix(number + 1); }
void runTT(const Options& o) {
    std::array<TT, 2> tables;
    for (unsigned p = 0; p < 2; ++p) {
        TT::Cursor c;
        for (std::uint64_t i = 0; i < o.tt_entries; ++i) {
            const auto key = ttKey(i);
            tables[p].insert(c, key, payload(key, p));
        }
    }
    for (unsigned rep = 1; rep <= o.repeats; ++rep) {
        auto order = o.threads;
        std::shuffle(order.begin(), order.end(), std::mt19937(2048 + rep));
        for (const auto n : order) for (const auto* name : {"tt_lookup", "tt_mixed_duplicates", "tt_hot_duplicates"}) {
            const std::string kind = name;
            const bool read_only = kind == "tt_lookup", hot = kind == "tt_hot_duplicates";
            struct State { std::array<TT::Cursor, 2> cursor; std::uint64_t rng; };
            auto m = parallel(o, n, [&](unsigned tid) { return State{{}, 2048 + tid}; },
                [&](unsigned, State& s, auto end, Counts& c) {
                    timedLoop(end, [&] {
                        s.rng = s.rng * UINT64_C(6364136223846793005) + 1442695040888963407ull;
                        const auto r = mix(s.rng);
                        const auto p = unsigned(r >> 63);
                        const auto key = ttKey((r >> 8) % (hot ? 32 : o.tt_entries));
                        if (!read_only && r % 10 == 0) {
                            auto [v, fresh] = tables[p].insert(s.cursor[p], key, payload(key, p));
                            checkPayload(*v, key, p);
                            require(!fresh, "unexpected TT duplicate insertion");
                            ++c.writes;
                        } else {
                            // Independent 10% miss stream, always outside the populated domain.
                            const bool miss = (r >> 4) % 10 == 0;
                            const auto query = miss ? ttKey(o.tt_entries + 1 + (r >> 20) % o.tt_entries) : key;
                            const auto* v = tables[p].find(query, &s.cursor[p]);
                            require(bool(v) == !miss, "TT hit/miss mismatch");
                            if (v) { checkPayload(*v, query, p); ++c.hits; }
                            ++c.reads;
                        }
                        ++c.ops;
                    });
                    for (const auto& cursor : s.cursor) { c.comparisons += cursor.comparisons; c.retries += cursor.retries; }
                });
            require(tables[0].size() == o.tt_entries && tables[1].size() == o.tt_entries, "TT changed during duplicates");
            emit(kind, n, rep, m, tables[0].size() + tables[1].size());
        }
        for (const auto n : order) {
            std::array<TT, 2> fresh;
            auto m = parallel(o, n, [](unsigned) { return std::array<TT::Cursor, 2>{}; },
                [&](unsigned tid, auto& cursors, auto, Counts& c) {
                    for (std::uint64_t i = tid; i < o.append_entries; i += n) {
                        const unsigned p = i & 1;
                        const auto key = ttKey(i);
                        auto [v, inserted] = fresh[p].insert(cursors[p], key, payload(key, p));
                        require(inserted, "lost unique TT insertion");
                        checkPayload(*v, key, p);
                        ++c.ops; ++c.writes; ++c.inserted;
                    }
                    for (const auto& cursor : cursors) c.retries += cursor.retries;
                });
            require(fresh[0].size() + fresh[1].size() == o.append_entries, "wrong unique TT size");
            std::size_t seen = 0;
            for (unsigned p = 0; p < 2; ++p) fresh[p].forEachQuiescent([&](auto key, const auto& v) {
                checkPayload(v, key, p); ++seen;
            });
            require(seen == o.append_entries, "TT traversal lost entries");
            emit("tt_append", n, rep, m, seen);
        }
    }
}

class TestGame final : public Game {
public:
    Board fixedOpening() const override { return {}; }
    bool hasWinningTile(Board b, unsigned t) const override { return boardHasWinningTile(b, t); }
    std::array<unsigned, 16> tileValues(Board b) const override { return boardTileValues(b); }
    std::vector<SlideResult> legalSlides(Board b) const override { return generateLegalSlides(b); }
    std::vector<PlacementResult> legalPlacements(Board b) const override { return generateLegalPlacements(b); }
    double evaluateAfterstate(Board) const override { return 0; }
};
struct Query { Board board; Phase phase; std::uint64_t expected = 0; };
std::uint64_t answer(const std::optional<RZoneMatch>& m) {
    return m ? (std::uint64_t(m->id) << 3) | m->transform : 0;
}
std::vector<Query> queries(const RZoneTable& table) {
    std::mt19937_64 rng(2048);
    auto randomBoard = [&] {
        Board b;
        for (unsigned i = 0; i < 16; ++i) b.raw |= (rng() % 5) << (4 * i);
        return b;
    };
    std::vector<Query> out;
    auto add = [&](Board b) { out.push_back({b, Phase::Player}); out.push_back({b, Phase::Environment}); };
    for (RZoneCertificateId id = 1; id <= table.size(); ++id) {
        const auto& c = *table.find(id);
        const auto mask = RZoneTable::maskedBoard(Board{UINT64_MAX}, c.mask);
        for (unsigned t = 0; t < 8; ++t)
            add(transformBoard(Board{c.masked_board | (randomBoard().raw & ~mask)}, t));
    }
    for (unsigned i = 0; i < 10000; ++i) add(randomBoard());
    std::shuffle(out.begin(), out.end(), rng);
    return out;
}
std::optional<RZoneCertificateId> publish(RZoneTable& view, const RZoneCertificate& c,
                                        unsigned transform = 0, RZoneCertificateId child = 0) {
    const auto b = transformBoard(Board{c.masked_board}, transform);
    if (c.kind == RZoneStepKind::Terminal) return view.createTerminal(b, c.phase);
    if (!child) child = c.child;
    if (c.kind == RZoneStepKind::FixedSlide)
        return view.liftFixedSlide(b, transformDirection(*c.slide, transform), child);
    if (c.kind == RZoneStepKind::UniversalPlacement) return view.liftUniversalPlacement(b, child);
    throw std::runtime_error("full-board fixture not supported by this <=8 benchmark");
}
void audit(RZoneTable& table, const std::filesystem::path& path, const std::vector<Query>& probes,
           unsigned max_cells) {
    RzFile::save(path, table);
    TestGame game;
    RZoneTable oracle(game, 32, max_cells, RZoneLookupPolicy::RadixTree, true);
    RzFile::load(path, oracle); // Independently validates all serialized local proof obligations.
    require(oracle.size() == table.size(), "RZ snapshot lost certificates");
    for (std::size_t i = 0; i < probes.size(); i += std::max<std::size_t>(1, probes.size() / 4096)) {
        const auto& q = probes[i];
        require(answer(table.lookup(q.board, q.phase)) == answer(oracle.lookup(q.board, q.phase)),
                "RZ post-join ID/transform differs from radix");
    }
}
void runRZ(const Options& o) {
    TestGame game;
    RZoneTable owner(game, 32, o.max_cells, RZoneLookupPolicy::NTuple, true);
    const auto start = Clock::now();
    RzFile::load(o.snapshot, owner);
    const auto setup = elapsed(start);
    const auto source_count = owner.size();
    std::vector<RZoneCertificate> tasks;
    // Use real, valid proof constructors; warm any newly minimized roots before
    // timing so the mixed workload measures duplicate lifting, not hidden growth.
    for (RZoneCertificateId id = 1; id <= source_count; ++id) {
        const auto c = *owner.find(id);
        if (RZoneTable::countCells(c.mask) <= o.max_cells && publish(owner, c)) tasks.push_back(c);
    }
    require(!tasks.empty(), "no publishable RZ fixture");
    auto probes = queries(owner);
    const auto fixture = o.output / "rz_warmed.rz";
    RzFile::save(fixture, owner);
    RZoneTable oracle(game, 32, o.max_cells, RZoneLookupPolicy::RadixTree, true);
    RzFile::load(fixture, oracle);
    for (auto& q : probes) {
        q.expected = answer(oracle.lookup(q.board, q.phase));
        const auto actual = answer(owner.lookup(q.board, q.phase));
        if (actual != q.expected) {
            std::cerr << "fixture board=" << std::hex << q.board.raw << std::dec
                      << " phase=" << unsigned(q.phase) << " expected=" << q.expected
                      << " actual=" << actual << std::endl;
            throw std::runtime_error("RZ fixture differs from radix");
        }
    }
    const auto expected_size = owner.size();
    std::cerr << "RZ fixture queries=" << probes.size() << " lift_tasks=" << tasks.size()
              << " certificates=" << expected_size << " load_seconds=" << setup << std::endl;
    for (unsigned rep = 1; rep <= o.repeats; ++rep) {
        auto order = o.threads;
        std::shuffle(order.begin(), order.end(), std::mt19937(4096 + rep));
        for (const auto n : order) for (const auto* name : {"rz_lookup", "rz_mixed_lift", "rz_hot_publish"}) {
            const std::string kind = name;
            const bool hot = kind == "rz_hot_publish", mixed = kind == "rz_mixed_lift";
            struct State {
                TestGame game;
                RZoneTable view;
                std::uint64_t rng;
                State(RZoneTable& owner, unsigned tid) : view(owner.workerView(game)), rng(2048 + tid) {}
            };
            auto m = parallel(o, n, [&](unsigned tid) { return std::make_unique<State>(owner, tid); },
                [&](unsigned, auto& state, auto end, Counts& c) {
                    auto& s = *state;
                    timedLoop(end, [&] {
                        s.rng = s.rng * UINT64_C(6364136223846793005) + 1442695040888963407ull;
                        const auto r = mix(s.rng);
                        if (hot || (mixed && r % 10 == 0)) {
                            const auto& task = tasks[r % (hot ? std::min<std::size_t>(8, tasks.size()) : tasks.size())];
                            require(bool(publish(s.view, task)), "RZ warmed publication failed");
                            ++c.writes;
                        } else {
                            const auto& q = probes[r % probes.size()];
                            const auto result = answer(s.view.lookup(q.board, q.phase));
                            require(result == q.expected, "RZ concurrent ID/transform mismatch");
                            ++c.reads;
                            if (result) ++c.hits;
                        }
                        ++c.ops;
                    });
                    c.probes = s.view.statistics().lookup_masks_tested;
                    c.inserted = s.view.statistics().patterns_stored;
                });
            require(owner.size() == expected_size && !m.counts.inserted, "duplicate RZ workload grew");
            emit(kind, n, rep, m, owner.size(), setup);
        }
    }
    audit(owner, o.output / "rz_after.rz", probes, o.max_cells);
}

std::vector<std::uint64_t> proofIdentities(const RZoneTable& table) {
    std::vector<std::uint64_t> by_id(table.size() + 1);
    for (RZoneCertificateId id = 1; id <= table.size(); ++id) {
        const auto& c = *table.find(id);
        require(c.child < id, "non-topological RZ publication");
        auto hash = mix(c.masked_board) ^ mix(c.mask) ^ mix(unsigned(c.phase) + 20) ^ mix(unsigned(c.kind) + 40);
        hash ^= mix(c.slide ? unsigned(*c.slide) + 60 : 70) ^ mix(c.terminal_position + 80);
        hash ^= mix(c.depth + 100) ^ mix(by_id[c.child]);
        by_id[id] = mix(hash);
    }
    by_id.erase(by_id.begin());
    std::sort(by_id.begin(), by_id.end());
    return by_id;
}
void runRZGrowth(const Options& o) {
    TestGame game;
    RZoneTable source(game, 32, 8, RZoneLookupPolicy::RadixTree, true);
    RzFile::load(o.snapshot, source);
    std::vector<RZoneCertificate> records;
    for (RZoneCertificateId id = 1; id <= source.size(); ++id) records.push_back(*source.find(id));
    auto probes = queries(source);
    std::vector<std::uint64_t> expected;
    for (unsigned rep = 1; rep <= o.repeats; ++rep) {
        auto order = o.threads;
        std::shuffle(order.begin(), order.end(), std::mt19937(8192 + rep));
        for (const auto n : order) {
            const auto start = Clock::now();
            RZoneTable owner(game, 32, o.max_cells, RZoneLookupPolicy::NTuple, true);
            { auto warm = owner.workerView(game); } // Allocate full bitmap outside timer.
            const auto setup = elapsed(start);
            struct State {
                TestGame game;
                RZoneTable view;
                std::vector<RZoneCertificateId> ids;
                State(RZoneTable& owner, std::size_t size) : view(owner.workerView(game)), ids(size + 1) {}
            };
            auto m = parallel(o, n, [&](unsigned) { return std::make_unique<State>(owner, records.size()); },
                [&](unsigned tid, auto& state, auto, Counts& c) {
                    auto& s = *state;
                    for (unsigned lane = tid; lane < o.lanes; lane += n) {
                        std::fill(s.ids.begin(), s.ids.end(), 0);
                        for (const auto& record : records) {
                            ++c.ops;
                            if ((record.child && !s.ids[record.child]) ||
                                RZoneTable::countCells(record.mask) > o.max_cells) { ++c.rejected; continue; }
                            const auto id = publish(s.view, record, lane % 8, s.ids[record.child]);
                            ++c.writes;
                            if (id) s.ids[record.id] = *id;
                            else ++c.rejected;
                        }
                    }
                    c.inserted = s.view.statistics().patterns_stored;
                });
            const auto identities = proofIdentities(owner);
            if (expected.empty()) expected = identities;
            require(expected == identities, "RZ growth differs across thread counts");
            require(m.counts.inserted == owner.size(), "RZ insertion counters disagree");
            const auto path = o.output / ("rz_growth_" + std::to_string(n) + "_" + std::to_string(rep) + ".rz");
            audit(owner, path, probes, o.max_cells);
            emit("rz_growth", n, rep, m, owner.size(), setup);
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        Options o;
        for (int i = 1; i < argc; ++i) {
            const std::string key = argv[i];
            require(i + 1 < argc, "missing option value");
            const std::string value = argv[++i];
            if (key == "--suite") o.suite = value;
            else if (key == "--snapshot") o.snapshot = value;
            else if (key == "--output") o.output = value;
            else if (key == "--threads") o.threads = parseList(value);
            else if (key == "--cpus") o.cpus = parseList(value);
            else if (key == "--repeats") o.repeats = std::stoul(value);
            else if (key == "--seconds") o.seconds = std::stod(value);
            else if (key == "--tt-entries") o.tt_entries = std::stoull(value);
            else if (key == "--append-entries") o.append_entries = std::stoull(value);
            else if (key == "--max-cells") o.max_cells = std::stoul(value);
            else if (key == "--lanes") o.lanes = std::stoul(value);
            else throw std::runtime_error("unknown option: " + key);
        }
        require(o.repeats && o.seconds > 0 && o.tt_entries && o.append_entries && o.lanes,
                "counts and duration must be positive");
        require(o.max_cells > 0 && o.max_cells <= 8, "max-cells must be in 1..8");
        for (auto n : o.threads) require(n && n <= o.cpus.size(), "not enough CPU assignments");
        if (o.suite == "tt") runTT(o);
        else {
            require(!o.output.empty(), "RZ needs --output");
            std::filesystem::create_directories(o.output);
            if (o.suite == "rz") runRZ(o);
            else if (o.suite == "rz-growth") runRZGrowth(o);
            else throw std::runtime_error("unknown suite");
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "benchmark FAILED: " << e.what() << std::endl;
        return 1;
    }
}
