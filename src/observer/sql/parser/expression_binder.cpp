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
// Created by Wangyunlai on 2024/05/29.
//

#include "common/log/log.h"
#include "common/lang/string.h"
#include "common/lang/ranges.h"
#include "sql/parser/expression_binder.h"
#include "sql/expr/expression_iterator.h"
#include "sql/stmt/select_stmt.h"

using namespace common;

Table *BinderContext::find_table(const char *table_name) const
{
  // 表名限定符与 Db::find_table 一致，区分大小写（MySQL 在 Linux 上也是如此：from T 与 T.id 都找不到表 t）；
  // 列名才不区分大小写。若这里不区分，select T.id from t 会成功而 where T.id=1 却失败，两条路径不一致。
  auto pred = [table_name](Table *table) { return 0 == strcmp(table_name, table->name()); };
  auto iter = ranges::find_if(query_tables_, pred);
  if (iter == query_tables_.end()) {
    return nullptr;
  }
  return *iter;
}

Table *BinderContext::find_table_in_chain(const char *table_name, int *level) const
{
  for (const BinderContext *ctx = this; ctx != nullptr; ctx = ctx->outer()) {
    Table *table = ctx->find_table(table_name);
    if (table != nullptr) {
      if (level != nullptr) {
        *level = ctx->level();
      }
      return table;
    }
  }
  return nullptr;
}

Table *BinderContext::find_field_table_in_chain(const char *field_name, int *level) const
{
  for (const BinderContext *ctx = this; ctx != nullptr; ctx = ctx->outer()) {
    Table *found = nullptr;
    for (Table *candidate : ctx->query_tables()) {
      if (nullptr == candidate->table_meta().field(field_name)) {
        continue;
      }
      if (nullptr != found) {
        // 同一层里几张表都有这一列：歧义（与不带表名的列在本层的规则一致）
        LOG_INFO("column is ambiguous in level %d: %s", ctx->level(), field_name);
        return nullptr;
      }
      found = candidate;
    }
    if (found != nullptr) {
      if (level != nullptr) {
        *level = ctx->level();
      }
      return found;
    }
  }
  return nullptr;
}

////////////////////////////////////////////////////////////////////////////////
// 表头里的列名：单表查询不带表名（哪怕写成 t.id），多表查询每列都带表名（t1.id）。见《实验需求文档》§4
static string field_display_name(const BinderContext &context, Table *table, const char *field_name)
{
  if (context.query_tables().size() > 1) {
    return string(table->name()) + "." + field_name;
  }
  return field_name;
}

static void wildcard_fields(const BinderContext &context, Table *table, vector<unique_ptr<Expression>> &expressions)
{
  const TableMeta &table_meta = table->table_meta();
  const int        field_num  = table_meta.field_num();
  for (int i = table_meta.sys_field_num(); i < field_num; i++) {
    Field      field(table, table_meta.field(i));
    FieldExpr *field_expr = new FieldExpr(field);
    field_expr->set_name(field_display_name(context, table, field.field_name()));
    expressions.emplace_back(field_expr);
  }
}

RC ExpressionBinder::bind_expression(unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  switch (expr->type()) {
    case ExprType::STAR: {
      return bind_star_expression(expr, bound_expressions);
    } break;

    case ExprType::UNBOUND_FIELD: {
      return bind_unbound_field_expression(expr, bound_expressions);
    } break;

    case ExprType::UNBOUND_AGGREGATION: {
      return bind_aggregate_expression(expr, bound_expressions);
    } break;

    case ExprType::FIELD: {
      return bind_field_expression(expr, bound_expressions);
    } break;

    case ExprType::VALUE: {
      return bind_value_expression(expr, bound_expressions);
    } break;

    case ExprType::CAST: {
      return bind_cast_expression(expr, bound_expressions);
    } break;

    case ExprType::COMPARISON: {
      return bind_comparison_expression(expr, bound_expressions);
    } break;

    case ExprType::CONJUNCTION: {
      return bind_conjunction_expression(expr, bound_expressions);
    } break;

    case ExprType::ARITHMETIC: {
      return bind_arithmetic_expression(expr, bound_expressions);
    } break;

    case ExprType::UNBOUND_SUB_QUERY: {
      return bind_unbound_sub_query_expression(expr, bound_expressions);
    } break;

    case ExprType::AGGREGATION: {
      ASSERT(false, "shouldn't be here");
    } break;

    default: {
      LOG_WARN("unknown expression type: %d", static_cast<int>(expr->type()));
      return RC::INTERNAL;
    }
  }
  return RC::INTERNAL;
}

RC ExpressionBinder::bind_star_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto star_expr = static_cast<StarExpr *>(expr.get());

  vector<Table *> tables_to_wildcard;

  const char *table_name = star_expr->table_name();
  if (!is_blank(table_name) && 0 != strcmp(table_name, "*")) {
    Table *table = context_.find_table(table_name);
    if (nullptr == table) {
      LOG_INFO("no such table in from list: %s", table_name);
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }

    tables_to_wildcard.push_back(table);
  } else {
    const vector<Table *> &all_tables = context_.query_tables();
    tables_to_wildcard.insert(tables_to_wildcard.end(), all_tables.begin(), all_tables.end());
  }

  for (Table *table : tables_to_wildcard) {
    wildcard_fields(context_, table, bound_expressions);
  }

  return RC::SUCCESS;
}

RC ExpressionBinder::bind_unbound_field_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto unbound_field_expr = static_cast<UnboundFieldExpr *>(expr.get());

  const char *table_name = unbound_field_expr->table_name();
  const char *field_name = unbound_field_expr->field_name();

  Table *table = nullptr;
  int    level = context_.level();
  if (is_blank(table_name)) {
    if (context_.query_tables().size() == 1) {
      table = context_.query_tables()[0];
      if (nullptr == table->table_meta().field(field_name)) {
        table = nullptr;  // 本层这张表没有这一列，往下走去找外层
      }
    } else {
      // 多表查询里不带表名的列：只有一张表有这一列才算数；几张表都有是歧义（MySQL: Column 'id' is ambiguous），
      // 都没有是未知列。where 条件里同样的规则在 FilterStmt 的 get_table_and_field。
      for (Table *candidate : context_.query_tables()) {
        if (nullptr == candidate->table_meta().field(field_name)) {
          continue;
        }
        if (nullptr != table) {
          LOG_INFO("column is ambiguous: %s", field_name);
          return RC::INVALID_ARGUMENT;
        }
        table = candidate;
      }
    }
    if (nullptr == table) {
      // 本层几层都没有这一列，再看外层（相关子查询引用父查询的列）
      table = context_.find_field_table_in_chain(field_name, &level);
      if (nullptr == table) {
        LOG_INFO("no such field in any table of the from list: %s", field_name);
        return RC::SCHEMA_FIELD_MISSING;
      }
    }
  } else {
    table = context_.find_table(table_name);
    if (nullptr == table) {
      // 本层没有这张表，再看外层（相关子查询）
      table = context_.find_table_in_chain(table_name, &level);
      if (nullptr == table) {
        LOG_INFO("no such table in from list: %s", table_name);
        return RC::SCHEMA_TABLE_NOT_EXIST;
      }
    }
    if (nullptr == table->table_meta().field(field_name)) {
      LOG_INFO("no such field in table: %s.%s", table_name, field_name);
      return RC::SCHEMA_FIELD_MISSING;
    }
  }

  // 命中外层的列：相关子查询，运行期从外层元组栈里取
  if (level != context_.level()) {
    if (0 == strcmp(field_name, "*")) {
      LOG_WARN("a wildcard of the outer query is not supported in a sub query: %s.*", table_name);
      return RC::UNSUPPORTED;
    }
    if (context_.sub_query_runtime() == nullptr) {
      LOG_WARN("the outer column is used but there is no sub query runtime");
      return RC::INTERNAL;
    }
    bound_expressions.emplace_back(
        make_unique<OuterFieldExpr>(Field(table, table->table_meta().field(field_name)), level, context_.sub_query_runtime()));
    return RC::SUCCESS;
  }

  if (0 == strcmp(field_name, "*")) {
    wildcard_fields(context_, table, bound_expressions);
  } else {
    const FieldMeta *field_meta = table->table_meta().field(field_name);
    if (nullptr == field_meta) {
      LOG_INFO("no such field in table: %s.%s", table_name, field_name);
      return RC::SCHEMA_FIELD_MISSING;
    }

    Field      field(table, field_meta);
    FieldExpr *field_expr = new FieldExpr(field);
    field_expr->set_name(field_display_name(context_, table, field_name));
    bound_expressions.emplace_back(field_expr);
  }

  return RC::SUCCESS;
}

RC ExpressionBinder::bind_field_expression(
    unique_ptr<Expression> &field_expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  bound_expressions.emplace_back(std::move(field_expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_value_expression(
    unique_ptr<Expression> &value_expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  bound_expressions.emplace_back(std::move(value_expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_cast_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto cast_expr = static_cast<CastExpr *>(expr.get());

  vector<unique_ptr<Expression>> child_bound_expressions;
  unique_ptr<Expression>        &child_expr = cast_expr->child();

  RC rc = bind_expression(child_expr, child_bound_expressions);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid children number of cast expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &child = child_bound_expressions[0];
  if (child.get() == child_expr.get()) {
    return RC::SUCCESS;
  }

  child_expr.reset(child.release());
  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_comparison_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto comparison_expr = static_cast<ComparisonExpr *>(expr.get());

  vector<unique_ptr<Expression>> child_bound_expressions;
  unique_ptr<Expression>        &left_expr  = comparison_expr->left();
  unique_ptr<Expression>        &right_expr = comparison_expr->right();

  RC rc = bind_expression(left_expr, child_bound_expressions);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid left children number of comparison expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &left = child_bound_expressions[0];
  if (left.get() != left_expr.get()) {
    left_expr.reset(left.release());
  }

  child_bound_expressions.clear();
  rc = bind_expression(right_expr, child_bound_expressions);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid right children number of comparison expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &right = child_bound_expressions[0];
  if (right.get() != right_expr.get()) {
    right_expr.reset(right.release());
  }

  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_conjunction_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto conjunction_expr = static_cast<ConjunctionExpr *>(expr.get());

  vector<unique_ptr<Expression>>  child_bound_expressions;
  vector<unique_ptr<Expression>> &children = conjunction_expr->children();

  for (unique_ptr<Expression> &child_expr : children) {
    child_bound_expressions.clear();

    RC rc = bind_expression(child_expr, child_bound_expressions);
    if (rc != RC::SUCCESS) {
      return rc;
    }

    if (child_bound_expressions.size() != 1) {
      LOG_WARN("invalid children number of conjunction expression: %d", child_bound_expressions.size());
      return RC::INVALID_ARGUMENT;
    }

    unique_ptr<Expression> &child = child_bound_expressions[0];
    if (child.get() != child_expr.get()) {
      child_expr.reset(child.release());
    }
  }

  bound_expressions.emplace_back(std::move(expr));

  return RC::SUCCESS;
}

RC ExpressionBinder::bind_arithmetic_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto arithmetic_expr = static_cast<ArithmeticExpr *>(expr.get());

  vector<unique_ptr<Expression>> child_bound_expressions;
  unique_ptr<Expression>        &left_expr  = arithmetic_expr->left();
  unique_ptr<Expression>        &right_expr = arithmetic_expr->right();

  // * 和 t.* 不是表达式，不能参与运算（MySQL: 语法错误）。不拦住的话它们展开成各列，只有一列的表上会被当成 col+1
  if (left_expr->type() == ExprType::STAR || (right_expr != nullptr && right_expr->type() == ExprType::STAR)) {
    LOG_INFO("a star cannot be an operand of an arithmetic expression");
    return RC::INVALID_ARGUMENT;
  }

  // 绑定过的就是 SQL 查询里的表达式：除零得 NULL（`calc` 语句不走绑定，保持 float 最大值的老行为）
  arithmetic_expr->set_null_on_div_by_zero(true);

  RC rc = bind_expression(left_expr, child_bound_expressions);
  if (OB_FAIL(rc)) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid left children number of comparison expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &left = child_bound_expressions[0];
  if (left.get() != left_expr.get()) {
    left_expr.reset(left.release());
  }

  // 取负（NEGATIVE，文法里的 '-' expression）只有一个操作数，右边是空的：没东西可绑，直接收工
  if (right_expr == nullptr) {
    bound_expressions.emplace_back(std::move(expr));
    return RC::SUCCESS;
  }
  child_bound_expressions.clear();
  rc = bind_expression(right_expr, child_bound_expressions);
  if (OB_FAIL(rc)) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid right children number of comparison expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &right = child_bound_expressions[0];
  if (right.get() != right_expr.get()) {
    right_expr.reset(right.release());
  }

  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC check_aggregate_expression(AggregateExpr &expression)
{
  // 必须有一个子表达式
  Expression *child_expression = expression.child().get();
  if (nullptr == child_expression) {
    LOG_WARN("child expression of aggregate expression is null");
    return RC::INVALID_ARGUMENT;
  }

  // 校验数据类型与聚合类型是否匹配
  AggregateExpr::Type aggregate_type   = expression.aggregate_type();
  AttrType            child_value_type = child_expression->value_type();
  switch (aggregate_type) {
    case AggregateExpr::Type::SUM:
    case AggregateExpr::Type::AVG: {
      // 仅支持数值类型
      if (!is_numerical_type(child_value_type)) {
        LOG_WARN("invalid child value type for aggregate expression: %d", static_cast<int>(child_value_type));
        return RC::INVALID_ARGUMENT;
      }
    } break;

    case AggregateExpr::Type::COUNT:
    case AggregateExpr::Type::MAX:
    case AggregateExpr::Type::MIN: {
      // 任何类型都支持
    } break;
  }

  // 子表达式中不能再包含聚合表达式
  function<RC(unique_ptr<Expression>&)> check_aggregate_expr = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    if (expr->type() == ExprType::AGGREGATION) {
      LOG_WARN("aggregate expression cannot be nested");
      return RC::INVALID_ARGUMENT;
    }
    rc = ExpressionIterator::iterate_child_expr(*expr, check_aggregate_expr);
    return rc;
  };

  RC rc = ExpressionIterator::iterate_child_expr(expression, check_aggregate_expr);

  return rc;
}

RC ExpressionBinder::bind_aggregate_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto unbound_aggregate_expr = static_cast<UnboundAggregateExpr *>(expr.get());
  const char *aggregate_name = unbound_aggregate_expr->aggregate_name();
  AggregateExpr::Type aggregate_type;
  RC rc = AggregateExpr::type_from_string(aggregate_name, aggregate_type);
  if (OB_FAIL(rc)) {
    LOG_WARN("invalid aggregate name: %s", aggregate_name);
    return rc;
  }

  unique_ptr<Expression>        &child_expr = unbound_aggregate_expr->child();
  vector<unique_ptr<Expression>> child_bound_expressions;

  if (child_expr->type() == ExprType::STAR) {
    // 只有不带表名的 count(*) 合法。MySQL 对 max(*)、count(t.*) 都是语法错误；不拦住的话它们会展开成各列，
    // 在只有一列的表上还会被当成 max(col) / count(col)
    auto star_expr = static_cast<StarExpr *>(child_expr.get());
    if (aggregate_type != AggregateExpr::Type::COUNT || !is_blank(star_expr->table_name())) {
      LOG_INFO("only count(*) accepts a star: %s", aggregate_name);
      return RC::INVALID_ARGUMENT;
    }
    ValueExpr *value_expr = new ValueExpr(Value(1));
    child_expr.reset(value_expr);
  } else {
    rc = bind_expression(child_expr, child_bound_expressions);
    if (OB_FAIL(rc)) {
      return rc;
    }

    if (child_bound_expressions.size() != 1) {
      LOG_WARN("invalid children number of aggregate expression: %d", child_bound_expressions.size());
      return RC::INVALID_ARGUMENT;
    }

    if (child_bound_expressions[0].get() != child_expr.get()) {
      child_expr.reset(child_bound_expressions[0].release());
    }
  }

  auto aggregate_expr = make_unique<AggregateExpr>(aggregate_type, std::move(child_expr));
  if (aggregate_expr->child()->type() == ExprType::FIELD && context_.query_tables().size() == 1) {
    // 单表查询的表头不带表名，聚合也一样：max(t.num) 输出 max(num)。函数名保持用户写的样子
    aggregate_expr->set_name(string(aggregate_name) + "(" + aggregate_expr->child()->name() + ")");
  } else {
    aggregate_expr->set_name(unbound_aggregate_expr->name());
  }
  rc = check_aggregate_expression(*aggregate_expr);
  if (OB_FAIL(rc)) {
    return rc;
  }

  bound_expressions.emplace_back(std::move(aggregate_expr));
  return RC::SUCCESS;
}

/**
 * @brief 绑定括号里的子查询：把语法树解析成 SelectStmt，换成 SubQueryExpr
 * @details 子查询自己带 from，用它自己的表上下文（SelectStmt::create 内部再建一个 BinderContext），
 * 外层的表不参与 —— 简单子查询不与主查询关联。
 */
RC ExpressionBinder::bind_unbound_sub_query_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  if (context_.db() == nullptr) {
    LOG_WARN("no db in the binder context, cannot bind a sub query");
    return RC::INTERNAL;
  }

  auto unbound_sub_query_expr = static_cast<UnboundSubQueryExpr *>(expr.get());

  Stmt *stmt = nullptr;
  // 把本层的绑定上下文传下去：子查询里引用父查询的列时才能认出来（相关子查询）
  RC rc = SelectStmt::create(context_.db(), *unbound_sub_query_expr->node(), stmt, &context_);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create the statement of the sub query. rc=%s", strrc(rc));
    return rc;
  }

  shared_ptr<SelectStmt> select_stmt(static_cast<SelectStmt *>(stmt));
  auto                   sub_query_expr = make_unique<SubQueryExpr>(select_stmt, SubQueryExpr::Mode::SCALAR);
  sub_query_expr->set_outer_context(context_.level(), context_.sub_query_runtime());
  bound_expressions.emplace_back(std::move(sub_query_expr));
  return RC::SUCCESS;
}
