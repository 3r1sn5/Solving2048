#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>

namespace solver2048 {

// Append-only ID -> stable, non-owning pointer. The 10/10/12-bit radix covers
// every uint32 ID without allocating storage for absent pages. Slot zero is
// reserved. A slot is installed once; readers may retain pointers until all
// workers stop. Destruction requires quiescence and does not delete T objects.
template<class T>
class PagedDirectory {
    struct Page {
        std::array<std::atomic<T*>, 4096> slots{};
    };
    struct Group {
        std::array<std::atomic<Page*>, 1024> pages{};
    };
    std::array<std::atomic<Group*>, 1024> groups_{};

    template<class U> static U* getOrCreate(std::atomic<U*>& slot) {
        auto* value = slot.load(std::memory_order_acquire);
        if (!value) {
            auto fresh = std::make_unique<U>();
            if (slot.compare_exchange_strong(value, fresh.get(), std::memory_order_acq_rel))
                value = fresh.release();
        }
        return value;
    }

public:
    PagedDirectory() = default;
    PagedDirectory(const PagedDirectory&) = delete;
    PagedDirectory& operator=(const PagedDirectory&) = delete;

    ~PagedDirectory() {
        for (auto& slot : groups_) {
            auto* group = slot.load(std::memory_order_relaxed);
            if (!group) continue;
            for (auto& page : group->pages) delete page.load(std::memory_order_relaxed);
            delete group;
        }
    }

    T* find(std::uint32_t id) const {
        if (!id) return nullptr;
        const auto* group = groups_[id >> 22].load(std::memory_order_acquire);
        if (!group) return nullptr;
        const auto* page = group->pages[(id >> 12) & 1023].load(std::memory_order_acquire);
        return page ? page->slots[id & 4095].load(std::memory_order_acquire) : nullptr;
    }

    // Return the winning pointer, which can differ from desired. Helpers can
    // finish publishing that winner before trying their own record at a new ID.
    T* install(std::uint32_t id, T* desired) {
        if (!id || !desired) throw std::invalid_argument("directory needs a nonzero ID and pointer");
        auto* group = getOrCreate(groups_[id >> 22]);
        auto* page = getOrCreate(group->pages[(id >> 12) & 1023]);
        auto& slot = page->slots[id & 4095];
        T* winner = nullptr;
        if (slot.compare_exchange_strong(winner, desired, std::memory_order_acq_rel))
            winner = desired;
        return winner;
    }
};

} // namespace solver2048
