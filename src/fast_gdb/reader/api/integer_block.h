#pragma once

#include "query_where_internal.h"

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace explorgdb::detail {

// Fixed-width lanes keep the comparison loop independent of row layout.
// Unsupported expressions retain the scalar evaluator's exact semantics.
class IntegerBlock {
public:
    static constexpr size_t capacity = 256;

    static std::unique_ptr<IntegerBlock> prepare(const CompiledWhere& expression,
                                                 const GdbTableParser& table) {
        const auto predicate = expression.integer_predicate();
        if (!predicate || predicate->literals.size() != 1 ||
            predicate->field >= table.fields().size()) return {};
        const auto literal = predicate->literals.front();
        constexpr auto maximum = (std::numeric_limits<int32_t>::max)();
        if (literal < (std::numeric_limits<int32_t>::min)() || literal > maximum) return {};
        const auto type = table.fields()[predicate->field].type;
        if (type != FieldType::Int16 && type != FieldType::Int32 &&
            !(type == FieldType::ObjectId && table.feature_count() <= static_cast<RowSlot>(maximum)))
            return {};
        return std::unique_ptr<IntegerBlock>(new IntegerBlock(
            predicate->field, predicate->op, static_cast<int32_t>(literal)));
    }

    void reset() noexcept { size_ = 0; }

    bool append(RowSlot fid, const FieldRef* fields, int count) {
        if (size_ == capacity || !fields || count <= 0 || field_ >= static_cast<size_t>(count))
            return false;
        const auto& value = fields[field_];
        ids_[size_] = fid;
        keep_[size_] = !value.is_null;
        values_[size_] = value.is_null ? 0 :
            (value.type == FieldType::Int16 ? value.as_i16() : value.as_i32());
        ++size_;
        return true;
    }

    void select(std::vector<RowSlot>& output) {
        switch (op_) {
            case AttrOp::Eq: compare(std::equal_to<int32_t>{}); break;
            case AttrOp::Ne: compare(std::not_equal_to<int32_t>{}); break;
            case AttrOp::Lt: compare(std::less<int32_t>{}); break;
            case AttrOp::Le: compare(std::less_equal<int32_t>{}); break;
            case AttrOp::Gt: compare(std::greater<int32_t>{}); break;
            case AttrOp::Ge: compare(std::greater_equal<int32_t>{}); break;
        }
        for (size_t i = 0; i < size_; ++i)
            if (keep_[i]) output.push_back(ids_[i]);
    }

private:
    IntegerBlock(size_t field, AttrOp op, int32_t literal)
        : field_(field), op_(op), literal_(literal) {}

    template<class Op>
    void compare(Op op) {
        for (size_t i = 0; i < size_; ++i)
            keep_[i] &= static_cast<int32_t>(op(values_[i], literal_));
    }

    const size_t field_;
    const AttrOp op_;
    const int32_t literal_;
    size_t size_ = 0;
    std::array<RowSlot, capacity> ids_;
    std::array<int32_t, capacity> values_, keep_;
};

} // namespace explorgdb::detail
