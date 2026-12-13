#include "unified_internal.h"

#include <gtest/gtest.h>

#include <future>
#include <memory>
#include <string>
#include <vector>

namespace fast_gdb::unified::detail {

TEST(LayerCacheTest, EvictsLeastRecentAndPreservesLiveSnapshots) {
    LayerStateCache cache;
    auto held = cache.publish("0", std::make_shared<LayerStateSnapshot>());
    for (int i = 1; i < 64; ++i) {
        cache.publish(std::to_string(i), std::make_shared<LayerStateSnapshot>());
    }
    EXPECT_EQ(cache.find("0"), held);
    cache.publish("64", std::make_shared<LayerStateSnapshot>());
    EXPECT_FALSE(cache.find("1"));
    EXPECT_EQ(cache.find("0"), held);

    for (int i = 0; i < 2; ++i) {
        auto big = std::make_shared<LayerStateSnapshot>();
        big->schema.srs_wkt.resize(9 * 1024 * 1024);
        cache.publish("big" + std::to_string(i), big);
    }
    EXPECT_FALSE(cache.find("big0"));
    EXPECT_TRUE(cache.find("big1"));
    EXPECT_FALSE(cache.find("0"));
    EXPECT_TRUE(held->schema.srs_wkt.empty());
}

TEST(LayerCacheTest, ConcurrentPublishersShareOneSnapshot) {
    LayerStateCache cache;
    std::vector<std::future<LayerStateCache::Snapshot>> readers;
    for (int i = 0; i < 8; ++i) {
        readers.push_back(std::async(std::launch::async, [&cache] {
            return cache.publish("roads", std::make_shared<LayerStateSnapshot>());
        }));
    }
    for (auto& reader : readers) {
        auto snapshot = reader.get();
        EXPECT_EQ(snapshot, cache.find("roads"));
    }
}

}  // namespace fast_gdb::unified::detail
