// src/fast_gdb/reader/query/query_where_internal.h
// WHERE 内部模块 — 编译受支持表达式、绑定字段并在两种行表示上求值。

#ifndef EXPLORGDB_QUERY_WHERE_INTERNAL_H
#define EXPLORGDB_QUERY_WHERE_INTERNAL_H

#include "gdb_attribute_index.h"
#include "gdb_table.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace explorgdb {

/** 首版可直接映射到单个 .atx 查询的安全比较谓词。 */
struct IndexableWherePredicate {
    size_t field_index = 0;
    std::string field_name;
    FieldType field_type = FieldType::String;
    AttrOp op = AttrOp::Eq;
    bool is_string = false;
    std::string string_value;
    double numeric_value = 0.0;
    std::optional<int64_t> temporal_milliseconds;
    bool numeric_is_integer = false;
    bool numeric_integer_overflow = false;
    int64_t integer_value = 0;
};

namespace query_where_detail {
template <typename T>
const std::vector<size_t>& detail_compiled_where_fields(const T& expression);
template <typename T>
std::optional<IndexableWherePredicate> detail_compiled_where_indexable(
    const T& expression);
}  // namespace query_where_detail

struct IntegerPredicate {
    size_t field = 0;
    AttrOp op = AttrOp::Eq;
    // IN is a union of distinct equalities.
    std::vector<int64_t> literals;
};

struct CompiledWhereImpl;
class CompiledWhere;

namespace query_where_detail {
bool evaluate_where_impl(const CompiledWhere& expression,
                         const FieldRef* fields, int field_count);
bool evaluate_where_impl(const CompiledWhere& expression,
                         const FeatureRecord& record);
}  // namespace query_where_detail

/**
 * 已完成词法、语法和字段绑定的 WHERE 表达式句柄。
 *
 * AST 通过共享不可变实现隐藏在内部模块，避免 parser 类型泄露到 QueryEngine
 * 公开头。对象可复制，多个候选扫描可安全复用同一编译结果。
 */
class CompiledWhere {
public:
    CompiledWhere() = default;

    /** 判断 WHERE 表达式是否编译并绑定成功。
     * @return 表达式有效时返回 true。
     */
    bool valid() const { return impl_ != nullptr && error_.empty(); }
    /** 获取编译错误文本。
     * @return 错误文本的只读引用；无错误时为空。
     */
    const std::string& error() const { return error_; }

    /** 返回表达式实际引用的字段索引，用于候选扫描裁剪。 */
    /** 获取表达式引用的字段索引。
     * @return 字段索引列表的只读引用。
     */
    const std::vector<size_t>& referenced_field_indexes() const;

    /**
     * 返回可安全使用单个 .atx 的谓词；复合表达式或编码不安全时为空。
     */
    /** 获取可直接映射到单个属性索引的谓词。
     * @return 可索引谓词；不满足安全条件时返回空值。
     */
    std::optional<IndexableWherePredicate> indexable_predicate() const;
    std::optional<IntegerPredicate> integer_predicate() const;

private:
    friend CompiledWhere compile_where(
        const std::string& text,
        const std::vector<FieldDescriptor>& fields);
    friend bool query_where_detail::evaluate_where_impl(
        const CompiledWhere& expression,
        const FieldRef* fields,
        int field_count);
    friend bool query_where_detail::evaluate_where_impl(
        const CompiledWhere& expression,
        const FeatureRecord& record);

    friend const std::vector<size_t>&
    query_where_detail::detail_compiled_where_fields<CompiledWhere>(
        const CompiledWhere& expression);
    friend std::optional<IndexableWherePredicate>
    query_where_detail::detail_compiled_where_indexable<CompiledWhere>(
        const CompiledWhere& expression);

    std::shared_ptr<const CompiledWhereImpl> impl_;
    std::string error_;
};

/**
 * 解析并绑定 WHERE 子集。
 *
 * @param text WHERE 文本，不包含 `WHERE` 关键字。
 * @param fields 当前表字段描述符。
 * @return 有效表达式或携带具体错误文本的无效句柄。
 */
CompiledWhere compile_where(
    const std::string& text,
    const std::vector<FieldDescriptor>& fields);

/** 在零拷贝扫描行上求值。
 * @param expression 已编译 WHERE 表达式。
 * @param fields 当前扫描行的字段数组。
 * @param field_count 字段数量。
 * @return 表达式为 SQL TRUE 时返回 true；FALSE 和 UNKNOWN 均返回 false。
 */
bool evaluate_where(
    const CompiledWhere& expression,
    const FieldRef* fields,
    int field_count);

/** 在已物化记录上复核完整 WHERE 语义。
 * @param expression 已编译 WHERE 表达式。
 * @param record 已物化字段记录。
 * @return 表达式为 SQL TRUE 时返回 true；FALSE 和 UNKNOWN 均返回 false。
 */
bool evaluate_where(
    const CompiledWhere& expression,
    const FeatureRecord& record);

// Bound index predicates recheck field values directly, without reparsing names
// or converting a physical OLE-day numeric request into a SQL temporal literal.
bool evaluate_index_numeric(const FieldRef& value, double literal,
    std::optional<int64_t> integer_literal, AttrOp op);
bool evaluate_index_string(const FieldRef& value, std::string_view literal,
    bool uuid, AttrOp op);

/**
 * 对两个升序 FID 序列执行线性双指针交集。
 *
 * 输入可包含相邻重复项；输出始终升序且唯一。
 * @param left 左侧升序 FID 序列。
 * @param right 右侧升序 FID 序列。
 * @return 两个序列的唯一交集。
 */
std::vector<RowSlot> intersect_sorted_fids(
    const std::vector<RowSlot>& left,
    const std::vector<RowSlot>& right);

} // namespace explorgdb

#endif // EXPLORGDB_QUERY_WHERE_INTERNAL_H
