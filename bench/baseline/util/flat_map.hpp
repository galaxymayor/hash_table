#pragma once

#include "util/seeded_hash.hpp"

#include <cstddef>
#include <utility>
#include <vector>

// namespace qz::util: project-wide L0 utilities.
namespace qz::util {

// Insert-only hash map for caches: open addressing with linear probing in one array, capacity a power of two,
// load factor at most 0.5.  There is no erase.  A successful try_emplace may move every entry, so pointers and
// references taken earlier become invalid.  The default hasher takes string keys and is keyed per process, so input
// text cannot be prepared to collide.
// Time: find / try_emplace O(|key|) average  Space: O(capacity)
template <class Key, class Value, class Hash = SeededHash<Key>>
class FlatMap {
public:
    // Number of entries.  Time: O(1)
    std::size_t size() const noexcept { return size_; }
    // Number of slots; 0 before the first insertion.  Time: O(1)
    std::size_t capacity() const noexcept { return slots_.size(); }

    // The value stored for key, or nullptr.  Time: O(|key|) average
    Value* find(const Key& key) {
        if (slots_.empty()) { return nullptr; }
        Slot& slot = slots_.at(probe(key, Hash{}(key)));
        return slot.used ? &slot.value : nullptr;
    }

    // Same, read only.  Time: O(|key|) average
    const Value* find(const Key& key) const {
        if (slots_.empty()) { return nullptr; }
        const Slot& slot = slots_.at(probe(key, Hash{}(key)));
        return slot.used ? &slot.value : nullptr;
    }

    // Inserts (key, value) unless key is present; returns the stored value and whether it was inserted.
    // Time: O(|key|) average, O(capacity) when the table grows
    std::pair<Value*, bool> try_emplace(const Key& key, Value value = Value{}) {
        const std::size_t hash = Hash{}(key);
        if (!slots_.empty()) {
            Slot& slot = slots_.at(probe(key, hash));
            if (slot.used) { return {&slot.value, false}; }
        }
        if (2 * (size_ + 1) > slots_.size()) { grow(); }
        Slot& slot = slots_.at(probe(key, hash));
        slot = Slot{hash, true, key, std::move(value)};
        ++size_;
        return {&slot.value, true};
    }

private:
    struct Slot {
        std::size_t hash = 0;
        bool used = false;
        Key key{};
        Value value{};
    };

    // Index of the slot holding key, or of the empty slot where it belongs.  Requires a non-empty table, which
    // always has an empty slot.  Time: O(|key|) average
    std::size_t probe(const Key& key, std::size_t hash) const {
        const std::size_t mask = slots_.size() - 1;
        for (std::size_t i = hash & mask;; i = (i + 1) & mask) {
            const Slot& slot = slots_.at(i);
            if (!slot.used || (slot.hash == hash && slot.key == key)) { return i; }
        }
    }

    // Doubles the table and reinserts every entry.  Time: O(capacity)
    void grow() {
        std::vector<Slot> old(slots_.empty() ? 16 : 2 * slots_.size());
        old.swap(slots_);
        for (Slot& slot : old) {
            if (slot.used) { slots_.at(probe(slot.key, slot.hash)) = std::move(slot); }
        }
    }

    std::vector<Slot> slots_;
    std::size_t size_ = 0;
};

}  // namespace qz::util
