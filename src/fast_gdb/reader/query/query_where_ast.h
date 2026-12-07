// src/fast_gdb/reader/query/query_where_ast.h
// WHERE 内部模块拆分后编译/求值两个 TU 共用的 AST 与标量比较原语
// （私有，不安装、不导出）。

#ifndef EXPLORGDB_QUERY_WHERE_AST_H
#define EXPLORGDB_QUERY_WHERE_AST_H

#include "gdb_attribute_index.h"
#include "gdb_table.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace explorgdb {

struct CompiledWhereImpl;

namespace query_where_detail {

enum class TruthValue {
    False,
    True,
    Unknown
};

// ========== Token ==========

enum class TokenKind {
    Identifier,
    Number,
    String,
    LParen,
    RParen,
    Comma,
    OpEq,
    OpNe,
    OpLt,
    OpLe,
    OpGt,
    OpGe,
    KeywordAnd,
    KeywordOr,
    KeywordIn,
    End
};

struct Token {
    TokenKind kind = TokenKind::End;
    std::string text;
};

// ========== 字面量与表达式节点 ==========

struct Literal {
    bool is_string = false;
    bool is_temporal = false;
    bool is_uuid = false;
    std::string string_value;
    FieldType temporal_type = FieldType::DateTime;
    double temporal_value = 0.0;
    int16_t temporal_offset_minutes = 0;
    double numeric_value = 0.0;
    bool numeric_is_integer = false;
    bool numeric_integer_overflow = false;
    bool numeric_integer_overflow_positive = false;
    int64_t integer_value = 0;
};

enum class ExprKind {
    Comparison,
    InList,
    And,
    Or
};

struct Expr {
    ExprKind kind = ExprKind::Comparison;
    std::string field_name;
    size_t field_index = std::numeric_limits<size_t>::max();
    AttrOp op = AttrOp::Eq;
    Literal literal;
    std::vector<Literal> literals;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;
};

// ========== 字段类型分类 ==========

bool is_numeric_field(FieldType type);
bool is_temporal_field(FieldType type);
bool is_string_field(FieldType type);

// ========== 值转换与比较原语 ==========

bool compare_numeric(double left, double right, AttrOp op);
bool comparison_matches(int comparison, AttrOp op);
int compare_int64_to_int64(int64_t left, int64_t right);
int compare_int64_to_double(int64_t integer, double value);
bool compare_int64_to_literal(int64_t actual, const Literal& literal,
                              AttrOp op);
bool compare_double_to_literal(double actual, const Literal& literal,
                               AttrOp op);
bool compare_string(std::string_view left, std::string_view right,
                    AttrOp op);
bool compare_temporal(int64_t actual_milliseconds, const Literal& literal,
                      AttrOp op);
bool field_ref_as_double(const FieldRef& value, double& output);
bool field_ref_as_int64(const FieldRef& value, int64_t& output);
bool field_ref_as_string(const FieldRef& value, std::string_view& output);
bool field_value_as_double(const FieldValue& value, double& output);
bool field_value_as_int64(const FieldValue& value, int64_t& output);
bool field_value_as_string(const FieldValue& value, std::string_view& output);

// ========== 求值（定义在 query_where_eval.cpp） ==========

TruthValue evaluate_expr(const Expr& expression, const FieldRef* fields,
                         int field_count);
TruthValue evaluate_expr(const Expr& expression, const FeatureRecord& record);

// ========== 编译（定义在 query_where_compile.cpp） ==========

std::string lower_copy(std::string value);
std::vector<Token> tokenize(const std::string& text);
std::unique_ptr<Expr> parse_where(const std::vector<Token>& tokens);
bool bind_fields(Expr& expression,
                 const std::unordered_map<std::string, size_t>& indexes,
                 std::vector<size_t>& referenced);
bool validate_literal_types(Expr& expression,
                            const std::vector<FieldDescriptor>& fields,
                            std::string& error);
TruthValue truth_from_bool(bool value);
TruthValue logical_and(TruthValue left, TruthValue right);
TruthValue logical_or(TruthValue left, TruthValue right);

}  // namespace query_where_detail
}  // namespace explorgdb

#endif  // EXPLORGDB_QUERY_WHERE_AST_H
