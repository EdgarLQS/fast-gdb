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
    // Charge the main retained buffers, not allocator overhead or live handles.
    std::size_t weight = sizeof(LayerStateSnapshot) + key.size() * 2 +
        snapshot->schema.srs_wkt.capacity() +
        snapshot->schema.fields.capacity() * sizeof(FieldDefinition) +
        snapshot->source_fields.capacity() * sizeof(explorgdb::FieldDescriptor) +
        snapshot->source_field_indices.capacity() * sizeof(std::size_t);
    for (const auto& field : snapshot->schema.fields) {
        weight += field.name.capacity() + field.alias.capacity();
        if (field.default_value) weight += field.default_value->capacity();
        if (field.domain_name) weight += field.domain_name->capacity();
    }
    if (snapshot->metadata) {
        for (const auto& raw : snapshot->metadata->raw_payloads) {
            weight += sizeof(raw) + raw.text.capacity() + raw.bytes.capacity() +
                      raw.identifier.capacity() + raw.kind.capacity();
        }
    }
    if (weight > byte_budget) return snapshot;
    std::lock_guard<std::mutex> lock(mutex_);
    // 两个调用者可在锁外同时加载同一图层，后到者复用已发布的快照。
    const auto existing = entries_.find(key);
    if (existing != entries_.end()) {
        lru_.splice(lru_.end(), lru_, existing->second.position);
        return existing->second.snapshot;
    }
    lru_.push_back(key);
    entries_.emplace(key, Entry{snapshot, weight, std::prev(lru_.end())});
    cached_bytes_ += weight;
    while (entries_.size() > capacity || cached_bytes_ > byte_budget) {
        auto oldest = entries_.find(lru_.front());
        cached_bytes_ -= oldest->second.weight;
        entries_.erase(oldest);
        lru_.pop_front();
    }
    return snapshot;
}

}  // namespace detail
}  // namespace unified
}  // namespace fast_gdb
