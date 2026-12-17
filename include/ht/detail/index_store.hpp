#pragma once
// IndexStore: the engine shared by IndexMap and IndexSet. It owns a std::vector of entries, an optional parallel
// vector of their hashes, and an IndexTable that maps hashes to positions in the vector. Internal header: the public
// classes forward to it and carry the documentation. See docs/SPEC.md section 7.2.

#include "ht/index_table.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace ht::detail {

// Entry: what the vector stores. KeyOf: function object returning `const Key&` for an entry.
template <class Entry, class KeyOf, class Hash, class KeyEq, class Index, bool StoreHash, class Alloc, class Probe,
          class Width, class Load>
class IndexStore {
    using EntryAlloc = typename std::allocator_traits<Alloc>::template rebind_alloc<Entry>;
    using HashAlloc = typename std::allocator_traits<Alloc>::template rebind_alloc<std::size_t>;
    using IndexAlloc = typename std::allocator_traits<Alloc>::template rebind_alloc<Index>;

public:
    using entry_vector = std::vector<Entry, EntryAlloc>;
    using hash_vector = std::vector<std::size_t, HashAlloc>;
    using table_type = IndexTable<Index, Width, Probe, Load, IndexAlloc>;
    using size_type = std::size_t;
    static constexpr std::size_t kNpos = static_cast<std::size_t>(-1);

    IndexStore() = default;
    IndexStore(std::size_t min_elements, const Hash& hash, const KeyEq& equal, const Alloc& alloc)
        : hash_(hash), equal_(equal), entries_(EntryAlloc(alloc)), hashes_(HashAlloc(alloc)), table_(IndexAlloc(alloc)) {
        if (min_elements > 0) { reserve(min_elements); }
    }
    IndexStore(const IndexStore& other, const Alloc& alloc)
        : hash_(other.hash_),
          equal_(other.equal_),
          entries_(other.entries_, EntryAlloc(alloc)),
          hashes_(other.hashes_, HashAlloc(alloc)),
          table_(other.table_, IndexAlloc(alloc)) {}
    IndexStore(const IndexStore&) = default;
    IndexStore(IndexStore&&) = default;
    IndexStore& operator=(const IndexStore&) = default;
    IndexStore& operator=(IndexStore&&) = default;

    // --- observers -------------------------------------------------------------------------------------------------
    Alloc get_allocator() const noexcept { return Alloc(entries_.get_allocator()); }
    Hash hash_function() const { return hash_; }
    KeyEq key_eq() const { return equal_; }
    std::size_t size() const noexcept { return entries_.size(); }
    bool empty() const noexcept { return entries_.empty(); }
    std::size_t capacity() const noexcept { return std::min(entries_.capacity(), table_.capacity()); }
    std::size_t slot_count() const noexcept { return table_.slot_count(); }
    double load_factor() const noexcept { return table_.load_factor(); }
    static constexpr std::size_t max_size() noexcept { return static_cast<std::size_t>(table_type::max_index()); }
    entry_vector& entries() noexcept { return entries_; }
    const entry_vector& entries() const noexcept { return entries_; }

    template <class K>
    std::size_t hash_of(const K& key) const {
        return static_cast<std::size_t>(hash_(key));
    }

    // --- lookup ----------------------------------------------------------------------------------------------------
    // Position of the entry whose key equals `key`, or kNpos.
    template <class K>
    std::size_t find_index(const K& key, std::size_t hash) const {
        const auto found = table_.find(hash, [&](Index i) { return equal_(key, KeyOf{}(entries_[i])); });
        return found ? static_cast<std::size_t>(*found) : kNpos;
    }
    template <class K>
    std::size_t find_index(const K& key) const {
        return find_index(key, hash_of(key));
    }

    // --- insertion -------------------------------------------------------------------------------------------------
    // Finds `key`, or appends the entry built by `make(entry_vector&)` (which must emplace_back one entry whose key
    // equals `key`). Returns the position and whether it was inserted. Strong guarantee. `key` may refer into the
    // arguments `make` moves from: it is not used after `make` runs.
    template <class K, class Make>
    std::pair<std::size_t, bool> find_or_append(const K& key, Make&& make) {
        const std::size_t hash = hash_of(key);
        if (const std::size_t found = find_index(key, hash); found != kNpos) { return {found, false}; }
        const std::size_t position = entries_.size();
        if (position > max_size()) { throw std::length_error("ht: too many entries for the index type"); }
        make(entries_);
        try {
            if constexpr (StoreHash) { hashes_.push_back(hash); }
            try {
                table_.insert(hash, static_cast<Index>(position), [this](Index i) { return hash_at(i); });
            } catch (...) {
                if constexpr (StoreHash) { hashes_.pop_back(); }
                throw;
            }
        } catch (...) {
            entries_.pop_back();
            throw;
        }
        return {position, true};
    }

    // --- erasure ---------------------------------------------------------------------------------------------------
    // Removes the entry at `position` by moving the last entry into its place (the order changes).
    // Requires nothrow move assignment of the entry; otherwise an exception leaves the positions of the last and the
    // erased entry unspecified (the table stays consistent with the vector).
    void swap_erase_at(std::size_t position) {
        const std::size_t last = entries_.size() - 1;
        const std::size_t erased_hash = hash_at(position);
        const std::size_t last_hash = hash_at(last);
        table_.erase(erased_hash, static_cast<Index>(position));
        if (position != last) {
            table_.rewrite(last_hash, static_cast<Index>(last), static_cast<Index>(position));
            entries_[position] = std::move(entries_[last]);
            if constexpr (StoreHash) { hashes_[position] = hashes_[last]; }
        }
        entries_.pop_back();
        if constexpr (StoreHash) { hashes_.pop_back(); }
    }

    // Removes the entry at `position`, keeping the order of the others: O(n).
    void shift_erase_at(std::size_t position) {
        table_.erase(hash_at(position), static_cast<Index>(position));
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(position));
        if constexpr (StoreHash) { hashes_.erase(hashes_.begin() + static_cast<std::ptrdiff_t>(position)); }
        table_.decrement_above(static_cast<Index>(position));
    }

    // Removes the last entry.
    void pop_back() {
        const std::size_t last = entries_.size() - 1;
        table_.erase(hash_at(last), static_cast<Index>(last));
        entries_.pop_back();
        if constexpr (StoreHash) { hashes_.pop_back(); }
    }

    // Removes the entries for which `predicate(entry)` is true, keeping the order of the rest. Returns the count.
    // The predicate runs on every entry before anything changes, so it may throw safely.
    template <class Pred>
    std::size_t erase_if(Pred&& predicate) {
        std::vector<bool> doomed(entries_.size());
        std::size_t count = 0;
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            doomed[i] = static_cast<bool>(predicate(entries_[i]));
            count += doomed[i] ? 1 : 0;
        }
        if (count == 0) { return 0; }
        std::size_t out = 0;
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            if (doomed[i]) { continue; }
            if (out != i) {
                entries_[out] = std::move(entries_[i]);
                if constexpr (StoreHash) { hashes_[out] = hashes_[i]; }
            }
            ++out;
        }
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(out), entries_.end());
        if constexpr (StoreHash) { hashes_.resize(out); }
        rebuild_table();
        return count;
    }

    void clear() noexcept {
        entries_.clear();
        hashes_.clear();
        table_.clear();
    }

    void reserve(std::size_t count) {
        if (count > max_size() + 1) { throw std::length_error("ht: too many entries for the index type"); }
        entries_.reserve(count);
        if constexpr (StoreHash) { hashes_.reserve(count); }
        table_.reserve(count, [this](Index i) { return hash_at(i); });
    }

    void shrink_to_fit() {
        entries_.shrink_to_fit();
        if constexpr (StoreHash) { hashes_.shrink_to_fit(); }
        table_.shrink_to_fit([this](Index i) { return hash_at(i); });
    }

    void swap(IndexStore& other) noexcept {
        using std::swap;
        swap(entries_, other.entries_);
        swap(hashes_, other.hashes_);
        swap(table_, other.table_);
        swap(hash_, other.hash_);
        swap(equal_, other.equal_);
    }

    // Rebuilds the table from the entries (after the caller reordered them).
    void rebuild_table() {
        table_.clear();
        table_.reserve(entries_.size(), [this](Index i) { return hash_at(i); });
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            table_.insert(hash_at(i), static_cast<Index>(i), [this](Index j) { return hash_at(j); });
        }
    }

    std::size_t hash_at(std::size_t position) const {
        if constexpr (StoreHash) {
            return hashes_[position];
        } else {
            return hash_of(KeyOf{}(entries_[position]));
        }
    }

private:
    // Empty members come first: MSVC overlaps an empty [[msvc::no_unique_address]] member with the first member and
    // value-initializing it writes a byte there, so anything declared before it would be corrupted.
    HT_NO_UNIQUE_ADDRESS Hash hash_{};
    HT_NO_UNIQUE_ADDRESS KeyEq equal_{};
    entry_vector entries_;
    hash_vector hashes_;  // parallel to entries_ when StoreHash, otherwise empty
    table_type table_;
};

}  // namespace ht::detail
