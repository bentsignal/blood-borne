// SPDX-License-Identifier: GPL-2.0-or-later
// Only for replay.cpp's copy of phi_simplification_pass.cpp: groups of phis are gone through in the
// order they were found, not in that of their hashes, which are addresses and differ in every run.
#pragma once
#include <deque>
#include <unordered_map>
template <class Key, class Value>
struct BbInOrder {
    std::deque<std::pair<const Key, Value>> entries;
    std::unordered_map<Key, size_t> places;
    Value& operator[](const Key& key) {
        const auto [it, is_new] = places.try_emplace(key, entries.size());
        if (is_new) {
            entries.emplace_back(key, Value{});
        }
        return entries[it->second].second;
    }
    void reserve(size_t) {}
    size_t size() const { return entries.size(); }
    auto begin() { return entries.begin(); }
    auto end() { return entries.end(); }
};
namespace std {
template <class Key, class Value, class Hash = void>
using bb_in_order = BbInOrder<Key, Value>;
}
// Everything the pass includes comes first, so that the name changes only in the pass itself.
#include <boost/container/small_vector.hpp>
#include "common/hash.h"
#include "shader_recompiler/ir/passes/expression_elimination.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/ir/ssa.h"
#define unordered_map bb_in_order
