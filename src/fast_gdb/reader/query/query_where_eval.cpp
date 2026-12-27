// src/fast_gdb/reader/query/query_where_eval.cpp
// WHERE 表达式求值与 CompiledWhere 成员（拆分自 query_where_internal.cpp）。

#include "query_where_internal.h"
#include "query_where_ast.h"
#include "query_where_impl.h"
#include "explorgdb_constants.h"
#include "ole_date.h"
#include "uuid_value.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <utility>

namespace explorgdb {
namespace query_where_detail {

TruthValue truth_from_bool(bool value) {
    return value ? TruthValue::True : TruthValue::False;
}

TruthValue logical_and(TruthValue left, TruthValue right) {
    if (left == TruthValue::False || right == TruthValue::False)
        return TruthValue::False;
    if (left == TruthValue::True && right == TruthValue::True)
        return TruthValue::True;
    return TruthValue::Unknown;
}

TruthValue logical_or(TruthValue left, TruthValue right) {
    if (left == TruthValue::True || right == TruthValue::True)
        return TruthValue::True;
    if (left == TruthValue::False && right == TruthValue::False)
        return TruthValue::False;
    return TruthValue::Unknown;
}

/** 数值比较，用于 FieldRef/FeatureRecord 求值。 */
bool compare_numeric(double left, double right, AttrOp op) {
    switch (op) {
        case AttrOp::Eq: return left == right;
        case AttrOp::Ne: return left != right;
        case AttrOp::Lt: return left < right;
        case AttrOp::Le: return left <= right;
        case AttrOp::Gt: return left > right;
        case AttrOp::Ge: return left >= right;
    }
    return false;
}

bool comparison_matches(int comparison, AttrOp op) {
    switch (op) {
        case AttrOp::Eq: return comparison == 0;
        case AttrOp::Ne: return comparison != 0;
        case AttrOp::Lt: return comparison < 0;
        case AttrOp::Le: return comparison <= 0;
        case AttrOp::Gt: return comparison > 0;
        case AttrOp::Ge: return comparison >= 0;
    }
    return false;
}

int compare_int64_to_int64(int64_t left, int64_t right) {
    if (left < right) return -1;
    if (left > right) return 1;
    return 0;
}

// Compare an exact signed 64-bit integer with a finite IEEE double without
// first rounding the integer to double.
int compare_int64_to_double(int64_t integer, double value) {
    constexpr double kInt64Min = -0x1p63;
    constexpr double kInt64UpperBound = 0x1p63;
    if (value >= kInt64UpperBound) return -1;
    if (value < kInt64Min) return 1;

    const int64_t truncated = static_cast<int64_t>(value);
    if (integer < truncated) return -1;
    if (integer > truncated) return 1;
    const double truncated_as_double = static_cast<double>(truncated);
    if (value > truncated_as_double) return -1;
    if (value < truncated_as_double) return 1;
    return 0;
}

bool compare_int64_to_literal(int64_t actual,
                              const Literal& literal,
                              AttrOp op) {
    if (literal.numeric_is_integer) {
        return comparison_matches(
            compare_int64_to_int64(actual, literal.integer_value), op);
    }
    if (literal.numeric_integer_overflow) {
        const int comparison = literal.numeric_integer_overflow_positive
            ? -1
            : 1;
        return comparison_matches(comparison, op);
    }
    return comparison_matches(
        compare_int64_to_double(actual, literal.numeric_value), op);
}

bool compare_double_to_literal(double actual,
                               const Literal& literal,
                               AttrOp op) {
    if (literal.numeric_is_integer) {
        if (std::isnan(actual)) return op == AttrOp::Ne;
        const int comparison = -compare_int64_to_double(
            literal.integer_value, actual);
        return comparison_matches(comparison, op);
    }
    return compare_numeric(actual, literal.numeric_value, op);
}

bool compare_string(std::string_view left,
                    std::string_view right,
                    AttrOp op) {
    const int comparison = left.compare(right);
    switch (op) {
        case AttrOp::Eq: return comparison == 0;
        case AttrOp::Ne: return comparison != 0;
        case AttrOp::Lt: return comparison < 0;
        case AttrOp::Le: return comparison <= 0;
        case AttrOp::Gt: return comparison > 0;
        case AttrOp::Ge: return comparison >= 0;
    }
    return false;
}

bool compare_temporal(int64_t actual_milliseconds,
                      const Literal& literal, AttrOp op) {
    int64_t expected = 0;
    if (!try_ole_to_unix_milliseconds(literal.temporal_value, expected)) return false;
    if (literal.temporal_type == FieldType::DateTimeWithOffset) {
        expected -= static_cast<int64_t>(literal.temporal_offset_minutes) *
                    60000;
    }
    return comparison_matches(
        compare_int64_to_int64(actual_milliseconds, expected), op);
}

bool field_ref_as_double(const FieldRef& value, double& output) {
    if (value.is_null) return false;
    switch (value.type) {
        case FieldType::Int16:
            output = static_cast<double>(value.as_i16());
            return true;
        case FieldType::Int32:
            output = static_cast<double>(value.as_i32());
            return true;
        case FieldType::ObjectId:
            output = static_cast<double>(value.as_i64());
            return true;
        case FieldType::Int64:
            output = static_cast<double>(value.as_i64());
            return true;
        case FieldType::Float32:
            output = static_cast<double>(value.as_f32());
            return true;
        case FieldType::Float64:
        case FieldType::DateTime:
        case FieldType::Date:
        case FieldType::Time:
        case FieldType::DateTimeWithOffset:
            output = value.as_f64();
            return true;
        default:
            return false;
    }
}

bool field_ref_as_int64(const FieldRef& value, int64_t& output) {
    if (value.is_null) return false;
    switch (value.type) {
        case FieldType::Int16:
            output = value.as_i16();
            return true;
        case FieldType::Int32:
            output = value.as_i32();
            return true;
        case FieldType::ObjectId:
            output = value.as_i64();
            return true;
        case FieldType::Int64:
            output = value.as_i64();
            return true;
        default:
            return false;
    }
}

bool field_ref_as_string(const FieldRef& value, std::string_view& output) {
    if (value.is_null || !is_string_field(value.type)) return false;
    output = value.as_string_view();
    return true;
}

bool field_value_as_double(const FieldValue& value, double& output) {
    if (const auto* current = std::get_if<int32_t>(&value)) {
        output = static_cast<double>(*current);
        return true;
    }
    if (const auto* current = std::get_if<int64_t>(&value)) {
        output = static_cast<double>(*current);
        return true;
    }
    if (const auto* current = std::get_if<double>(&value)) {
        output = *current;
        return true;
    }
    if (const auto* current = std::get_if<DateTimeOffsetValue>(&value)) {
        output = current->date;
        return true;
    }
    return false;
}

bool field_value_as_int64(const FieldValue& value, int64_t& output) {
    if (const auto* current = std::get_if<int32_t>(&value)) {
        output = *current;
        return true;
    }
    if (const auto* current = std::get_if<int64_t>(&value)) {
        output = *current;
        return true;
    }
    return false;
}

bool field_value_as_string(const FieldValue& value, std::string_view& output) {
    if (const auto* current = std::get_if<std::string>(&value)) {
        output = *current;
        return true;
    }
    return false;
}

TruthValue evaluate_literal(const FieldRef& value,
                            const Literal& literal,
                            AttrOp op) {
    if (value.is_null) return TruthValue::Unknown;
    if (literal.is_uuid) {
        if ((value.type != FieldType::UUID_1 && value.type != FieldType::UUID_2) ||
            value.data == nullptr || value.byte_len != 16) return TruthValue::False;
        std::array<char, 32> actual;
        if (!canonical_uuid_bytes(value.data, value.byte_len, actual)) return TruthValue::False;
        return truth_from_bool(compare_string(
            std::string_view(actual.data(), actual.size()), literal.string_value, op));
    }
    if (literal.is_temporal) {
        if (value.type != literal.temporal_type) return TruthValue::False;
        int64_t actual = 0;
        if (!try_ole_to_unix_milliseconds(value.as_f64(), actual))
            return TruthValue::Unknown;
        if (value.type == FieldType::DateTimeWithOffset) {
            const int64_t offset = static_cast<int64_t>(
                value.as_datetime_offset_minutes()) * 60000;
            if ((offset > 0 && actual < std::numeric_limits<int64_t>::min() + offset) ||
                (offset < 0 && actual > std::numeric_limits<int64_t>::max() + offset))
                return TruthValue::Unknown;
            actual -= offset;
        }
        return truth_from_bool(compare_temporal(actual, literal, op));
    }
    if (literal.is_string) {
        std::string_view actual;
        return truth_from_bool(
            field_ref_as_string(value, actual) &&
            compare_string(actual, literal.string_value, op));
    }
    int64_t integer = 0;
    if (field_ref_as_int64(value, integer))
        return truth_from_bool(compare_int64_to_literal(integer, literal, op));
    double actual = 0.0;
    return truth_from_bool(
        field_ref_as_double(value, actual) &&
        compare_double_to_literal(actual, literal, op));
}

TruthValue evaluate_literal(const FieldValue& value,
                            const Literal& literal,
                            AttrOp op) {
    if (std::holds_alternative<std::nullptr_t>(value))
        return TruthValue::Unknown;
    if (literal.is_uuid) {
        std::string_view text;
        std::array<char, 32> actual;
        if (!field_value_as_string(value, text) || !canonical_uuid(text, actual))
            return TruthValue::False;
        return truth_from_bool(compare_string(
            std::string_view(actual.data(), actual.size()), literal.string_value, op));
    }
    if (literal.is_temporal) {
        double actual_ole = 0.0;
        int16_t actual_offset = 0;
        if (literal.temporal_type == FieldType::DateTimeWithOffset) {
            const auto* current = std::get_if<DateTimeOffsetValue>(&value);
            if (current == nullptr) return TruthValue::False;
            actual_ole = current->date;
            actual_offset = current->offset_minutes;
        } else {
            const auto* current = std::get_if<double>(&value);
            if (current == nullptr) return TruthValue::False;
            actual_ole = *current;
        }
        int64_t actual = 0;
        if (!try_ole_to_unix_milliseconds(actual_ole, actual))
            return TruthValue::Unknown;
        if (literal.temporal_type == FieldType::DateTimeWithOffset) {
            const int64_t offset = static_cast<int64_t>(actual_offset) * 60000;
            if ((offset > 0 && actual < std::numeric_limits<int64_t>::min() + offset) ||
                (offset < 0 && actual > std::numeric_limits<int64_t>::max() + offset))
                return TruthValue::Unknown;
            actual -= offset;
        }
        return truth_from_bool(compare_temporal(actual, literal, op));
    }
    if (literal.is_string) {
        std::string_view actual;
        return truth_from_bool(
            field_value_as_string(value, actual) &&
            compare_string(actual, literal.string_value, op));
    }
    int64_t integer = 0;
    if (field_value_as_int64(value, integer))
        return truth_from_bool(compare_int64_to_literal(integer, literal, op));
    double actual = 0.0;
    return truth_from_bool(
        field_value_as_double(value, actual) &&
        compare_double_to_literal(actual, literal, op));
}

TruthValue evaluate_expr(const Expr& expression,
                         const FieldRef* fields,
                         int field_count) {
    switch (expression.kind) {
        case ExprKind::And: {
            if (!expression.left || !expression.right)
                return TruthValue::False;
            const TruthValue left =
                evaluate_expr(*expression.left, fields, field_count);
            if (left == TruthValue::False) return left;
            const TruthValue right =
                evaluate_expr(*expression.right, fields, field_count);
            return logical_and(left, right);
        }
        case ExprKind::Or: {
            if (!expression.left || !expression.right)
                return TruthValue::False;
            const TruthValue left =
                evaluate_expr(*expression.left, fields, field_count);
            if (left == TruthValue::True) return left;
            const TruthValue right =
                evaluate_expr(*expression.right, fields, field_count);
            return logical_or(left, right);
        }
        case ExprKind::Comparison:
            return expression.field_index < static_cast<size_t>(field_count)
                ? evaluate_literal(fields[expression.field_index],
                                   expression.literal, expression.op)
                : TruthValue::False;
        case ExprKind::InList: {
            if (expression.field_index >= static_cast<size_t>(field_count))
                return TruthValue::False;
            bool saw_unknown = false;
            for (const Literal& literal : expression.literals) {
                const TruthValue match = evaluate_literal(
                    fields[expression.field_index], literal, AttrOp::Eq);
                if (match == TruthValue::True) return TruthValue::True;
                saw_unknown = saw_unknown || match == TruthValue::Unknown;
            }
            return saw_unknown ? TruthValue::Unknown : TruthValue::False;
        }
    }
    return TruthValue::False;
}

TruthValue evaluate_expr(const Expr& expression, const FeatureRecord& record) {
    switch (expression.kind) {
        case ExprKind::And: {
            if (!expression.left || !expression.right)
                return TruthValue::False;
            const TruthValue left = evaluate_expr(*expression.left, record);
            if (left == TruthValue::False) return left;
            const TruthValue right = evaluate_expr(*expression.right, record);
            return logical_and(left, right);
        }
        case ExprKind::Or: {
            if (!expression.left || !expression.right)
                return TruthValue::False;
            const TruthValue left = evaluate_expr(*expression.left, record);
            if (left == TruthValue::True) return left;
            const TruthValue right = evaluate_expr(*expression.right, record);
            return logical_or(left, right);
        }
        case ExprKind::Comparison:
            return expression.field_index < record.field_values.size()
                ? evaluate_literal(record.field_values[expression.field_index],
                                   expression.literal, expression.op)
                : TruthValue::False;
        case ExprKind::InList:
            if (expression.field_index >= record.field_values.size())
                return TruthValue::False;
            {
            bool saw_unknown = false;
            for (const Literal& literal : expression.literals) {
                const TruthValue match = evaluate_literal(
                    record.field_values[expression.field_index],
                    literal, AttrOp::Eq);
                if (match == TruthValue::True) return TruthValue::True;
                saw_unknown = saw_unknown || match == TruthValue::Unknown;
            }
            return saw_unknown ? TruthValue::Unknown : TruthValue::False;
            }
    }
    return TruthValue::False;
}

// ========== 求值函数 ==========

}  // namespace query_where_detail

const std::vector<size_t>& CompiledWhere::referenced_field_indexes() const {
    static const std::vector<size_t> empty;
    return impl_ ? impl_->referenced_fields : empty;
}

std::optional<IntegerPredicate> CompiledWhere::integer_predicate() const {
    using query_where_detail::ExprKind;
    if (!valid() || !impl_->root) return std::nullopt;
    const auto& root = *impl_->root;
    IntegerPredicate p;
    p.field = root.field_index;
    const auto add = [&](const query_where_detail::Literal& v) {
        if (v.is_string || v.is_temporal || !v.numeric_is_integer ||
            v.numeric_integer_overflow) return false;
        p.literals.push_back(v.integer_value);
        return true;
    };
    if (root.kind == ExprKind::Comparison) {
        p.op = root.op;
        if (!add(root.literal)) return std::nullopt;
    } else if (root.kind == ExprKind::InList && !root.literals.empty() &&
               root.literals.size() <= 256) {
        for (const auto& v : root.literals) if (!add(v)) return std::nullopt;
        auto& values = p.literals;
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    } else return std::nullopt;
    return p;
}

std::optional<IndexableWherePredicate>
CompiledWhere::indexable_predicate() const {
    return impl_ ? impl_->indexable : std::nullopt;
}

namespace query_where_detail {

template <typename T>
const std::vector<size_t>& detail_compiled_where_fields(const T& expression) {
    return expression.impl_->referenced_fields;
}

template <typename T>
std::optional<IndexableWherePredicate> detail_compiled_where_indexable(
    const T& expression) {
    return expression.impl_->indexable;
}

bool evaluate_where_impl(
    const CompiledWhere& expression,
    const FieldRef* fields,
    int field_count) {
    return expression.valid() && fields != nullptr && field_count >= 0 &&
           query_where_detail::evaluate_expr(*expression.impl_->root, fields, field_count) ==
               query_where_detail::TruthValue::True;
}

bool evaluate_where_impl(
    const CompiledWhere& expression,
    const FeatureRecord& record) {
    return expression.valid() &&
           query_where_detail::evaluate_expr(*expression.impl_->root, record) == query_where_detail::TruthValue::True;
}

}  // namespace query_where_detail

bool evaluate_index_numeric(const FieldRef& value, double literal,
    std::optional<int64_t> integer_literal, AttrOp op) {
    if (value.is_null) return false;
    int64_t integer = 0;
    if (query_where_detail::field_ref_as_int64(value, integer)) {
        return query_where_detail::comparison_matches(integer_literal ? query_where_detail::compare_int64_to_int64(integer, *integer_literal) :
            query_where_detail::compare_int64_to_double(integer, literal), op);
    }
    double actual = 0;
    return !integer_literal && query_where_detail::field_ref_as_double(value, actual) && query_where_detail::compare_numeric(actual, literal, op);
}

bool evaluate_index_string(const FieldRef& value, std::string_view literal, bool uuid, AttrOp op) {
    if (value.is_null) return false;
    if (uuid) {
        if (value.type != FieldType::UUID_1 && value.type != FieldType::UUID_2) return false;
        std::array<char, 32> actual;
        return canonical_uuid_bytes(value.data, value.byte_len, actual) &&
            query_where_detail::compare_string(std::string_view(actual.data(), actual.size()), literal, op);
    }
    return value.type == FieldType::String && query_where_detail::compare_string(value.as_string_view(), literal, op);
}

std::vector<RowSlot> intersect_sorted_fids(
    const std::vector<RowSlot>& left,
    const std::vector<RowSlot>& right) {
    std::vector<RowSlot> result;
    result.reserve(std::min(left.size(), right.size()));
    size_t left_index = 0;
    size_t right_index = 0;
    while (left_index < left.size() && right_index < right.size()) {
        const RowSlot left_value = left[left_index];
        const RowSlot right_value = right[right_index];
        if (left_value < right_value) {
            do {
                ++left_index;
            } while (left_index < left.size() &&
                     left[left_index] == left_value);
        } else if (right_value < left_value) {
            do {
                ++right_index;
            } while (right_index < right.size() &&
                     right[right_index] == right_value);
        } else {
            result.push_back(left_value);
            do {
                ++left_index;
            } while (left_index < left.size() &&
                     left[left_index] == left_value);
            do {
                ++right_index;
            } while (right_index < right.size() &&
                     right[right_index] == right_value);
        }
    }
    return result;
}

bool evaluate_where(
    const CompiledWhere& expression,
    const FieldRef* fields,
    int field_count) {
    return query_where_detail::evaluate_where_impl(
        expression, fields, field_count);
}

bool evaluate_where(
    const CompiledWhere& expression,
    const FeatureRecord& record) {
    return query_where_detail::evaluate_where_impl(expression, record);
}

}  // namespace explorgdb
