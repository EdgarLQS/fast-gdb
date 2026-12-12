// 每个 Dataset 拥有自己的图层 LRU。句柄和缓存共享不可变快照，驱逐不影响活跃图层。

#include "unified_internal.h"

#include <iterator>
#include <mutex>
#include <string>
#include <utility>

namespace fast_gdb {
namespace unified {
namespace detail {

LayerStateCache::Snapshot LayerStateCache::find(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(key);
    if (it == entries_.end()) return {};
    lru_.splice(lru_.end(), lru_, it->second.position);
    return it->second.snapshot;
}

LayerStateCache::Snapshot LayerStateCache::publish(
        const std::string& key, Snapshot snapshot) {
    std::lock_guard<std::mutex> lock(mutex_);
    // 两个调用者可在锁外同时加载同一图层，后到者复用已发布的快照。
    const auto existing = entries_.find(key);
    if (existing != entries_.end()) {
        lru_.splice(lru_.end(), lru_, existing->second.position);
        return existing->second.snapshot;
    }
    lru_.push_back(key);
    entries_.emplace(key, Entry{snapshot, std::prev(lru_.end())});
    if (entries_.size() > capacity) {
        entries_.erase(lru_.front());
        lru_.pop_front();
    }
    return snapshot;
}

}  // namespace detail
}  // namespace unified
}  // namespace fast_gdb
