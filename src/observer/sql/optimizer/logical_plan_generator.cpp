/* Copyright (c) 2023 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Wangyunlai on 2023/08/16.
//

#include "sql/optimizer/logical_plan_generator.h"

#include "common/log/log.h"

#include "sql/operator/calc_logical_operator.h"
#include "sql/operator/delete_logical_operator.h"
#include "sql/operator/update_logical_operator.h"
#include "sql/operator/explain_logical_operator.h"
#include "sql/operator/insert_logical_operator.h"
#include "sql/operator/join_logical_operator.h"
#include "sql/operator/order_by_logical_operator.h"
#include "sql/operator/logical_operator.h"
#include "sql/operator/predicate_logical_operator.h"
#include "sql/operator/project_logical_operator.h"
#include "sql/operator/table_get_logical_operator.h"
#include "sql/operator/group_by_logical_operator.h"

#include "sql/stmt/calc_stmt.h"
#include "sql/stmt/delete_stmt.h"
#include "sql/stmt/update_stmt.h"
#include "sql/stmt/explain_stmt.h"
#include "sql/stmt/filter_stmt.h"
#include "sql/stmt/insert_stmt.h"
#include "sql/stmt/select_stmt.h"
#include "sql/stmt/stmt.h"

#include "sql/expr/expression_iterator.h"

#include <algorithm>

using namespace std;
using namespace common;

RC LogicalPlanGenerator::create(Stmt *stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  RC rc = RC::SUCCESS;
  switch (stmt->type()) {
    case StmtType::CALC: {
      CalcStmt *calc_stmt = static_cast<CalcStmt *>(stmt);

      rc = create_plan(calc_stmt, logical_operator);
    } break;

    case StmtType::SELECT: {
      SelectStmt *select_stmt = static_cast<SelectStmt *>(stmt);

      rc = create_plan(select_stmt, logical_operator);
    } break;

    case StmtType::INSERT: {
      InsertStmt *insert_stmt = static_cast<InsertStmt *>(stmt);

      rc = create_plan(insert_stmt, logical_operator);
    } break;

    case StmtType::DELETE: {
      DeleteStmt *delete_stmt = static_cast<DeleteStmt *>(stmt);

      rc = create_plan(delete_stmt, logical_operator);
    } break;

    case StmtType::UPDATE: {
      UpdateStmt *update_stmt = static_cast<UpdateStmt *>(stmt);

      rc = create_plan(update_stmt, logical_operator);
    } break;

    case StmtType::EXPLAIN: {
      ExplainStmt *explain_stmt = static_cast<ExplainStmt *>(stmt);

      rc = create_plan(explain_stmt, logical_operator);
    } break;
    default: {
      rc = RC::UNIMPLEMENTED;
    }
  }
  return rc;
}

RC LogicalPlanGenerator::create_plan(CalcStmt *calc_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  logical_operator.reset(new CalcLogicalOperator(std::move(calc_stmt->expressions())));
  return RC::SUCCESS;
}

RC LogicalPlanGenerator::create_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  unique_ptr<LogicalOperator> table_oper;

  RC rc = create_scan_and_filter_plan(select_stmt, table_oper);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create scan and filter plan. rc=%s", strrc(rc));
    return rc;
  }

  unique_ptr<LogicalOperator> *last_oper = &table_oper;

  unique_ptr<LogicalOperator> group_by_oper;
  rc = create_group_by_plan(select_stmt, group_by_oper);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create group by logical plan. rc=%s", strrc(rc));
    return rc;
  }

  if (group_by_oper) {
    if (*last_oper) {
      group_by_oper->add_child(std::move(*last_oper));
    }

    last_oper = &group_by_oper;
  }

  // order by：投影的输出 = select 列表 + select 里没有的排序键（作为隐藏列放在后面），排序之后只输出 select 列表
  vector<unique_ptr<Expression>> project_expressions = std::move(select_stmt->query_expressions());
  const int                      visible_cells       = static_cast<int>(project_expressions.size());
  vector<int>                    sort_positions;
  for (const unique_ptr<Expression> &key : select_stmt->order_by()) {
    int position = -1;
    for (int i = 0; i < visible_cells; i++) {
      if (project_expressions[i]->type() == ExprType::FIELD && project_expressions[i]->equal(*key)) {
        position = i;
        break;
      }
    }
    if (position < 0) {
      project_expressions.emplace_back(key->copy());
      position = static_cast<int>(project_expressions.size()) - 1;
    }
    sort_positions.push_back(position);
  }

  unique_ptr<LogicalOperator> project_oper = make_unique<ProjectLogicalOperator>(std::move(project_expressions));
  if (*last_oper) {
    project_oper->add_child(std::move(*last_oper));
  }

  last_oper = &project_oper;

  unique_ptr<LogicalOperator> order_by_oper;
  if (!sort_positions.empty()) {
    order_by_oper = make_unique<OrderByLogicalOperator>(sort_positions, select_stmt->order_ascending(), visible_cells);
    order_by_oper->add_child(std::move(*last_oper));
    last_oper = &order_by_oper;
  }

  logical_operator = std::move(*last_oper);
  return RC::SUCCESS;
}

/**
 * @brief 收集一个（已绑定的）表达式引用的表
 * @details 条件两边的操作数是表达式：列、常量、算术表达式、括号子查询。只有 FieldExpr 知道自己属于
 * 哪张表。子查询只算外层的左操作数，子查询自己查的表不算 —— 否则谓词会被下推到错的位置去。
 */
static void collect_expression_tables(Expression *expr, vector<const Table *> &out)
{
  if (expr == nullptr) {
    return;
  }
  if (expr->type() == ExprType::FIELD) {
    const Table *table = static_cast<FieldExpr *>(expr)->field().table();
    if (table != nullptr && std::find(out.begin(), out.end(), table) == out.end()) {
      out.push_back(table);
    }
    return;
  }
  ExpressionIterator::iterate_child_expr(*expr, [&out](unique_ptr<Expression> &child) -> RC {
    collect_expression_tables(child.get(), out);
    return RC::SUCCESS;
  });
}


RC LogicalPlanGenerator::create_plan(FilterStmt *filter_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  RC                             rc = RC::SUCCESS;
  vector<unique_ptr<Expression>> cmp_exprs;
  if (filter_stmt != nullptr) {
    rc = create_filter_expressions(filter_stmt->filter_units(), cmp_exprs);
    if (OB_FAIL(rc)) {
      return rc;
    }
  }

  unique_ptr<PredicateLogicalOperator> predicate_oper;
  if (!cmp_exprs.empty()) {
    unique_ptr<ConjunctionExpr> conjunction_expr(new ConjunctionExpr(ConjunctionExpr::Type::AND, cmp_exprs));
    predicate_oper = unique_ptr<PredicateLogicalOperator>(new PredicateLogicalOperator(std::move(conjunction_expr)));
  }

  logical_operator = std::move(predicate_oper);
  return rc;
}

RC LogicalPlanGenerator::create_filter_expressions(
    const vector<FilterUnit *> &filter_units, vector<unique_ptr<Expression>> &expressions)
{
  RC rc = RC::SUCCESS;
  for (FilterUnit *filter_unit : filter_units) {
    unique_ptr<Expression> expression;
    rc = create_filter_unit_expression(filter_unit, expression);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to create filter expression. rc=%s", strrc(rc));
      return rc;
    }
    expressions.emplace_back(std::move(expression));
  }
  return rc;
}

RC LogicalPlanGenerator::create_filter_unit_expression(FilterUnit *filter_unit, unique_ptr<Expression> &expression)
{
  RC rc = RC::SUCCESS;

  // in / not in：子查询表达式本身就是整个谓词。
  // 用 copy 不用 move：相关子查询每扫一行外层就要重新规划一次内层，FilterUnit 得能反复取用。
  if (filter_unit->sub_query_expr() != nullptr) {
    Expression *sub_query_expr = filter_unit->sub_query_expr().get();
    if (sub_query_expr->type() == ExprType::SUB_QUERY &&
        static_cast<SubQueryExpr *>(sub_query_expr)->mode() != SubQueryExpr::Mode::SCALAR) {
      expression = filter_unit->sub_query_expr()->copy();
      return rc;
    }
  }

  const FilterObj &filter_obj_left  = filter_unit->left();
  const FilterObj &filter_obj_right = filter_unit->right();

  // 表达式操作数（1 = 5/4、col1-2 > 0、a > (select ...)）在 FilterStmt 里就绑好了，直接取；
  // 其余条件还是"一边列一边常量"的老形状，现场拼出来。
  // 取用一律 copy：相关子查询每扫一行外层就要重新规划一次内层，FilterUnit 得能反复取用。
  unique_ptr<Expression> left;
  if (filter_unit->left_expr() != nullptr) {
    left = filter_unit->left_expr()->copy();
  } else {
    left.reset(filter_obj_left.is_attr ? static_cast<Expression *>(new FieldExpr(filter_obj_left.field))
                                       : static_cast<Expression *>(new ValueExpr(filter_obj_left.value)));
  }

  // 与子查询比较：子查询就是右边的操作数，类型转换逻辑照旧（子查询的值类型由它那一列决定）
  unique_ptr<Expression> right;
  if (filter_unit->right_expr() != nullptr) {
    right = filter_unit->right_expr()->copy();
  } else if (filter_unit->sub_query_expr() != nullptr) {
    right = filter_unit->sub_query_expr()->copy();
  } else if (filter_obj_right.is_attr) {
    right.reset(new FieldExpr(filter_obj_right.field));
  } else {
    right.reset(new ValueExpr(filter_obj_right.value));
  }

  // NULL 没有类型，不做隐式转换；is [not] null 只看左边的值是不是 NULL，两边类型不用一致
  auto is_null_literal = [](const unique_ptr<Expression> &expr) {
    return expr->type() == ExprType::VALUE && static_cast<ValueExpr *>(expr.get())->get_value().is_null();
  };
  const bool skip_cast = filter_unit->comp() == IS_NULL || filter_unit->comp() == IS_NOT_NULL ||
                         is_null_literal(left) || is_null_literal(right);

  if (!skip_cast && left->value_type() != right->value_type()) {
    auto left_to_right_cost = implicit_cast_cost(left->value_type(), right->value_type());
    auto right_to_left_cost = implicit_cast_cost(right->value_type(), left->value_type());
    if (left_to_right_cost <= right_to_left_cost && left_to_right_cost != INT32_MAX) {
      ExprType left_type = left->type();
      auto cast_expr = make_unique<CastExpr>(std::move(left), right->value_type());
      if (left_type == ExprType::VALUE) {
        Value left_val;
        if (OB_FAIL(rc = cast_expr->try_get_value(left_val)))
        {
          LOG_WARN("failed to get value from left child", strrc(rc));
          return rc;
        }
        left = make_unique<ValueExpr>(left_val);
      } else {
        left = std::move(cast_expr);
      }
    } else if (right_to_left_cost < left_to_right_cost && right_to_left_cost != INT32_MAX) {
      ExprType right_type = right->type();
      auto cast_expr = make_unique<CastExpr>(std::move(right), left->value_type());
      if (right_type == ExprType::VALUE) {
        Value right_val;
        if (OB_FAIL(rc = cast_expr->try_get_value(right_val)))
        {
          LOG_WARN("failed to get value from right child", strrc(rc));
          return rc;
        }
        right = make_unique<ValueExpr>(right_val);
      } else {
        right = std::move(cast_expr);
      }

    } else {
      LOG_WARN("unsupported cast from %s to %s", attr_type_to_string(left->value_type()), attr_type_to_string(right->value_type()));
      return RC::UNSUPPORTED;
    }
  }

  expression.reset(new ComparisonExpr(filter_unit->comp(), std::move(left), std::move(right)));
  return rc;
}

RC LogicalPlanGenerator::create_scan_and_filter_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  const vector<Table *> &tables      = select_stmt->tables();
  FilterStmt            *filter_stmt = select_stmt->filter_stmt();

  // 单表（或没有表）沿用原来的计划：所有条件放在扫描之上的一个谓词里，
  // 现有的 PredicatePushdownRewriter 会把单表条件下推到扫描算子。
  if (tables.size() <= 1) {
    unique_ptr<LogicalOperator> predicate_oper;
    RC rc = create_plan(filter_stmt, predicate_oper);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to create predicate logical plan. rc=%s", strrc(rc));
      return rc;
    }

    unique_ptr<LogicalOperator> table_oper;
    if (!tables.empty()) {
      table_oper = unique_ptr<LogicalOperator>(new TableGetLogicalOperator(tables[0], ReadWriteMode::READ_ONLY));
    }

    if (predicate_oper) {
      if (table_oper) {
        predicate_oper->add_child(std::move(table_oper));
      }
      table_oper = std::move(predicate_oper);
    }

    logical_operator = std::move(table_oper);
    return RC::SUCCESS;
  }

  // 多表：按条件引用的表集合拆分，下推到扫描和对应的连接步骤。
  // 否则会先做完整笛卡尔积再过滤，官方 6 表用例（每表 100 行）会爆掉。
  static const vector<FilterUnit *> empty_units;
  const vector<FilterUnit *>       &filter_units = (filter_stmt != nullptr) ? filter_stmt->filter_units() : empty_units;

  const size_t                 table_count = tables.size();
  vector<vector<FilterUnit *>> table_units(table_count);  ///< 只引用一张表的条件，下推到该表的扫描

  struct PendingJoinUnit
  {
    FilterUnit           *unit   = nullptr;
    vector<const Table *> tables;  ///< 条件引用的表集合
  };
  vector<FilterUnit *>    const_units;    ///< 不引用任何表（常量条件，如 1=1 / 1=0），放在最上层的谓词
  vector<PendingJoinUnit> pending_units;  ///< 引用多张表，挂在"所有引用表都齐了"的第一个连接步骤上

  auto collect_tables = [](const FilterObj &obj, vector<const Table *> &out) {
    if (obj.is_attr && obj.field.table() != nullptr) {
      const Table *table = obj.field.table();
      if (std::find(out.begin(), out.end(), table) == out.end()) {
        out.push_back(table);
      }
    }
  };

  for (FilterUnit *unit : filter_units) {
    vector<const Table *> refs;
    // 表达式操作数（1 = 5/4、t1.id = t2.id、col1-2 > 0）走表达式树；其余还是 FilterObj
    if (unit->left_expr() != nullptr || unit->right_expr() != nullptr) {
      collect_expression_tables(unit->left_expr().get(), refs);
      collect_expression_tables(unit->right_expr().get(), refs);
    } else {
      collect_tables(unit->left(), refs);
      collect_tables(unit->right(), refs);
    }

    if (refs.empty()) {
      const_units.push_back(unit);
      continue;
    }

    if (refs.size() == 1) {
      auto iter = std::find(tables.begin(), tables.end(), refs[0]);
      if (iter != tables.end()) {
        table_units[iter - tables.begin()].push_back(unit);
        continue;
      }
    }

    PendingJoinUnit pending;
    pending.unit   = unit;
    pending.tables = std::move(refs);
    pending_units.push_back(std::move(pending));
  }

  // 每张表一个扫描算子，单表条件下推成扫描的谓词
  vector<unique_ptr<LogicalOperator>> table_opers(table_count);
  for (size_t i = 0; i < table_count; i++) {
    auto table_get = make_unique<TableGetLogicalOperator>(tables[i], ReadWriteMode::READ_ONLY);
    if (!table_units[i].empty()) {
      vector<unique_ptr<Expression>> predicates;
      RC                             rc = create_filter_expressions(table_units[i], predicates);
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to create table scan predicates. rc=%s", strrc(rc));
        return rc;
      }
      table_get->set_predicates(std::move(predicates));
    }
    table_opers[i] = std::move(table_get);
  }

  // 左深连接链：((t0 ⋈ t1) ⋈ t2) ...，每个连接步骤结束时，把"引用表已经齐全"的条件挂在这个连接之上
  unique_ptr<LogicalOperator> current = std::move(table_opers[0]);
  vector<bool>                placed(pending_units.size(), false);

  for (size_t i = 1; i < table_count; i++) {
    auto join_oper = make_unique<JoinLogicalOperator>();
    join_oper->add_child(std::move(current));
    join_oper->add_child(std::move(table_opers[i]));
    current = std::move(join_oper);

    // 当前连接步骤里的表集合是 tables[0..i]
    vector<FilterUnit *> step_units;
    for (size_t j = 0; j < pending_units.size(); j++) {
      if (placed[j]) {
        continue;
      }
      bool all_present = true;
      for (const Table *ref : pending_units[j].tables) {
        if (std::find(tables.begin(), tables.begin() + i + 1, ref) == tables.begin() + i + 1) {
          all_present = false;
          break;
        }
      }
      if (all_present) {
        step_units.push_back(pending_units[j].unit);
        placed[j] = true;
      }
    }

    if (!step_units.empty()) {
      vector<unique_ptr<Expression>> cmp_exprs;
      RC                             rc = create_filter_expressions(step_units, cmp_exprs);
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to create join predicates. rc=%s", strrc(rc));
        return rc;
      }
      unique_ptr<ConjunctionExpr> conjunction_expr(new ConjunctionExpr(ConjunctionExpr::Type::AND, cmp_exprs));
      auto predicate_oper = make_unique<PredicateLogicalOperator>(std::move(conjunction_expr));
      predicate_oper->add_child(std::move(current));
      current = std::move(predicate_oper);
    }
  }

  // 常量条件（不引用任何表）以及任何没能挂到连接上的兜底条件，放在最上层的一个谓词里
  vector<FilterUnit *> top_units = const_units;
  for (size_t j = 0; j < pending_units.size(); j++) {
    if (!placed[j]) {
      top_units.push_back(pending_units[j].unit);
    }
  }

  if (!top_units.empty()) {
    vector<unique_ptr<Expression>> cmp_exprs;
    RC                             rc = create_filter_expressions(top_units, cmp_exprs);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to create top predicates. rc=%s", strrc(rc));
      return rc;
    }
    unique_ptr<ConjunctionExpr> conjunction_expr(new ConjunctionExpr(ConjunctionExpr::Type::AND, cmp_exprs));
    auto predicate_oper = make_unique<PredicateLogicalOperator>(std::move(conjunction_expr));
    predicate_oper->add_child(std::move(current));
    current = std::move(predicate_oper);
  }

  logical_operator = std::move(current);
  return RC::SUCCESS;
}

int LogicalPlanGenerator::implicit_cast_cost(AttrType from, AttrType to)
{
  if (from == to) {
    return 0;
  }
  return DataType::type_instance(from)->cast_cost(to);
}

RC LogicalPlanGenerator::create_plan(InsertStmt *insert_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  Table *table = insert_stmt->table();

  InsertLogicalOperator *insert_operator = new InsertLogicalOperator(table, insert_stmt->rows());
  logical_operator.reset(insert_operator);
  return RC::SUCCESS;
}

RC LogicalPlanGenerator::create_plan(DeleteStmt *delete_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  Table                      *table       = delete_stmt->table();
  FilterStmt                 *filter_stmt = delete_stmt->filter_stmt();
  unique_ptr<LogicalOperator> table_get_oper(new TableGetLogicalOperator(table, ReadWriteMode::READ_WRITE));

  unique_ptr<LogicalOperator> predicate_oper;

  RC rc = create_plan(filter_stmt, predicate_oper);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  unique_ptr<LogicalOperator> delete_oper(new DeleteLogicalOperator(table));

  if (predicate_oper) {
    predicate_oper->add_child(std::move(table_get_oper));
    delete_oper->add_child(std::move(predicate_oper));
  } else {
    delete_oper->add_child(std::move(table_get_oper));
  }

  logical_operator = std::move(delete_oper);
  return rc;
}

RC LogicalPlanGenerator::create_plan(UpdateStmt *update_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  Table                      *table       = update_stmt->table();
  FilterStmt                 *filter_stmt = update_stmt->filter_stmt();
  unique_ptr<LogicalOperator> table_get_oper(new TableGetLogicalOperator(table, ReadWriteMode::READ_WRITE));

  unique_ptr<LogicalOperator> predicate_oper;

  RC rc = create_plan(filter_stmt, predicate_oper);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  unique_ptr<LogicalOperator> update_oper(new UpdateLogicalOperator(table, update_stmt->field(), update_stmt->value()));

  if (predicate_oper) {
    predicate_oper->add_child(std::move(table_get_oper));
    update_oper->add_child(std::move(predicate_oper));
  } else {
    update_oper->add_child(std::move(table_get_oper));
  }

  logical_operator = std::move(update_oper);
  return rc;
}

RC LogicalPlanGenerator::create_plan(ExplainStmt *explain_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  unique_ptr<LogicalOperator> child_oper;

  Stmt *child_stmt = explain_stmt->child();

  RC rc = create(child_stmt, child_oper);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to create explain's child operator. rc=%s", strrc(rc));
    return rc;
  }

  logical_operator = unique_ptr<LogicalOperator>(new ExplainLogicalOperator);
  logical_operator->add_child(std::move(child_oper));
  return rc;
}

RC LogicalPlanGenerator::create_group_by_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  vector<unique_ptr<Expression>> &group_by_expressions = select_stmt->group_by();
  vector<Expression *> aggregate_expressions;
  vector<unique_ptr<Expression>> &query_expressions = select_stmt->query_expressions();
  function<RC(unique_ptr<Expression>&)> collector = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    if (expr->type() == ExprType::AGGREGATION) {
      expr->set_pos(aggregate_expressions.size() + group_by_expressions.size());
      aggregate_expressions.push_back(expr.get());
    }
    rc = ExpressionIterator::iterate_child_expr(*expr, collector);
    return rc;
  };

  function<RC(unique_ptr<Expression>&)> bind_group_by_expr = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    for (size_t i = 0; i < group_by_expressions.size(); i++) {
      auto &group_by = group_by_expressions[i];
      if (expr->type() == ExprType::AGGREGATION) {
        break;
      } else if (expr->equal(*group_by)) {
        expr->set_pos(i);
        continue;
      } else {
        rc = ExpressionIterator::iterate_child_expr(*expr, bind_group_by_expr);
      }
    }
    return rc;
  };

 bool found_unbound_column = false;
  function<RC(unique_ptr<Expression>&)> find_unbound_column = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    if (expr->type() == ExprType::AGGREGATION) {
      // do nothing
    } else if (expr->pos() != -1) {
      // do nothing
    } else if (expr->type() == ExprType::FIELD) {
      found_unbound_column = true;
    }else {
      rc = ExpressionIterator::iterate_child_expr(*expr, find_unbound_column);
    }
    return rc;
  };
  

  for (unique_ptr<Expression> &expression : query_expressions) {
    bind_group_by_expr(expression);
  }

  for (unique_ptr<Expression> &expression : query_expressions) {
    find_unbound_column(expression);
  }

  // collect all aggregate expressions
  for (unique_ptr<Expression> &expression : query_expressions) {
    collector(expression);
  }

  if (group_by_expressions.empty() && aggregate_expressions.empty()) {
    // 既没有group by也没有聚合函数，不需要group by
    return RC::SUCCESS;
  }

  if (found_unbound_column) {
    LOG_WARN("column must appear in the GROUP BY clause or must be part of an aggregate function");
    return RC::INVALID_ARGUMENT;
  }

  // 如果只需要聚合，但是没有group by 语句，需要生成一个空的group by 语句

  auto group_by_oper = make_unique<GroupByLogicalOperator>(std::move(group_by_expressions),
                                                           std::move(aggregate_expressions));
  logical_operator = std::move(group_by_oper);
  return RC::SUCCESS;
}
