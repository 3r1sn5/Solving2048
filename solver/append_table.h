#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace solver2048 {

// Board encodings share many low bits. Mix before reducing to a bucket.
inline std::uint64_t mixTableHash(std::uint64_t h)
{
    h = (h ^ (h >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    h = (h ^ (h >> 27)) * UINT64_C(0x94d049bb133111eb);
    return h ^ (h >> 31);
}

// Append-only separate chaining. Each simultaneous caller owns its Cursor.
// Move, traversal for serialization, and destruction require quiescence.
template <class Key, class Value, class Hash = std::hash<Key>, class Equal = std::equal_to<Key>>
class AppendTable {
  public:
    // Stable entry handles let secondary indices reference the owning key/value
    // without making another copy. Fields used by Hash/Equal never change.
    struct Entry {
        Key key;
        [[no_unique_address]] Value value;
        Entry* next;
        template <class... Args>
        Entry(const Key& k, Entry* n, Args&&... args)
            : key(k), value(std::forward<Args>(args)...), next(n) {}
    };
  private:
    using Node = Entry;
    struct Block {
        std::array<std::optional<Node>, 256> nodes;
        unsigned used = 0;
        Block* next = nullptr;
    };
    struct Page {
        std::array<std::atomic<Node*>, 256> heads{};
    };
    struct State {
        explicit State(std::size_t buckets)
            : mask(buckets - 1), pages_count((buckets + 255) / 256),
              pages(new std::atomic<Page*>[pages_count] {}) {}
        ~State() {
            for (std::size_t i = 0; i < pages_count; ++i)
                delete pages[i].load();
            auto* block = blocks.load();
            while (block) {
                auto* next = block->next;
                delete block;
                block = next;
            }
        }
        const std::size_t mask, pages_count;
        std::unique_ptr<std::atomic<Page*>[]> pages;
        std::atomic<Block*> blocks{nullptr};
        std::atomic<std::size_t> size{0};
        const std::uint64_t generation = next_generation.fetch_add(1, std::memory_order_relaxed);
    };
    inline static std::atomic<std::uint64_t> next_generation{1};
    std::unique_ptr<State> state_;
    std::size_t bucket(const Key& key) const {
        return mixTableHash(Hash{}(key)) & state_->mask;
    }

  public:
    struct Cursor {
        Cursor() = default;
        Cursor(const Cursor&) = delete;
        Cursor& operator=(const Cursor&) = delete;
        Cursor(Cursor&& other) noexcept
            : block(std::exchange(other.block, nullptr)), generation(other.generation),
              lookups(other.lookups), comparisons(other.comparisons), retries(other.retries) {}

      private:
        friend class AppendTable;
        Block* block = nullptr;
        std::uint64_t generation = 0;

      public:
        std::uint64_t lookups = 0, comparisons = 0, retries = 0;
    };

    explicit AppendTable(std::size_t buckets = 1u << 23) {
        if (!buckets || (buckets & (buckets - 1)))
            throw std::invalid_argument("bucket count must be a power of two");
        state_ = std::make_unique<State>(buckets);
    }
    std::size_t size() const { return state_ ? state_->size.load(std::memory_order_relaxed) : 0; }
    bool empty() const { return size() == 0; }

    const Value* find(const Key& key, Cursor* metrics = nullptr) const {
        if (metrics)
            ++metrics->lookups;
        if (!state_)
            return nullptr;
        const auto i = bucket(key);
        const auto* page = state_->pages[i >> 8].load(std::memory_order_acquire);
        if (!page)
            return nullptr;
        for (auto* n = page->heads[i & 255].load(std::memory_order_acquire); n; n = n->next) {
            if (metrics)
                ++metrics->comparisons;
            if (Equal{}(n->key, key))
                return &n->value;
        }
        return nullptr;
    }

    template <class... Args>
    std::pair<Value*, bool> insert(Cursor& writer, const Key& key, Args&&... args) {
        const auto [entry, inserted] = insertEntry(writer, key, std::forward<Args>(args)...);
        return {&entry->value, inserted};
    }

    template <class... Args>
    std::pair<Entry*, bool> insertEntry(Cursor& writer, const Key& key, Args&&... args) {
        const auto i = bucket(key);
        auto& dir = state_->pages[i >> 8];
        auto* page = dir.load(std::memory_order_acquire);
        if (!page) {
            auto fresh = std::make_unique<Page>();
            if (dir.compare_exchange_strong(page, fresh.get(), std::memory_order_acq_rel))
                page = fresh.release();
        }
        auto& head = page->heads[i & 255];
        auto* observed = head.load(std::memory_order_acquire);
        Node* scanned = nullptr;
        Node* candidate = nullptr;
        for (;;) {
            for (auto* n = observed; n != scanned; n = n->next) {
                if (Equal{}(n->key, key)) {
                    if (candidate)
                        writer.block->nodes[writer.block->used].reset();
                    return {n, false};
                }
            }
            if (!candidate) {
                if (writer.generation != state_->generation || !writer.block ||
                    writer.block->used == writer.block->nodes.size()) {
                    auto block = std::make_unique<Block>();
                    block->next = state_->blocks.load(std::memory_order_relaxed);
                    while (!state_->blocks.compare_exchange_weak(block->next, block.get(),
                                                                 std::memory_order_release,
                                                                 std::memory_order_relaxed)) {
                    }
                    writer.block = block.release();
                    writer.generation = state_->generation;
                }
                candidate = &writer.block->nodes[writer.block->used].emplace(
                    key, observed, std::forward<Args>(args)...);
            }
            candidate->next = scanned = observed;
            if (head.compare_exchange_strong(observed, candidate, std::memory_order_acq_rel)) {
                ++writer.block->used;
                state_->size.fetch_add(1, std::memory_order_relaxed);
                return {candidate, true};
            }
            ++writer.retries;
        }
    }

    template <class F> void forEachQuiescent(F&& visit) {
        if (!state_)
            return;
        for (auto* b = state_->blocks.load(); b; b = b->next)
            for (unsigned i = 0; i < b->used; ++i) {
                auto& node = *b->nodes[i];
                visit(std::as_const(node.key), node.value);
            }
    }
    template <class F> void forEachQuiescent(F&& visit) const {
        if (!state_)
            return;
        for (const auto* b = state_->blocks.load(); b; b = b->next)
            for (unsigned i = 0; i < b->used; ++i) {
                const auto& node = *b->nodes[i];
                visit(node.key, node.value);
            }
    }
};

} // namespace solver2048
