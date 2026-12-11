#pragma once
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>
#include <utility>
#include <algorithm>
#include <map>
#include <stdexcept>
using Key = uint64_t;
using Value = uint64_t;
inline uint64_t hash_key(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
class HashTable {
    static constexpr size_t stripes = 256;
    struct alignas(64) Stripe { std::mutex mutex; };
    std::mutex global;
    std::array<Stripe, stripes> locks;
    std::vector<std::vector<std::pair<Key, Value>>> buckets;
    bool striped;
    static size_t bucket_count(size_t n) {
        size_t b = stripes;
        while (b < (n+3)/4) b *= 2;
        return b;
    }
    size_t index(Key k) const { return hash_key(k) & (buckets.size()-1); }
    std::mutex& lock_for(size_t i) { return striped ? locks[i % stripes].mutex : global; }
public:
    HashTable(size_t n, bool use_stripes) : buckets(bucket_count(n)), striped(use_stripes) {}
    size_t count_buckets() const { return buckets.size(); }
    // Returns true for a new key, false for an updated existing key.
    bool insert(Key k, Value v) {
        size_t i = index(k);
        std::lock_guard<std::mutex> guard(lock_for(i));
        for (auto& entry : buckets[i]) if (entry.first == k) { entry.second=v; return false; }
        buckets[i].emplace_back(k,v);
        return true;
    }
    std::optional<Value> find(Key k) {
        size_t i = index(k);
        std::lock_guard<std::mutex> guard(lock_for(i));
        for (const auto& entry : buckets[i]) if (entry.first == k) return entry.second;
        return std::nullopt;
    }
    bool erase(Key k) {
        size_t i = index(k);
        std::lock_guard<std::mutex> guard(lock_for(i));
        auto& b = buckets[i];
        for (auto it=b.begin(); it!=b.end(); ++it) if (it->first == k) {
            *it=b.back(); b.pop_back(); return true;
        }
        return false;
    }
    // ONLY call after all worker threads have joined.
    std::map<Key,Value> snapshot_quiescent() const {
        std::map<Key,Value> out;
        for (size_t i=0;i<buckets.size();++i) for (const auto& [k,v] : buckets[i]) {
            if (index(k)!=i || !out.emplace(k,v).second) throw std::runtime_error("bucket invariant failed");
        }
        return out;
    }
};
