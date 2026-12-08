// src/fast_gdb/gdb_spatial_index.h
// .spx 空间索引解析器 — 解析 FileGDB B+ 树空间索引
//
// .spx 文件结构：v1 使用 4096 字节页面和 22 字节 trailer；v2 使用
// 65536 字节页面和 30 字节 trailer，页号和 ObjectID 均为 64 位。
//
// 索引值编码（64 位）：
//   Bit 63-62: grid_level (0=最细, 1=中, 2=最粗)
//   Bit 61-31: cell_x (31 位)
//   Bit 30-0:  cell_y (31 位)
//
// 使用方式：
//   GdbSpatialIndexParser parser("a00000001.spx");
//   parser.parse();  // 只读 trailer，不加载全部条目
//   auto fids = parser.query_bbox(xmin, ymin, xmax, ymax, ...);  // B+ 树按需导航

#ifndef EXPLORGDB_GDB_SPATIAL_INDEX_H
#define EXPLORGDB_GDB_SPATIAL_INDEX_H

#include "explorgdb_types.h"
#include "mapped_byte_source.h"
#include <cstdint>
#include <shared_mutex>
#include <string>
#include <vector>

namespace explorgdb {
namespace detail { class SpatialSourceIndex; }

class GdbSpatialIndexParser {
public:
    static constexpr size_t kPageSize = 4096;
    static constexpr size_t kTrailerSize = 22;
    static constexpr size_t kV2PageSize = 65536;
    static constexpr size_t kV2TrailerSize = 30;
    static constexpr int kMaxDepth = 4;  // .spx 最大树深度
    static constexpr int kCacheSlotsPerLevel = 4;  // 每层缓存 slot 数
    static constexpr int kTotalCacheSlots = kMaxDepth * kCacheSlotsPerLevel;  // 总 slot 数 = 16

    /** 创建空间索引解析器。
     * @param file_path spx 文件路径。
     */
    explicit GdbSpatialIndexParser(const std::string& file_path);
    ~GdbSpatialIndexParser();

    /** 解析空间索引 trailer，不加载全部页面条目。
     * @return 解析成功时返回 true。
     */
    bool parse();

    /** 获取空间索引树元数据。
     * @return trailer 的只读引用。
     */
    const BPlusTreeTrailer& trailer() const { return trailer_; }

    /**
     * 判断网格元数据和图层 extent 中心是否适用于当前 .spx 查询器。
     * 不适用时调用方应绕过索引，使用顺序空间过滤。
     */
    static bool supports_layer_extent(
        double xmin, double ymin, double xmax, double ymax,
        const std::vector<double>& grid_resolutions);

    // 空间查询：B+ 树按需导航，返回 bbox 候选 feature 的 FID。
    // max_fid: 最大 FID 值（用于 bitset 去重优化，0 表示 sort+unique）。
    // merge_x_ranges: 仅当查询 Y 范围覆盖完整图层 Y 范围时开启；它把
    // 每个 X cell 的独立树导航合并为每层一次连续 raw-key 查询。
    /** 查询包围盒对应的候选 FID。
     * @param xmin 查询框最小 X。
     * @param ymin 查询框最小 Y。
     * @param xmax 查询框最大 X。
     * @param ymax 查询框最大 Y。
     * @param xorig 图层 X 原点。
     * @param yorig 图层 Y 原点。
     * @param xyscale 图层 XY 缩放因子。
     * @param grid_resolutions 空间索引网格分辨率列表。
     * @param max_fid 最大 FID；为 0 时使用排序去重。
     * @param merge_x_ranges 是否合并完整 Y 范围的 X 查询。
     * @param query_succeeded Optional traversal status; false means the empty result is not trustworthy.
     * @return 空间索引命中的候选 FID 列表。
     */
    std::vector<RowSlot> query_bbox(
        double xmin, double ymin, double xmax, double ymax,
        double xorig, double yorig, double xyscale,
        const std::vector<double>& grid_resolutions,
        RowSlot max_fid = 0,
        bool merge_x_ranges = false,
        bool* query_succeeded = nullptr) const;

private:
    friend class detail::SpatialSourceIndex;
    // 解析版本相关的 trailer
    bool parse_trailer();

    // 按需读取指定页面（带 LRU cache，按 depth 分组）
    const uint8_t* read_page(ObjectId page_id, int depth) const;

    // 清空页面缓存
    void clear_cache() const;

    // GDAL FindMinMaxIdx: 完整 64-bit 二分查找
    bool find_minmax_idx(const uint8_t* page, int n_vals,
                         uint64_t min_val, uint64_t max_val,
                         int& min_idx, int& max_idx) const;

    // GDAL FindPages + GetNextRow: 递归导航 B+ 树
    bool collect_fids_btree(ObjectId page_id, int depth,
                            uint64_t start_raw, uint64_t end_raw,
                            std::vector<RowSlot>& out_fids) const;

    std::string file_path_;
    // 唯一 I/O 所有者；fd_/mapped_size_/mapped_data_ 为同步镜像（P2b）。
    MappedByteSource source_;
    int fd_ = -1;                    // 文件句柄（保持打开）
    size_t mapped_size_ = 0;         // 文件大小
    const uint8_t* mapped_data_ = nullptr;  // 全文件只读映射；失败时回退 pread
    BPlusTreeTrailer trailer_;
    size_t page_count_ = 0;
    size_t max_per_page_ = 0;        // 每页最大条目数
    size_t values_offset_ = 0;       // 值数组相对页面的固定偏移

    // 页面缓存（LRU，每层 kCacheSlotsPerLevel 个 slot，共 kTotalCacheSlots 个）
    struct PageCache {
        mutable ObjectId page_id = 0;
        mutable std::vector<uint8_t> data;
        mutable bool valid = false;
        mutable uint64_t last_used = 0;  // LRU 访问时间戳
        mutable int depth = -1;  // 该 slot 对应的树深度
    };
    mutable PageCache page_cache_[kTotalCacheSlots];
    mutable uint64_t cache_counter_ = 0;  // 单调递增计数器

    mutable std::shared_mutex mutex_;  // 保护 parse 操作的线程安全
};

} // namespace explorgdb

#endif // EXPLORGDB_GDB_SPATIAL_INDEX_H
