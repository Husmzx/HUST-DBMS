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
// Created by Wangyunlai on 2022/12/14.
//

#include <algorithm>
#include <cctype>
#include <map>

#include "common/log/log.h"
#include "sql/expr/expression.h"
#include "session/session.h"
#include "storage/field/field_meta.h"
#include "storage/index/index_meta.h"
#include "storage/table/table_meta.h"
#include "sql/operator/aggregate_vec_physical_operator.h"
#include "sql/operator/calc_logical_operator.h"
#include "sql/operator/calc_physical_operator.h"
#include "sql/operator/delete_logical_operator.h"
#include "sql/operator/delete_physical_operator.h"
#include "sql/operator/update_logical_operator.h"
#include "sql/operator/update_physical_operator.h"
#include "sql/operator/explain_logical_operator.h"
#include "sql/operator/explain_physical_operator.h"
#include "sql/operator/expr_vec_physical_operator.h"
#include "sql/operator/group_by_vec_physical_operator.h"
#include "sql/operator/hash_join_physical_operator.h"
#include "sql/operator/index_scan_physical_operator.h"
#include "sql/operator/insert_logical_operator.h"
#include "sql/operator/insert_physical_operator.h"
#include "sql/operator/join_logical_operator.h"
#include "sql/operator/nested_loop_join_physical_operator.h"
#include "sql/operator/predicate_logical_operator.h"
#include "sql/operator/predicate_physical_operator.h"
#include "sql/operator/project_logical_operator.h"
#include "sql/operator/project_physical_operator.h"
#include "sql/operator/project_vec_physical_operator.h"
#include "sql/operator/table_get_logical_operator.h"
#include "sql/operator/table_scan_physical_operator.h"
#include "sql/operator/group_by_logical_operator.h"
#include "sql/operator/order_by_logical_operator.h"
#include "sql/operator/order_by_physical_operator.h"
#include "sql/operator/group_by_physical_operator.h"
#include "sql/operator/hash_group_by_physical_operator.h"
#include "sql/operator/scalar_group_by_physical_operator.h"
#include "sql/operator/table_scan_vec_physical_operator.h"
#include "sql/optimizer/physical_plan_generator.h"

using namespace std;

// 简单子查询（不引用外层的列）可以先把子查询整体算完，再跑外层。
// 生成物理计划时（这里能拿到 session/trx）把表达式树里的子查询都执行掉，结果缓存在表达式里。
static RC execute_sub_queries(Expression *expr, Session *session)
{
  RC rc = RC::SUCCESS;
  if (expr == nullptr) {
    return rc;
  }

  switch (expr->type()) {
    case ExprType::SUB_QUERY: {
      rc = static_cast<SubQueryExpr *>(expr)->execute(session);
    } break;

    case ExprType::COMPARISON: {
      auto *comparison_expr = static_cast<ComparisonExpr *>(expr);
      rc                    = execute_sub_queries(comparison_expr->left().get(), session);
      if (OB_SUCC(rc)) {
        rc = execute_sub_queries(comparison_expr->right().get(), session);
      }
    } break;

    case ExprType::CONJUNCTION: {
      auto *conjunction_expr = static_cast<ConjunctionExpr *>(expr);
      for (auto &child : conjunction_expr->children()) {
        rc = execute_sub_queries(child.get(), session);
        if (OB_FAIL(rc)) {
          break;
        }
      }
    } break;

    case ExprType::CAST: {
      rc = execute_sub_queries(static_cast<CastExpr *>(expr)->child().get(), session);
    } break;

    case ExprType::ARITHMETIC: {
      // 表达式里也可能有子查询，比如 where (a + (select max(b) from t2)) > 1
      auto *arithmetic_expr = static_cast<ArithmeticExpr *>(expr);
      rc                    = execute_sub_queries(arithmetic_expr->left().get(), session);
      if (OB_SUCC(rc) && arithmetic_expr->right() != nullptr) {
        rc = execute_sub_queries(arithmetic_expr->right().get(), session);
      }
    } break;

    default: break;
  }
  return rc;
}

static RC execute_sub_queries(vector<unique_ptr<Expression>> &expressions, Session *session)
{
  for (auto &expr : expressions) {
    RC rc = execute_sub_queries(expr.get(), session);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to execute the sub query. rc=%s", strrc(rc));
      return rc;
    }
  }
  return RC::SUCCESS;
}

RC PhysicalPlanGenerator::create(LogicalOperator &logical_operator, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  RC rc = RC::SUCCESS;

  switch (logical_operator.type()) {
    case LogicalOperatorType::CALC: {
      return create_plan(static_cast<CalcLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::TABLE_GET: {
      return create_plan(static_cast<TableGetLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::PREDICATE: {
      return create_plan(static_cast<PredicateLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::PROJECTION: {
      return create_plan(static_cast<ProjectLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::INSERT: {
      return create_plan(static_cast<InsertLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::DELETE: {
      return create_plan(static_cast<DeleteLogicalOperator &>(logical_operator), oper, session);
    }

    case LogicalOperatorType::UPDATE: {
      return create_plan(static_cast<UpdateLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::EXPLAIN: {
      return create_plan(static_cast<ExplainLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::JOIN: {
      return create_plan(static_cast<JoinLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::GROUP_BY: {
      return create_plan(static_cast<GroupByLogicalOperator &>(logical_operator), oper, session);
    } break;

    case LogicalOperatorType::ORDER_BY: {
      return create_plan(static_cast<OrderByLogicalOperator &>(logical_operator), oper, session);
    } break;

    default: {
      ASSERT(false, "unknown logical operator type");
      return RC::INVALID_ARGUMENT;
    }
  }
  return rc;
}

RC PhysicalPlanGenerator::create_vec(LogicalOperator &logical_operator, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  RC rc = RC::SUCCESS;

  switch (logical_operator.type()) {
    case LogicalOperatorType::TABLE_GET: {
      return create_vec_plan(static_cast<TableGetLogicalOperator &>(logical_operator), oper, session);
    } break;
    case LogicalOperatorType::PROJECTION: {
      return create_vec_plan(static_cast<ProjectLogicalOperator &>(logical_operator), oper, session);
    } break;
    case LogicalOperatorType::GROUP_BY: {
      return create_vec_plan(static_cast<GroupByLogicalOperator &>(logical_operator), oper, session);
    } break;
    case LogicalOperatorType::EXPLAIN: {
      return create_vec_plan(static_cast<ExplainLogicalOperator &>(logical_operator), oper, session);
    } break;
    default: {
      LOG_WARN("unknown logical operator type: %d", logical_operator.type());
      return RC::INVALID_ARGUMENT;
    }
  }
  return rc;
}

/// 字段名统一小写后比较：SQL 里的列名不区分大小写
static string lower_case(const char *str)
{
  string result(str);
  for (char &c : result) {
    c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  }
  return result;
}

/**
 * @brief 按索引列顺序，把各列的等值条件拼成索引的用户键
 * @details 值先转成字段类型，再按字段长度补齐。字符串按实际长度抄、其余补 0，
 * 这与记录里定长列的存法一致（见 Table::set_value_to_record），所以能和记录里建的键对上。
 */
static RC make_index_key(const TableMeta &table_meta, const IndexMeta &index_meta,
    const map<string, const Value *> &equality_values, string &key)
{
  for (int i = 0; i < index_meta.field_num(); i++) {
    const FieldMeta *field_meta = table_meta.field(index_meta.field(i));
    if (nullptr == field_meta) {
      return RC::SCHEMA_FIELD_MISSING;
    }

    auto iter = equality_values.find(lower_case(index_meta.field(i)));
    if (iter == equality_values.end() || nullptr == iter->second) {
      return RC::INVALID_ARGUMENT;
    }

    const Value &value = *iter->second;
    Value        casted;
    if (value.attr_type() != field_meta->type()) {
      RC rc = Value::cast_to(value, field_meta->type(), casted);
      if (OB_FAIL(rc)) {
        return rc;
      }
    } else {
      casted = value;
    }

    const size_t offset = key.size();
    key.resize(offset + field_meta->len(), '\0');
    const size_t copy_len = std::min(static_cast<size_t>(field_meta->len()), static_cast<size_t>(casted.length()));
    memcpy(key.data() + offset, casted.data(), copy_len);
  }
  return RC::SUCCESS;
}

RC PhysicalPlanGenerator::create_plan(TableGetLogicalOperator &table_get_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<Expression>> &predicates = table_get_oper.predicates();

  RC rc = execute_sub_queries(predicates, session);
  if (OB_FAIL(rc)) {
    return rc;
  }

  // 看看是否有可以用于索引查找的表达式
  Table *table = table_get_oper.table();

  // 收集等值条件：字段名（统一小写）-> 值。只有出现在等值条件里的列才能算索引的前缀。
  // 不等于(<>)不能用等值的索引查找：它只取出等于该值的行，而这些行恰好都被 <> 的谓词过滤掉，结果就是空
  map<string, const Value *> equality_values;
  for (auto &expr : predicates) {
    if (expr->type() != ExprType::COMPARISON) {
      continue;
    }
    auto comparison_expr = static_cast<ComparisonExpr *>(expr.get());
    if (comparison_expr->comp() != EQUAL_TO) {
      continue;
    }

    unique_ptr<Expression> &left_expr  = comparison_expr->left();
    unique_ptr<Expression> &right_expr = comparison_expr->right();
    // 左右比较的一边最少是一个值
    if (left_expr->type() != ExprType::VALUE && right_expr->type() != ExprType::VALUE) {
      continue;
    }

    FieldExpr *field_expr = nullptr;
    ValueExpr *value_expr = nullptr;
    if (left_expr->type() == ExprType::FIELD) {
      ASSERT(right_expr->type() == ExprType::VALUE, "right expr should be a value expr while left is field expr");
      field_expr = static_cast<FieldExpr *>(left_expr.get());
      value_expr = static_cast<ValueExpr *>(right_expr.get());
    } else if (right_expr->type() == ExprType::FIELD) {
      ASSERT(left_expr->type() == ExprType::VALUE, "left expr should be a value expr while right is a field expr");
      field_expr = static_cast<FieldExpr *>(right_expr.get());
      value_expr = static_cast<ValueExpr *>(left_expr.get());
    }

    if (field_expr == nullptr) {
      continue;
    }
    // 和 NULL 比较永远为假；不走索引，让谓词把行全部过滤掉
    if (value_expr->get_value().is_null()) {
      continue;
    }

    const string field_name = lower_case(field_expr->field().field_name());
    if (equality_values.find(field_name) == equality_values.end()) {
      equality_values[field_name] = &value_expr->get_value();
    }
  }

  // 找一个列前缀全部落在等值条件里的索引。多列索引的键是各列拼接的，缺一列就构造不出完整的键，
  // 所以要求索引的所有列都有等值条件；只用后几列（无前缀）一定不用这个索引
  const IndexMeta *index_meta = nullptr;
  int              prefix_len = 0;
  if (!equality_values.empty()) {
    vector<string> fields;
    fields.reserve(equality_values.size());
    for (const auto &entry : equality_values) {
      fields.push_back(entry.first);
    }
    index_meta = table->table_meta().find_index_by_fields(fields, prefix_len);
    if (index_meta != nullptr && prefix_len < index_meta->field_num()) {
      // 前缀不足、构不出完整的键：退回全表扫描，结果与用索引一样
      LOG_TRACE("index %s matches only %d of %d columns, skip it", index_meta->name(), prefix_len, index_meta->field_num());
      index_meta = nullptr;
    }
  }

  Index *index = (index_meta != nullptr) ? table->find_index(index_meta->name()) : nullptr;
  if (nullptr == index) {
    index_meta = nullptr;
  }

  if (index_meta != nullptr) {
    IndexScanPhysicalOperator *index_scan_oper = nullptr;
    if (index_meta->field_num() == 1) {
      // 单列索引：直接把等值条件的值当键，保持原有行为
      const Value &value = *equality_values[lower_case(index_meta->field(0))];
      index_scan_oper    = new IndexScanPhysicalOperator(table,
          index,
          table_get_oper.read_write_mode(),
          &value,
          true /*left_inclusive*/,
          &value,
          true /*right_inclusive*/);
    } else {
      // 多列索引：按索引列顺序把各列的值拼成用户键
      string key;
      RC     rc = make_index_key(table->table_meta(), *index_meta, equality_values, key);
      if (OB_FAIL(rc)) {
        LOG_TRACE("failed to make index key for index %s, rc=%s. use table scan", index_meta->name(), strrc(rc));
        index_meta = nullptr;
      } else {
        index_scan_oper = new IndexScanPhysicalOperator(table,
            index,
            table_get_oper.read_write_mode(),
            key,
            true /*left_inclusive*/,
            key,
            true /*right_inclusive*/);
      }
    }

    if (index_scan_oper != nullptr) {
      index_scan_oper->set_predicates(std::move(predicates));
      oper = unique_ptr<PhysicalOperator>(index_scan_oper);
      LOG_TRACE("use index scan");
      return RC::SUCCESS;
    }
  }

  {
    auto table_scan_oper = new TableScanPhysicalOperator(table, table_get_oper.read_write_mode());
    table_scan_oper->set_predicates(std::move(predicates));
    oper = unique_ptr<PhysicalOperator>(table_scan_oper);
    LOG_TRACE("use table scan");
  }

  return RC::SUCCESS;
}

RC PhysicalPlanGenerator::create_plan(PredicateLogicalOperator &pred_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<LogicalOperator>> &children_opers = pred_oper.children();
  ASSERT(children_opers.size() == 1, "predicate logical operator's sub oper number should be 1");

  LogicalOperator &child_oper = *children_opers.front();

  unique_ptr<PhysicalOperator> child_phy_oper;
  RC                           rc = create(child_oper, child_phy_oper, session);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to create child operator of predicate operator. rc=%s", strrc(rc));
    return rc;
  }

  vector<unique_ptr<Expression>> &expressions = pred_oper.expressions();
  ASSERT(expressions.size() == 1, "predicate logical operator's children should be 1");

  RC rc2 = execute_sub_queries(expressions, session);
  if (OB_FAIL(rc2)) {
    return rc2;
  }

  unique_ptr<Expression> expression = std::move(expressions.front());
  oper = unique_ptr<PhysicalOperator>(new PredicatePhysicalOperator(std::move(expression)));
  oper->add_child(std::move(child_phy_oper));
  return rc;
}

RC PhysicalPlanGenerator::create_plan(ProjectLogicalOperator &project_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<LogicalOperator>> &child_opers = project_oper.children();

  unique_ptr<PhysicalOperator> child_phy_oper;

  RC rc = RC::SUCCESS;
  if (!child_opers.empty()) {
    LogicalOperator *child_oper = child_opers.front().get();

    rc = create(*child_oper, child_phy_oper, session);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to create project logical operator's child physical operator. rc=%s", strrc(rc));
      return rc;
    }
  }

  auto project_operator = make_unique<ProjectPhysicalOperator>(std::move(project_oper.expressions()));
  if (child_phy_oper) {
    project_operator->add_child(std::move(child_phy_oper));
  }

  oper = std::move(project_operator);

  LOG_TRACE("create a project physical operator");
  return rc;
}

RC PhysicalPlanGenerator::create_plan(OrderByLogicalOperator &order_by_oper, unique_ptr<PhysicalOperator> &oper, Session *session)
{
  vector<unique_ptr<LogicalOperator>> &child_opers = order_by_oper.children();
  if (child_opers.size() != 1) {
    LOG_WARN("order by logical operator should have exactly one child");
    return RC::INTERNAL;
  }

  unique_ptr<PhysicalOperator> child_phy_oper;
  RC                           rc = create(*child_opers.front(), child_phy_oper, session);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create order by logical operator's child physical operator. rc=%s", strrc(rc));
    return rc;
  }

  auto order_by_operator = make_unique<OrderByPhysicalOperator>(
      order_by_oper.key_positions(), order_by_oper.ascending(), order_by_oper.visible_cells());
  order_by_operator->add_child(std::move(child_phy_oper));
  oper = std::move(order_by_operator);
  return RC::SUCCESS;
}

RC PhysicalPlanGenerator::create_plan(InsertLogicalOperator &insert_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  Table                  *table           = insert_oper.table();
  vector<vector<Value>>  &rows            = insert_oper.rows();
  InsertPhysicalOperator *insert_phy_oper = new InsertPhysicalOperator(table, std::move(rows));
  oper.reset(insert_phy_oper);
  return RC::SUCCESS;
}

RC PhysicalPlanGenerator::create_plan(DeleteLogicalOperator &delete_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<LogicalOperator>> &child_opers = delete_oper.children();

  unique_ptr<PhysicalOperator> child_physical_oper;

  RC rc = RC::SUCCESS;
  if (!child_opers.empty()) {
    LogicalOperator *child_oper = child_opers.front().get();

    rc = create(*child_oper, child_physical_oper, session);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to create physical operator. rc=%s", strrc(rc));
      return rc;
    }
  }

  oper = unique_ptr<PhysicalOperator>(new DeletePhysicalOperator(delete_oper.table()));

  if (child_physical_oper) {
    oper->add_child(std::move(child_physical_oper));
  }
  return rc;
}

RC PhysicalPlanGenerator::create_plan(UpdateLogicalOperator &update_oper, unique_ptr<PhysicalOperator> &oper, Session *session)
{
  vector<unique_ptr<LogicalOperator>> &child_opers = update_oper.children();

  unique_ptr<PhysicalOperator> child_physical_oper;

  RC rc = RC::SUCCESS;
  if (!child_opers.empty()) {
    LogicalOperator *child_oper = child_opers.front().get();

    rc = create(*child_oper, child_physical_oper, session);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to create physical operator. rc=%s", strrc(rc));
      return rc;
    }
  }

  oper = unique_ptr<PhysicalOperator>(new UpdatePhysicalOperator(update_oper.table(), update_oper.field(), update_oper.value()));

  if (child_physical_oper) {
    oper->add_child(std::move(child_physical_oper));
  }
  return rc;
}

RC PhysicalPlanGenerator::create_plan(ExplainLogicalOperator &explain_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<LogicalOperator>> &child_opers = explain_oper.children();

  RC rc = RC::SUCCESS;

  unique_ptr<PhysicalOperator> explain_physical_oper(new ExplainPhysicalOperator);
  for (unique_ptr<LogicalOperator> &child_oper : child_opers) {
    unique_ptr<PhysicalOperator> child_physical_oper;
    rc = create(*child_oper, child_physical_oper, session);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to create child physical operator. rc=%s", strrc(rc));
      return rc;
    }

    explain_physical_oper->add_child(std::move(child_physical_oper));
  }

  oper = std::move(explain_physical_oper);
  return rc;
}

RC PhysicalPlanGenerator::create_plan(JoinLogicalOperator &join_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  RC rc = RC::SUCCESS;

  vector<unique_ptr<LogicalOperator>> &child_opers = join_oper.children();
  if (child_opers.size() != 2) {
    LOG_WARN("join operator should have 2 children, but have %d", child_opers.size());
    return RC::INTERNAL;
  }
  if (session->hash_join_on() && can_use_hash_join(join_oper)) {
    // your code here
  } else {
    unique_ptr<PhysicalOperator> join_physical_oper(new NestedLoopJoinPhysicalOperator());
    for (auto &child_oper : child_opers) {
      unique_ptr<PhysicalOperator> child_physical_oper;
      rc = create(*child_oper, child_physical_oper, session);
      if (rc != RC::SUCCESS) {
        LOG_WARN("failed to create physical child oper. rc=%s", strrc(rc));
        return rc;
      }

      join_physical_oper->add_child(std::move(child_physical_oper));
    }

    oper = std::move(join_physical_oper);
  }
  return rc;
}

bool PhysicalPlanGenerator::can_use_hash_join(JoinLogicalOperator &join_oper)
{
  // your code here
  return false;
}

RC PhysicalPlanGenerator::create_plan(CalcLogicalOperator &logical_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  RC rc = RC::SUCCESS;

  CalcPhysicalOperator *calc_oper = new CalcPhysicalOperator(std::move(logical_oper.expressions()));
  oper.reset(calc_oper);
  return rc;
}

RC PhysicalPlanGenerator::create_plan(GroupByLogicalOperator &logical_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  RC rc = RC::SUCCESS;

  vector<unique_ptr<Expression>> &group_by_expressions = logical_oper.group_by_expressions();
  unique_ptr<GroupByPhysicalOperator> group_by_oper;
  if (group_by_expressions.empty()) {
    group_by_oper = make_unique<ScalarGroupByPhysicalOperator>(std::move(logical_oper.aggregate_expressions()));
  } else {
    group_by_oper = make_unique<HashGroupByPhysicalOperator>(std::move(logical_oper.group_by_expressions()),
        std::move(logical_oper.aggregate_expressions()));
  }

  ASSERT(logical_oper.children().size() == 1, "group by operator should have 1 child");

  LogicalOperator             &child_oper = *logical_oper.children().front();
  unique_ptr<PhysicalOperator> child_physical_oper;
  rc = create(child_oper, child_physical_oper, session);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create child physical operator of group by operator. rc=%s", strrc(rc));
    return rc;
  }

  group_by_oper->add_child(std::move(child_physical_oper));

  oper = std::move(group_by_oper);
  return rc;
}

RC PhysicalPlanGenerator::create_vec_plan(TableGetLogicalOperator &table_get_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<Expression>> &predicates = table_get_oper.predicates();
  Table *table = table_get_oper.table();
  TableScanVecPhysicalOperator *table_scan_oper = new TableScanVecPhysicalOperator(table, table_get_oper.read_write_mode());
  table_scan_oper->set_predicates(std::move(predicates));
  oper = unique_ptr<PhysicalOperator>(table_scan_oper);
  LOG_TRACE("use vectorized table scan");

  return RC::SUCCESS;
}

RC PhysicalPlanGenerator::create_vec_plan(GroupByLogicalOperator &logical_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  RC rc = RC::SUCCESS;
  unique_ptr<PhysicalOperator> physical_oper = nullptr;
  if (logical_oper.group_by_expressions().empty()) {
    physical_oper = make_unique<AggregateVecPhysicalOperator>(std::move(logical_oper.aggregate_expressions()));
  } else {
    physical_oper = make_unique<GroupByVecPhysicalOperator>(
      std::move(logical_oper.group_by_expressions()), std::move(logical_oper.aggregate_expressions()));

  }

  ASSERT(logical_oper.children().size() == 1, "group by operator should have 1 child");

  LogicalOperator             &child_oper = *logical_oper.children().front();
  unique_ptr<PhysicalOperator> child_physical_oper;
  rc = create_vec(child_oper, child_physical_oper, session);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create child physical operator of group by(vec) operator. rc=%s", strrc(rc));
    return rc;
  }

  physical_oper->add_child(std::move(child_physical_oper));

  oper = std::move(physical_oper);
  return rc;

  return RC::SUCCESS;
}

RC PhysicalPlanGenerator::create_vec_plan(ProjectLogicalOperator &project_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<LogicalOperator>> &child_opers = project_oper.children();

  unique_ptr<PhysicalOperator> child_phy_oper;

  RC rc = RC::SUCCESS;
  if (!child_opers.empty()) {
    LogicalOperator *child_oper = child_opers.front().get();
    rc                          = create_vec(*child_oper, child_phy_oper, session);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to create project logical operator's child physical operator. rc=%s", strrc(rc));
      return rc;
    }
  }

  auto project_operator = make_unique<ProjectVecPhysicalOperator>(std::move(project_oper.expressions()));

  if (child_phy_oper != nullptr) {
    vector<Expression *> expressions;
    for (auto &expr : project_operator->expressions()) {
      expressions.push_back(expr.get());
    }
    auto expr_operator = make_unique<ExprVecPhysicalOperator>(std::move(expressions));
    expr_operator->add_child(std::move(child_phy_oper));
    project_operator->add_child(std::move(expr_operator));
  }

  oper = std::move(project_operator);

  LOG_TRACE("create a project physical operator");
  return rc;
}


RC PhysicalPlanGenerator::create_vec_plan(ExplainLogicalOperator &explain_oper, unique_ptr<PhysicalOperator> &oper, Session* session)
{
  vector<unique_ptr<LogicalOperator>> &child_opers = explain_oper.children();

  RC rc = RC::SUCCESS;
  // reuse `ExplainPhysicalOperator` in explain vectorized physical plan
  unique_ptr<PhysicalOperator> explain_physical_oper(new ExplainPhysicalOperator);
  for (unique_ptr<LogicalOperator> &child_oper : child_opers) {
    unique_ptr<PhysicalOperator> child_physical_oper;
    rc = create_vec(*child_oper, child_physical_oper, session);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to create child physical operator. rc=%s", strrc(rc));
      return rc;
    }

    explain_physical_oper->add_child(std::move(child_physical_oper));
  }

  oper = std::move(explain_physical_oper);
  return rc;
}
