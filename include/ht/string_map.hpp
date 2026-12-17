#pragma once
// ht::StringMap and ht::StringSet: hash containers keyed by strings that are looked up by view, without allocating.
// See docs/SPEC.md section 7.3.

#include "ht/flat_map.hpp"
#include "ht/flat_set.hpp"
#include "ht/hash/hashers.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace ht {

// Hash map from strings to `Value`. Keys are stored as std::basic_string<Char>; every lookup takes a
// std::basic_string_view<Char> (a std::basic_string or a `const Char*` converts implicitly), so probing never
// allocates. Works for char, wchar_t, char8_t, char16_t and char32_t. A string, a view and a C string with the same
// characters hash alike. Pointers and references to elements are invalidated by a rehash, as for FlatMap.
// Time: O(L) expected per operation for a key of length L (hashing and one comparison), unless noted
// Space: O(n) for n entries plus the characters of the keys
template <class Value, class Char = char, class Hash = DefaultHash<void>>
class StringMap {
public:
    using string_type = std::basic_string<Char>;
    using view_type = std::basic_string_view<Char>;
    using map_type = FlatMap<string_type, Value, Hash, std::equal_to<>>;
    using mapped_type = Value;
    using value_type = typename map_type::value_type;
    using size_type = std::size_t;
    using iterator = typename map_type::iterator;
    using const_iterator = typename map_type::const_iterator;

    // Time: O(1)
    StringMap() = default;
    // An empty map with room for `min_elements`. Time: O(min_elements)
    explicit StringMap(size_type min_elements) : map_(min_elements) {}

    // Time: O(1)
    iterator begin() noexcept { return map_.begin(); }
    // Time: O(1)
    iterator end() noexcept { return map_.end(); }
    // Time: O(1)
    const_iterator begin() const noexcept { return map_.begin(); }
    // Time: O(1)
    const_iterator end() const noexcept { return map_.end(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return map_.empty(); }
    // Time: O(1)
    size_type size() const noexcept { return map_.size(); }
    // Time: O(n + slot count)
    void clear() noexcept { map_.clear(); }
    // Time: O(n) if it reallocates, O(1) otherwise
    void reserve(size_type count) { map_.reserve(count); }

    // Pointer to the value for `key`, or nullptr. Time: O(L) expected
    Value* get(view_type key) { return map_.get(key); }
    // Time: O(L) expected
    const Value* get(view_type key) const { return map_.get(key); }
    // Time: O(L) expected
    iterator find(view_type key) { return map_.find(key); }
    // Time: O(L) expected
    const_iterator find(view_type key) const { return map_.find(key); }
    // Time: O(L) expected
    bool contains(view_type key) const { return map_.contains(key); }
    // The value for `key`; throws std::out_of_range if absent. Time: O(L) expected
    Value& at(view_type key) {
        Value* value = map_.get(key);
        if (value == nullptr) { throw std::out_of_range("ht::StringMap::at: key not found"); }
        return *value;
    }
    // Time: O(L) expected
    const Value& at(view_type key) const {
        const Value* value = map_.get(key);
        if (value == nullptr) { throw std::out_of_range("ht::StringMap::at: key not found"); }
        return *value;
    }
    // Inserts a default-constructed value if `key` is absent (allocating the key string only then).
    // Time: O(L) expected, amortized
    Value& operator[](view_type key) { return try_emplace(key).first->second; }
    // Throws std::out_of_range if `key` is absent, like at(). Time: O(L) expected
    const Value& operator[](view_type key) const { return at(key); }

    // Inserts `key` with a value built from `args` unless present. The key string is built only on insertion.
    // Time: O(L) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> try_emplace(view_type key, Args&&... args) {
        if (iterator found = map_.find(key); found != map_.end()) { return {found, false}; }
        return map_.try_emplace(string_type(key), std::forward<Args>(args)...);
    }
    // Time: O(L) expected, amortized
    template <class M>
    std::pair<iterator, bool> insert_or_assign(view_type key, M&& value) {
        auto result = try_emplace(key, std::forward<M>(value));
        if (!result.second) { result.first->second = std::forward<M>(value); }
        return result;
    }
    // Removes `key`; returns how many were removed. Time: O(L) expected
    size_type erase(view_type key) { return map_.erase(key); }

private:
    map_type map_;
};

// Hash set of strings, looked up by view without allocating. Same rules as StringMap.
// Time: O(L) expected per operation for a key of length L
// Space: O(n) plus the characters of the keys
template <class Char = char, class Hash = DefaultHash<void>>
class StringSet {
public:
    using string_type = std::basic_string<Char>;
    using view_type = std::basic_string_view<Char>;
    using set_type = FlatSet<string_type, Hash, std::equal_to<>>;
    using size_type = std::size_t;
    using iterator = typename set_type::iterator;

    // Time: O(1)
    StringSet() = default;
    // Time: O(1)
    iterator begin() const noexcept { return set_.begin(); }
    // Time: O(1)
    iterator end() const noexcept { return set_.end(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return set_.empty(); }
    // Time: O(1)
    size_type size() const noexcept { return set_.size(); }
    // Time: O(n + slot count)
    void clear() noexcept { set_.clear(); }
    // Time: O(n) if it reallocates, O(1) otherwise
    void reserve(size_type count) { set_.reserve(count); }
    // Inserts `key` (allocating the string only if absent). Returns whether it was inserted. Time: O(L) expected
    bool insert(view_type key) {
        if (set_.contains(key)) { return false; }
        return set_.insert(string_type(key)).second;
    }
    // Time: O(L) expected
    bool contains(view_type key) const { return set_.contains(key); }
    // Time: O(L) expected
    iterator find(view_type key) const { return set_.find(key); }
    // Removes `key`; returns how many were removed. Time: O(L) expected
    size_type erase(view_type key) { return set_.erase(key); }

private:
    set_type set_;
};

}  // namespace ht
