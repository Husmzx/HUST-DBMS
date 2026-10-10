/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Wangyunlai on 2022/07/05.
//

#include "sql/expr/expression.h"
#include "sql/expr/tuple.h"
#include "sql/expr/arithmetic_operator.hpp"
#include "sql/optimizer/logical_plan_generator.h"
#include "sql/optimizer/physical_plan_generator.h"
#include "sql/stmt/select_stmt.h"
#include "sql/stmt/filter_stmt.h"
#include "session/session.h"
#include "storage/trx/trx.h"

using namespace std;

RC FieldExpr::get_value(const Tuple &tuple, Value &value) const
{
  return tuple.find_cell(TupleCellSpec(table_name(), field_name()), value);
}

bool FieldExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (other.type() != ExprType::FIELD) {
    return false;
  }
  const auto &other_field_expr = static_cast<const FieldExpr &>(other);
  return table_name() == other_field_expr.table_name() && field_name() == other_field_expr.field_name();
}

// TODO: 在进行表达式计算时，`chunk` 包含了所有列，因此可以通过 `field_id` 获取到对应列。
// 后续可以优化成在 `FieldExpr` 中存储 `chunk` 中某列的位置信息。
RC FieldExpr::get_column(Chunk &chunk, Column &column)
{
  if (pos_ != -1) {
    column.reference(chunk.column(pos_));
  } else {
    column.reference(chunk.column(field().meta()->field_id()));
  }
  return RC::SUCCESS;
}

bool ValueExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (other.type() != ExprType::VALUE) {
    return false;
  }
  const auto &other_value_expr = static_cast<const ValueExpr &>(other);
  return value_.compare(other_value_expr.get_value()) == 0;
}

RC ValueExpr::get_value(const Tuple &tuple, Value &value) const
{
  value = value_;
  return RC::SUCCESS;
}

RC ValueExpr::get_column(Chunk &chunk, Column &column)
{
  column.init(value_, chunk.rows());
  return RC::SUCCESS;
}

/////////////////////////////////////////////////////////////////////////////////
CastExpr::CastExpr(unique_ptr<Expression> child, AttrType cast_type) : child_(std::move(child)), cast_type_(cast_type)
{}

CastExpr::~CastExpr() {}

RC CastExpr::cast(const Value &value, Value &cast_value) const
{
  RC rc = RC::SUCCESS;
  if (this->value_type() == value.attr_type()) {
    cast_value = value;
    return rc;
  }
  rc = Value::cast_to(value, cast_type_, cast_value);
  return rc;
}

RC CastExpr::get_value(const Tuple &tuple, Value &result) const
{
  Value value;
  RC rc = child_->get_value(tuple, value);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  return cast(value, result);
}

RC CastExpr::get_column(Chunk &chunk, Column &column)
{
  Column child_column;
  RC rc = child_->get_column(chunk, child_column);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  column.init(cast_type_, child_column.attr_len());
  for (int i = 0; i < child_column.count(); ++i) {
    Value value = child_column.get_value(i);
    Value cast_value;
    rc = cast(value, cast_value);
    if (rc != RC::SUCCESS) {
      return rc;
    }
    column.append_value(cast_value);
  }
  return rc;
}

RC CastExpr::try_get_value(Value &result) const
{
  Value value;
  RC rc = child_->try_get_value(value);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  return cast(value, result);
}

////////////////////////////////////////////////////////////////////////////////

ComparisonExpr::ComparisonExpr(CompOp comp, unique_ptr<Expression> left, unique_ptr<Expression> right)
    : comp_(comp), left_(std::move(left)), right_(std::move(right))
{
}

ComparisonExpr::~ComparisonExpr() {}

RC ComparisonExpr::compare_value(const Value &left, const Value &right, bool &result) const
{
  RC rc  = RC::SUCCESS;
  result = false;

  // is [not] null 只看左边；其它比较只要有一边是 NULL，结果就是 FALSE（含 NULL=NULL、NULL<>NULL，见 00-通用.md V4）
  if (comp_ == IS_NULL) {
    result = left.is_null();
    return rc;
  }
  if (comp_ == IS_NOT_NULL) {
    result = !left.is_null();
    return rc;
  }
  if (left.is_null() || right.is_null()) {
    return rc;
  }

  int cmp_result = left.compare(right);
  switch (comp_) {
    case EQUAL_TO: {
      result = (0 == cmp_result);
    } break;
    case LESS_EQUAL: {
      result = (cmp_result <= 0);
    } break;
    case NOT_EQUAL: {
      result = (cmp_result != 0);
    } break;
    case LESS_THAN: {
      result = (cmp_result < 0);
    } break;
    case GREAT_EQUAL: {
      result = (cmp_result >= 0);
    } break;
    case GREAT_THAN: {
      result = (cmp_result > 0);
    } break;
    default: {
      LOG_WARN("unsupported comparison. %d", comp_);
      rc = RC::INTERNAL;
    } break;
  }

  return rc;
}

RC ComparisonExpr::try_get_value(Value &cell) const
{
  if (left_->type() == ExprType::VALUE && right_->type() == ExprType::VALUE) {
    ValueExpr *  left_value_expr  = static_cast<ValueExpr *>(left_.get());
    ValueExpr *  right_value_expr = static_cast<ValueExpr *>(right_.get());
    const Value &left_cell        = left_value_expr->get_value();
    const Value &right_cell       = right_value_expr->get_value();

    bool value = false;
    RC   rc    = compare_value(left_cell, right_cell, value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to compare tuple cells. rc=%s", strrc(rc));
    } else {
      cell.set_boolean(value);
    }
    return rc;
  }

  return RC::INVALID_ARGUMENT;
}

RC ComparisonExpr::get_value(const Tuple &tuple, Value &value) const
{
  Value left_value;
  Value right_value;

  RC rc = left_->get_value(tuple, left_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }
  rc = right_->get_value(tuple, right_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
    return rc;
  }

  bool bool_value = false;

  rc = compare_value(left_value, right_value, bool_value);
  if (rc == RC::SUCCESS) {
    value.set_boolean(bool_value);
  }
  return rc;
}

RC ComparisonExpr::eval(Chunk &chunk, vector<uint8_t> &select)
{
  RC     rc = RC::SUCCESS;
  Column left_column;
  Column right_column;

  rc = left_->get_column(chunk, left_column);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }
  rc = right_->get_column(chunk, right_column);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
    return rc;
  }
  if (left_column.attr_type() != right_column.attr_type()) {
    LOG_WARN("cannot compare columns with different types");
    return RC::INTERNAL;
  }
  if (left_column.attr_type() == AttrType::INTS) {
    rc = compare_column<int>(left_column, right_column, select);
  } else if (left_column.attr_type() == AttrType::FLOATS) {
    rc = compare_column<float>(left_column, right_column, select);
  } else if (left_column.attr_type() == AttrType::CHARS) {
    int rows = 0;
    if (left_column.column_type() == Column::Type::CONSTANT_COLUMN) {
      rows = right_column.count();
    } else {
      rows = left_column.count();
    }
    for (int i = 0; i < rows; ++i) {
      Value left_val = left_column.get_value(i);
      Value right_val = right_column.get_value(i);
      bool        result   = false;
      rc                   = compare_value(left_val, right_val, result);
      if (rc != RC::SUCCESS) {
        LOG_WARN("failed to compare tuple cells. rc=%s", strrc(rc));
        return rc;
      }
      select[i] &= result ? 1 : 0;
    }

  } else {
    LOG_WARN("unsupported data type %d", left_column.attr_type());
    return RC::INTERNAL;
  }
  return rc;
}

template <typename T>
RC ComparisonExpr::compare_column(const Column &left, const Column &right, vector<uint8_t> &result) const
{
  RC rc = RC::SUCCESS;

  bool left_const  = left.column_type() == Column::Type::CONSTANT_COLUMN;
  bool right_const = right.column_type() == Column::Type::CONSTANT_COLUMN;
  if (left_const && right_const) {
    compare_result<T, true, true>((T *)left.data(), (T *)right.data(), left.count(), result, comp_);
  } else if (left_const && !right_const) {
    compare_result<T, true, false>((T *)left.data(), (T *)right.data(), right.count(), result, comp_);
  } else if (!left_const && right_const) {
    compare_result<T, false, true>((T *)left.data(), (T *)right.data(), left.count(), result, comp_);
  } else {
    compare_result<T, false, false>((T *)left.data(), (T *)right.data(), left.count(), result, comp_);
  }
  return rc;
}

////////////////////////////////////////////////////////////////////////////////
ConjunctionExpr::ConjunctionExpr(Type type, vector<unique_ptr<Expression>> &children)
    : conjunction_type_(type), children_(std::move(children))
{}

RC ConjunctionExpr::get_value(const Tuple &tuple, Value &value) const
{
  RC rc = RC::SUCCESS;
  if (children_.empty()) {
    value.set_boolean(true);
    return rc;
  }

  Value tmp_value;
  for (const unique_ptr<Expression> &expr : children_) {
    rc = expr->get_value(tuple, tmp_value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get value by child expression. rc=%s", strrc(rc));
      return rc;
    }
    bool bool_value = tmp_value.get_boolean();
    if ((conjunction_type_ == Type::AND && !bool_value) || (conjunction_type_ == Type::OR && bool_value)) {
      value.set_boolean(bool_value);
      return rc;
    }
  }

  bool default_value = (conjunction_type_ == Type::AND);
  value.set_boolean(default_value);
  return rc;
}

////////////////////////////////////////////////////////////////////////////////

ArithmeticExpr::ArithmeticExpr(ArithmeticExpr::Type type, Expression *left, Expression *right)
    : arithmetic_type_(type), left_(left), right_(right)
{}
ArithmeticExpr::ArithmeticExpr(ArithmeticExpr::Type type, unique_ptr<Expression> left, unique_ptr<Expression> right)
    : arithmetic_type_(type), left_(std::move(left)), right_(std::move(right))
{}

bool ArithmeticExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (type() != other.type()) {
    return false;
  }
  auto &other_arith_expr = static_cast<const ArithmeticExpr &>(other);
  if (arithmetic_type_ != other_arith_expr.arithmetic_type()) {
    return false;
  }
  // 取负只有左操作数（right_ 是空的）
  if (left_ == nullptr || other_arith_expr.left_ == nullptr) {
    return left_ == nullptr && other_arith_expr.left_ == nullptr;
  }
  if (!left_->equal(*other_arith_expr.left_)) {
    return false;
  }
  if (right_ == nullptr || other_arith_expr.right_ == nullptr) {
    return right_ == nullptr && other_arith_expr.right_ == nullptr;
  }
  return right_->equal(*other_arith_expr.right_);
}
AttrType ArithmeticExpr::value_type() const
{
  if (!right_) {
    return left_->value_type();
  }

  if ((left_->value_type() == AttrType::INTS) &&
   (right_->value_type() == AttrType::INTS) &&
      arithmetic_type_ != Type::DIV) {
    return AttrType::INTS;
  }

  return AttrType::FLOATS;
}

RC ArithmeticExpr::calc_value(const Value &left_value, const Value &right_value, Value &value) const
{
  RC rc = RC::SUCCESS;

  const AttrType target_type = value_type();
  value.set_type(target_type);

  // 有一个操作数是 NULL，结果就是 NULL。不判断的话 NULL 的数据区是 0，会被悄悄当成 0 参与运算。
  // （取负只有左操作数，右边是个没用到的空值）
  if (left_value.is_null() || (arithmetic_type_ != Type::NEGATIVE && right_value.is_null())) {
    value.set_null();
    return rc;
  }

  // 除零：SQL 表达式按题面"运算出现异常按 NULL"、MySQL 也是 NULL。
  // FloatType::divide 原来给的是 float 最大值（那时 miniob 还没有 NULL）；`calc` 语句保持那个老行为
  // （basic.result 记的就是 float 最大值），只有绑定过的 SQL 表达式才打开这个开关。
  if (arithmetic_type_ == Type::DIV && null_on_div_by_zero_ && !right_value.is_null()) {
    const bool zero = (right_value.attr_type() == AttrType::INTS) ? (right_value.get_int() == 0)
                                                                 : (right_value.get_float() == 0.0f);
    if (zero) {
      value.set_null();
      return rc;
    }
  }

  switch (arithmetic_type_) {
    case Type::ADD: {
      Value::add(left_value, right_value, value);
    } break;

    case Type::SUB: {
      Value::subtract(left_value, right_value, value);
    } break;

    case Type::MUL: {
      Value::multiply(left_value, right_value, value);
    } break;

    case Type::DIV: {
      Value::divide(left_value, right_value, value);
    } break;

    case Type::NEGATIVE: {
      Value::negative(left_value, value);
    } break;

    default: {
      rc = RC::INTERNAL;
      LOG_WARN("unsupported arithmetic type. %d", arithmetic_type_);
    } break;
  }
  return rc;
}

template <bool LEFT_CONSTANT, bool RIGHT_CONSTANT>
RC ArithmeticExpr::execute_calc(
    const Column &left, const Column &right, Column &result, Type type, AttrType attr_type) const
{
  RC rc = RC::SUCCESS;
  switch (type) {
    case Type::ADD: {
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, AddOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, AddOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
    } break;
    case Type::SUB:
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, SubtractOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, SubtractOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    case Type::MUL:
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, MultiplyOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, MultiplyOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    case Type::DIV:
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, DivideOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, DivideOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    case Type::NEGATIVE:
      if (attr_type == AttrType::INTS) {
        unary_operator<LEFT_CONSTANT, int, NegateOperator>((int *)left.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        unary_operator<LEFT_CONSTANT, float, NegateOperator>(
            (float *)left.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    default: rc = RC::UNIMPLEMENTED; break;
  }
  if (rc == RC::SUCCESS) {
    result.set_count(result.capacity());
  }
  return rc;
}

RC ArithmeticExpr::get_value(const Tuple &tuple, Value &value) const
{
  RC rc = RC::SUCCESS;

  Value left_value;
  Value right_value;

  rc = left_->get_value(tuple, left_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }
  // 取负（NEGATIVE）没有右操作数
  if (right_ != nullptr) {
    rc = right_->get_value(tuple, right_value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
      return rc;
    }
  }
  return calc_value(left_value, right_value, value);
}
RC ArithmeticExpr::get_column(Chunk &chunk, Column &column)
{
  RC rc = RC::SUCCESS;
  if (pos_ != -1) {
    column.reference(chunk.column(pos_));
    return rc;
  }
  Column left_column;
  Column right_column;

  rc = left_->get_column(chunk, left_column);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get column of left expression. rc=%s", strrc(rc));
    return rc;
  }
  // 取负（NEGATIVE）没有右操作数
  if (right_ != nullptr) {
    rc = right_->get_column(chunk, right_column);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get column of right expression. rc=%s", strrc(rc));
      return rc;
    }
  }
  return calc_column(left_column, right_column, column);
}

RC ArithmeticExpr::calc_column(const Column &left_column, const Column &right_column, Column &column) const
{
  RC rc = RC::SUCCESS;

  const AttrType target_type = value_type();
  column.init(target_type, left_column.attr_len(), max(left_column.count(), right_column.count()));
  bool left_const  = left_column.column_type() == Column::Type::CONSTANT_COLUMN;
  bool right_const = right_column.column_type() == Column::Type::CONSTANT_COLUMN;
  if (left_const && right_const) {
    column.set_column_type(Column::Type::CONSTANT_COLUMN);
    rc = execute_calc<true, true>(left_column, right_column, column, arithmetic_type_, target_type);
  } else if (left_const && !right_const) {
    column.set_column_type(Column::Type::NORMAL_COLUMN);
    rc = execute_calc<true, false>(left_column, right_column, column, arithmetic_type_, target_type);
  } else if (!left_const && right_const) {
    column.set_column_type(Column::Type::NORMAL_COLUMN);
    rc = execute_calc<false, true>(left_column, right_column, column, arithmetic_type_, target_type);
  } else {
    column.set_column_type(Column::Type::NORMAL_COLUMN);
    rc = execute_calc<false, false>(left_column, right_column, column, arithmetic_type_, target_type);
  }
  return rc;
}

RC ArithmeticExpr::try_get_value(Value &value) const
{
  RC rc = RC::SUCCESS;

  Value left_value;
  Value right_value;

  rc = left_->try_get_value(left_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }

  if (right_) {
    rc = right_->try_get_value(right_value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
      return rc;
    }
  }

  return calc_value(left_value, right_value, value);
}

////////////////////////////////////////////////////////////////////////////////

UnboundAggregateExpr::UnboundAggregateExpr(const char *aggregate_name, Expression *child)
    : aggregate_name_(aggregate_name), child_(child)
{}

UnboundAggregateExpr::UnboundAggregateExpr(const char *aggregate_name, unique_ptr<Expression> child)
    : aggregate_name_(aggregate_name), child_(std::move(child))
{}

////////////////////////////////////////////////////////////////////////////////
AggregateExpr::AggregateExpr(Type type, Expression *child) : aggregate_type_(type), child_(child) {}

AggregateExpr::AggregateExpr(Type type, unique_ptr<Expression> child) : aggregate_type_(type), child_(std::move(child))
{}

RC AggregateExpr::get_column(Chunk &chunk, Column &column)
{
  RC rc = RC::SUCCESS;
  if (pos_ != -1) {
    column.reference(chunk.column(pos_));
  } else {
    rc = RC::INTERNAL;
  }
  return rc;
}

bool AggregateExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (other.type() != type()) {
    return false;
  }
  const AggregateExpr &other_aggr_expr = static_cast<const AggregateExpr &>(other);
  return aggregate_type_ == other_aggr_expr.aggregate_type() && child_->equal(*other_aggr_expr.child());
}

unique_ptr<Aggregator> AggregateExpr::create_aggregator() const
{
  unique_ptr<Aggregator> aggregator;
  switch (aggregate_type_) {
    case Type::SUM: {
      aggregator = make_unique<SumAggregator>();
      break;
    }
    case Type::COUNT: {
      aggregator = make_unique<CountAggregator>();
      break;
    }
    case Type::AVG: {
      aggregator = make_unique<AvgAggregator>();
      break;
    }
    case Type::MAX: {
      aggregator = make_unique<MaxAggregator>();
      break;
    }
    case Type::MIN: {
      aggregator = make_unique<MinAggregator>();
      break;
    }
    default: {
      ASSERT(false, "unsupported aggregate type");
      break;
    }
  }
  return aggregator;
}

RC AggregateExpr::get_value(const Tuple &tuple, Value &value) const
{
  return tuple.find_cell(TupleCellSpec(name()), value);
}

RC AggregateExpr::type_from_string(const char *type_str, AggregateExpr::Type &type)
{
  RC rc = RC::SUCCESS;
  if (0 == strcasecmp(type_str, "count")) {
    type = Type::COUNT;
  } else if (0 == strcasecmp(type_str, "sum")) {
    type = Type::SUM;
  } else if (0 == strcasecmp(type_str, "avg")) {
    type = Type::AVG;
  } else if (0 == strcasecmp(type_str, "max")) {
    type = Type::MAX;
  } else if (0 == strcasecmp(type_str, "min")) {
    type = Type::MIN;
  } else {
    rc = RC::INVALID_ARGUMENT;
  }
  return rc;
}

SubQueryExpr::SubQueryExpr(shared_ptr<SelectStmt> select_stmt, Mode mode, unique_ptr<Expression> left)
    : SubQueryExpr(std::move(select_stmt), mode, std::move(left), make_shared<Result>())
{}

// SelectSqlNode 在头文件里只有前置声明，析构要在这里（完整类型可见）实例化
UnboundSubQueryExpr::~UnboundSubQueryExpr() = default;

SubQueryExpr::SubQueryExpr(
    shared_ptr<SelectStmt> select_stmt, Mode mode, unique_ptr<Expression> left, shared_ptr<Result> result)
    : select_stmt_(std::move(select_stmt)), mode_(mode), left_(std::move(left)), result_(std::move(result))
{
  // 与标量比较时，值的类型由子查询那一列决定（优化器要靠它决定是否插入类型转换）；
  // in / not in 的结果是布尔
  if (mode_ == Mode::SCALAR && select_stmt_ != nullptr && select_stmt_->query_expressions().size() == 1) {
    value_type_ = select_stmt_->query_expressions()[0]->value_type();
  } else {
    value_type_ = AttrType::BOOLEANS;
  }
}

SubQueryExpr::~SubQueryExpr() = default;

unique_ptr<Expression> SubQueryExpr::copy() const
{
  unique_ptr<SubQueryExpr> copied(
      new SubQueryExpr(select_stmt_, mode_, left_ == nullptr ? nullptr : left_->copy(), result_));
  copied->correlated_ = correlated_;
  copied->level_      = level_;
  copied->runtime_    = runtime_;
  copied->session_    = session_;
  return copied;
}

/**
 * @brief 这个表达式树里有没有用到父查询的列（直接 OUTER_FIELD，或嵌着一层相关的子查询）
 * @details 判定必须在绑定阶段做：等到执行阶段才发现，聚合算子会把内层的错误吞掉，
 * 子查询会给出一个空的错误结果并被缓存，外层就永远拿不到正确的值。
 */
static bool expr_refers_outer(Expression *expr)
{
  if (expr == nullptr) {
    return false;
  }

  switch (expr->type()) {
    case ExprType::OUTER_FIELD: {
      return true;
    }
    case ExprType::SUB_QUERY: {
      // 嵌着的子查询自己已经判定过了（绑定是自下而上的）：它相关，本层也就相关
      return static_cast<SubQueryExpr *>(expr)->correlated();
    }
    case ExprType::COMPARISON: {
      auto *comparison_expr = static_cast<ComparisonExpr *>(expr);
      return expr_refers_outer(comparison_expr->left().get()) || expr_refers_outer(comparison_expr->right().get());
    }
    case ExprType::CONJUNCTION: {
      for (auto &child : static_cast<ConjunctionExpr *>(expr)->children()) {
        if (expr_refers_outer(child.get())) {
          return true;
        }
      }
      return false;
    }
    case ExprType::ARITHMETIC: {
      auto *arithmetic_expr = static_cast<ArithmeticExpr *>(expr);
      return expr_refers_outer(arithmetic_expr->left().get()) ||
             (arithmetic_expr->right() != nullptr && expr_refers_outer(arithmetic_expr->right().get()));
    }
    case ExprType::CAST: {
      return expr_refers_outer(static_cast<CastExpr *>(expr)->child().get());
    }
    case ExprType::AGGREGATION: {
      return expr_refers_outer(static_cast<AggregateExpr *>(expr)->child().get());
    }
    default: {
      return false;
    }
  }
}

/// 子查询语句里有没有用到父查询的列：选择列表、where、group by、order by 都要看
static bool select_stmt_refers_outer(SelectStmt *select_stmt)
{
  if (select_stmt == nullptr) {
    return false;
  }

  for (auto &expr : select_stmt->query_expressions()) {
    if (expr_refers_outer(expr.get())) {
      return true;
    }
  }
  for (auto &expr : select_stmt->group_by()) {
    if (expr_refers_outer(expr.get())) {
      return true;
    }
  }
  for (auto &expr : select_stmt->order_by()) {
    if (expr_refers_outer(expr.get())) {
      return true;
    }
  }

  FilterStmt *filter_stmt = select_stmt->filter_stmt();
  if (filter_stmt != nullptr) {
    for (FilterUnit *unit : filter_stmt->filter_units()) {
      if (expr_refers_outer(unit->left_expr().get()) || expr_refers_outer(unit->right_expr().get()) ||
          expr_refers_outer(unit->sub_query_expr().get())) {
        return true;
      }
    }
  }
  return false;
}

void SubQueryExpr::set_outer_context(int level, shared_ptr<SubQueryRuntime> runtime)
{
  level_      = level;
  runtime_    = std::move(runtime);
  correlated_ = select_stmt_refers_outer(select_stmt_.get());
  if (correlated_) {
    LOG_TRACE("the sub query refers to the outer query, it will be executed once per outer row");
  }
}

RC SubQueryExpr::execute(Session *session)
{
  // 相关子查询要按外层每一行重算，这里只记下 session（重算时要用它拿 trx）
  session_ = session;
  if (correlated_) {
    return RC::SUCCESS;
  }
  if (result_->executed) {
    return result_->status;
  }

  RC rc = run(session);
  if (rc != RC::SUCCESS && runtime_ != nullptr && runtime_->outer_unavailable) {
    // 兜底：静态判定漏掉的父查询引用。改判为相关子查询，到取值时按行重算。
    // 不能把这次的失败记进 result_，否则外层语句会以 FAILURE 收场。
    runtime_->outer_unavailable = false;
    correlated_                 = true;
    LOG_TRACE("the sub query turns out to refer to the outer query, it will be executed once per outer row");
    return RC::SUCCESS;
  }

  result_->executed = true;
  result_->status   = rc;
  return rc;
}

RC SubQueryExpr::run(Session *session) const
{
  if (select_stmt_ == nullptr) {
    LOG_WARN("the sub query statement is null");
    return RC::INTERNAL;
  }

  result_->values.clear();

  RC rc = RC::SUCCESS;

  // 规划会把语句的投影 move 进逻辑计划（LogicalPlanGenerator::create_plan），所以一个 SelectStmt 只能规划一次。
  // 相关子查询每扫一行外层就要重算，这里先留一份投影，规划完放回去，语句才能反复规划。
  vector<unique_ptr<Expression>> saved_query_expressions;
  for (auto &expr : select_stmt_->query_expressions()) {
    saved_query_expressions.emplace_back(expr->copy());
  }

  unique_ptr<LogicalOperator> logical_operator;
  rc = LogicalPlanGenerator().create(select_stmt_.get(), logical_operator);
  if (select_stmt_->query_expressions().empty()) {
    select_stmt_->query_expressions().swap(saved_query_expressions);
  }
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create the logical plan of the sub query. rc=%s", strrc(rc));
    return rc;
  }

  unique_ptr<PhysicalOperator> physical_operator;
  rc = PhysicalPlanGenerator().create(*logical_operator, physical_operator, session);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create the physical plan of the sub query. rc=%s", strrc(rc));
    return rc;
  }

  Trx *trx = session->current_trx();
  if (trx != nullptr) {
    trx->start_if_need();
  }
  rc = physical_operator->open(trx);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to open the sub query operator. rc=%s", strrc(rc));
    return rc;
  }

  while (OB_SUCC(physical_operator->next())) {
    Tuple *tuple = physical_operator->current_tuple();
    Value  value;
    rc = tuple->cell_at(0, value);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to get the value of the sub query. rc=%s", strrc(rc));
      break;
    }
    result_->values.push_back(value);
  }
  if (rc == RC::RECORD_EOF) {
    rc = RC::SUCCESS;
  }

  RC close_rc = physical_operator->close();
  if (OB_SUCC(rc)) {
    rc = close_rc;
  }

  // 与标量比较时子查询只能有一行（MySQL: Subquery returns more than 1 row）。
  // 非相关子查询靠这里在计划阶段就失败：等执行到一半再报错，输出里已经写了表头，就成不了 FAILURE。
  if (OB_SUCC(rc) && mode_ == Mode::SCALAR && result_->values.size() > 1) {
    LOG_WARN("the sub query returns %d rows, but only one is allowed", static_cast<int>(result_->values.size()));
    rc = RC::INVALID_ARGUMENT;
  }

  return rc;
}

RC SubQueryExpr::correlated_value(const Tuple &tuple, Value &value) const
{
  if (runtime_ == nullptr || session_ == nullptr) {
    LOG_WARN("the correlated sub query has no runtime or session");
    return RC::INTERNAL;
  }

  const size_t saved = runtime_->tuples.size();

  // 按层号对齐：外层语句跑内层之前，第 0..level_-1 层的行已经在栈上了
  runtime_->tuples.resize(level_);
  runtime_->tuples.push_back(&tuple);
  runtime_->outer_unavailable = false;

  RC rc = run(session_);

  runtime_->tuples.resize(saved);
  runtime_->outer_unavailable = false;
  if (OB_FAIL(rc)) {
    return rc;
  }

  return value_of(tuple, value);
}

RC SubQueryExpr::get_value(const Tuple &tuple, Value &value) const
{
  if (correlated_) {
    return correlated_value(tuple, value);
  }

  if (!result_->executed) {
    LOG_WARN("the sub query has not been executed");
    return RC::INTERNAL;
  }
  if (result_->status != RC::SUCCESS) {
    return result_->status;
  }

  return value_of(tuple, value);
}

RC SubQueryExpr::value_of(const Tuple &tuple, Value &value) const
{
  if (mode_ == Mode::SCALAR) {
    if (result_->values.size() > 1) {
      // MySQL: Subquery returns more than 1 row
      LOG_WARN("the sub query returns %d rows", static_cast<int>(result_->values.size()));
      return RC::INVALID_ARGUMENT;
    }
    if (result_->values.empty()) {
      value.set_type(value_type_);
      value.set_null();
      return RC::SUCCESS;
    }
    value = result_->values[0];
    return RC::SUCCESS;
  }

  if (left_ == nullptr) {
    LOG_WARN("the left operand of the sub query is null");
    return RC::INTERNAL;
  }

  Value left_value;
  RC    rc = left_->get_value(tuple, left_value);
  if (OB_FAIL(rc)) {
    return rc;
  }

  // NULL 与任何值比较都是 FALSE（00-通用.md V4）：左边是 NULL 时 in 和 not in 都不命中
  if (left_value.is_null()) {
    value.set_boolean(false);
    return RC::SUCCESS;
  }

  bool found    = false;
  bool has_null = false;
  for (const Value &item : result_->values) {
    if (item.is_null()) {
      has_null = true;
      continue;
    }
    if (left_value.compare(item) == 0) {
      found = true;
      break;
    }
  }

  // not in 里只要有一个 NULL，结果既不是 TRUE 也不是 FALSE，WHERE 里按 FALSE 处理（MySQL 同）
  value.set_boolean(mode_ == Mode::IN ? found : (!found && !has_null));
  return RC::SUCCESS;
}

bool OuterFieldExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (other.type() != ExprType::OUTER_FIELD) {
    return false;
  }
  const auto &other_outer_field_expr = static_cast<const OuterFieldExpr &>(other);
  return depth_ == other_outer_field_expr.depth_ && field_.table_name() == other_outer_field_expr.field_.table_name() &&
         field_.field_name() == other_outer_field_expr.field_.field_name();
}

RC OuterFieldExpr::get_value(const Tuple &tuple, Value &value) const
{
  if (runtime_ == nullptr || depth_ < 0 || static_cast<size_t>(depth_) >= runtime_->tuples.size() ||
      runtime_->tuples[depth_] == nullptr) {
    // 父查询那一行还没准备好（计划阶段跑内层就是这种情形）：让 SubQueryExpr 改成按行重算
    if (runtime_ != nullptr) {
      runtime_->outer_unavailable = true;
    }
    LOG_TRACE("the outer tuple of level %d is not available yet", depth_);
    return RC::INVALID_ARGUMENT;
  }

  TupleCellSpec spec(field_.table_name(), field_.field_name());
  return runtime_->tuples[depth_]->find_cell(spec, value);
}
