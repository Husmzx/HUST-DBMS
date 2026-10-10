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
// Created by Wangyunlai on 2022/5/22.
//

#include "sql/stmt/filter_stmt.h"
#include "sql/parser/expression_binder.h"
#include "sql/stmt/select_stmt.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "common/sys/rc.h"
#include "storage/db/db.h"
#include "storage/table/table.h"

FilterStmt::~FilterStmt()
{
  for (FilterUnit *unit : filter_units_) {
    delete unit;
  }
  filter_units_.clear();
}

RC FilterStmt::create(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const ConditionSqlNode *conditions, int condition_num, FilterStmt *&stmt, BinderContext *enclosing)
{
  RC rc = RC::SUCCESS;
  stmt  = nullptr;

  // 本层查询的绑定上下文：条件里的表达式与子查询都拿它做绑定（要用 db、表和层号）
  BinderContext binder_context;
  binder_context.set_db(db);
  if (default_table != nullptr) {
    binder_context.add_table(default_table);
  }
  if (tables != nullptr) {
    for (auto &entry : *tables) {
      // delete/update 把同一张表既当 default_table 又放进表 map，别加两遍：加两遍不带表名的列会被当成歧义
      if (entry.second != default_table) {
        binder_context.add_table(entry.second);
      }
    }
  }
  if (enclosing != nullptr) {
    // 与调用方（select 列表的绑定）同属一层：层号、外层链、子查询运行上下文都照抄
    binder_context.set_level(enclosing->level());
    binder_context.set_outer(enclosing->outer());
    binder_context.set_sub_query_runtime(enclosing->sub_query_runtime());
  } else {
    // 顶层（update / delete 直接建 FilterStmt）：自己起一条语句的外层元组栈
    binder_context.set_level(0);
    binder_context.set_sub_query_runtime(make_shared<SubQueryRuntime>());
  }

  FilterStmt *tmp_stmt = new FilterStmt();
  for (int i = 0; i < condition_num; i++) {
    FilterUnit *filter_unit = nullptr;

    rc = create_filter_unit(db, default_table, tables, conditions[i], filter_unit, binder_context);
    if (rc != RC::SUCCESS) {
      delete tmp_stmt;
      LOG_WARN("failed to create filter unit. condition index=%d", i);
      return rc;
    }
    tmp_stmt->filter_units_.push_back(filter_unit);
  }

  stmt = tmp_stmt;
  return rc;
}

RC get_table_and_field(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const RelAttrSqlNode &attr, Table *&table, const FieldMeta *&field)
{
  if (common::is_blank(attr.relation_name.c_str())) {
    table = default_table;
    if (nullptr == table && nullptr != tables) {
      // 多表查询里不带表名的列：只有一张表有这一列才算数；几张表都有是歧义（MySQL: Column 'id' is ambiguous）。
      // select 列表里同样的规则在 ExpressionBinder::bind_unbound_field_expression。
      for (const auto &entry : *tables) {
        if (nullptr == entry.second->table_meta().field(attr.attribute_name.c_str())) {
          continue;
        }
        if (nullptr != table) {
          LOG_WARN("column is ambiguous: %s", attr.attribute_name.c_str());
          return RC::INVALID_ARGUMENT;
        }
        table = entry.second;
      }
    }
  } else if (nullptr != tables) {
    auto iter = tables->find(attr.relation_name);
    if (iter != tables->end()) {
      table = iter->second;
    }
  } else {
    table = db->find_table(attr.relation_name.c_str());
  }
  if (nullptr == table) {
    LOG_WARN("No such table: attr.relation_name: %s", attr.relation_name.c_str());
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }

  field = table->table_meta().field(attr.attribute_name.c_str());
  if (nullptr == field) {
    LOG_WARN("no such field in table: table %s, field %s", table->name(), attr.attribute_name.c_str());
    table = nullptr;
    return RC::SCHEMA_FIELD_NOT_EXIST;
  }

  return RC::SUCCESS;
}

/**
 * @brief 把条件里的子查询解析成 SelectStmt，再包成 SubQueryExpr
 * @details in / not in 的左操作数也在这里绑定。比较时子查询固定当右边的操作数：
 * 文法里 `(select ...) < a` 已经翻转成 `a > (select ...)`。
 */
static RC create_sub_query_expression(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const ConditionSqlNode &condition, BinderContext &binder_context, unique_ptr<Expression> &expression)
{
  RC rc = RC::SUCCESS;

  Stmt *stmt = nullptr;
  // 把本层的绑定上下文传下去：子查询里引用父查询的列时才能认出来（相关子查询）
  rc         = SelectStmt::create(db, *condition.sub_query, stmt, &binder_context);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create the sub query statement. rc=%s", strrc(rc));
    return rc;
  }
  shared_ptr<SelectStmt> select_stmt(static_cast<SelectStmt *>(stmt));

  // MySQL: Operand should contain 1 column(s)
  if (select_stmt->query_expressions().size() != 1) {
    LOG_WARN("the sub query should return exactly one column, but returns %d",
        static_cast<int>(select_stmt->query_expressions().size()));
    return RC::INVALID_ARGUMENT;
  }

  if (condition.is_in) {
    Table           *table = nullptr;
    const FieldMeta *field = nullptr;
    rc                     = get_table_and_field(db, default_table, tables, condition.left_attr, table, field);
    if (OB_FAIL(rc)) {
      LOG_WARN("cannot find the left attr of the sub query condition");
      return rc;
    }
    unique_ptr<Expression> left(new FieldExpr(table, field));
    auto                   sub_query_expr = make_unique<SubQueryExpr>(
        select_stmt, condition.comp == NOT_EQUAL ? SubQueryExpr::Mode::NOT_IN : SubQueryExpr::Mode::IN, std::move(left));
    sub_query_expr->set_outer_context(binder_context.level(), binder_context.sub_query_runtime());
    expression = std::move(sub_query_expr);
    return rc;
  }

  auto sub_query_expr = make_unique<SubQueryExpr>(select_stmt, SubQueryExpr::Mode::SCALAR);
  sub_query_expr->set_outer_context(binder_context.level(), binder_context.sub_query_runtime());
  expression = std::move(sub_query_expr);
  return rc;
}

/**
 * @brief 条件两边都是表达式时，把解析期的语法树绑定成可执行的表达式
 * @details 列绑成 FieldExpr（不带表名的列在唯一表里找，多张表都有就是歧义），算术表达式递归绑定，
 * 括号子查询绑成 SubQueryExpr。规则与 select 列表的绑定一致（ExpressionBinder）。
 */
static RC bind_operand_expressions(
    const ConditionSqlNode &condition, FilterUnit *filter_unit, BinderContext &binder_context)
{
  ExpressionBinder binder(binder_context);
  for (int side = 0; side < 2; side++) {
    const shared_ptr<Expression> &operand = (side == 0) ? condition.left_operand : condition.right_operand;
    if (operand == nullptr) {
      continue;
    }

    unique_ptr<Expression>         expr(operand->copy());
    vector<unique_ptr<Expression>> bound_expressions;
    RC                             rc = binder.bind_expression(expr, bound_expressions);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to bind the operand of the condition. rc=%s", strrc(rc));
      return rc;
    }
    if (bound_expressions.size() != 1) {
      LOG_WARN("invalid number of the bound operand expressions: %d", static_cast<int>(bound_expressions.size()));
      return RC::INVALID_ARGUMENT;
    }

    if (side == 0) {
      filter_unit->set_left_expr(std::move(bound_expressions[0]));
    } else {
      filter_unit->set_right_expr(std::move(bound_expressions[0]));
    }
  }
  return RC::SUCCESS;
}

RC FilterStmt::create_filter_unit(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const ConditionSqlNode &condition, FilterUnit *&filter_unit, BinderContext &binder_context)
{
  RC rc = RC::SUCCESS;

  CompOp comp = condition.comp;
  if (comp < EQUAL_TO || comp >= NO_OP) {
    LOG_WARN("invalid compare operator : %d", comp);
    return RC::INVALID_ARGUMENT;
  }

  filter_unit = new FilterUnit;

  // 比较的两个操作数都是表达式（文法里的 expression comp_op expression）：1 = 5/4、col1-2 > 0、
  // a > (select ...) 都走这里。绑定要用 db 与表上下文，所以放在这一层。
  if (condition.left_operand != nullptr || condition.right_operand != nullptr) {
    rc = bind_operand_expressions(condition, filter_unit, binder_context);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to bind the operands of the condition. rc=%s", strrc(rc));
      delete filter_unit;
      filter_unit = nullptr;
      return rc;
    }
    filter_unit->set_comp(comp);
    return RC::SUCCESS;
  }

  // 带子查询的条件：子查询在这里（有 db）解析并包成表达式；其它绑定照旧
  if (condition.sub_query != nullptr) {
    unique_ptr<Expression> sub_query_expr;
    rc = create_sub_query_expression(db, default_table, tables, condition, binder_context, sub_query_expr);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to create the sub query expression. rc=%s", strrc(rc));
      delete filter_unit;
      filter_unit = nullptr;
      return rc;
    }
    filter_unit->set_sub_query_expr(std::move(sub_query_expr));

    // in / not in：子查询表达式本身就是整个谓词，没有左右操作数
    if (condition.is_in) {
      filter_unit->set_comp(comp);
      return RC::SUCCESS;
    }
  }

  if (condition.left_is_attr) {
    Table           *table = nullptr;
    const FieldMeta *field = nullptr;
    rc                     = get_table_and_field(db, default_table, tables, condition.left_attr, table, field);
    if (rc != RC::SUCCESS) {
      LOG_WARN("cannot find attr");
      delete filter_unit;
      filter_unit = nullptr;
      return rc;
    }
    FilterObj filter_obj;
    filter_obj.init_attr(Field(table, field));
    filter_unit->set_left(filter_obj);
  } else {
    FilterObj filter_obj;
    filter_obj.init_value(condition.left_value);
    filter_unit->set_left(filter_obj);
  }

  if (condition.right_is_attr) {
    Table           *table = nullptr;
    const FieldMeta *field = nullptr;
    rc                     = get_table_and_field(db, default_table, tables, condition.right_attr, table, field);
    if (rc != RC::SUCCESS) {
      LOG_WARN("cannot find attr");
      delete filter_unit;
      filter_unit = nullptr;
      return rc;
    }
    FilterObj filter_obj;
    filter_obj.init_attr(Field(table, field));
    filter_unit->set_right(filter_obj);
  } else {
    FilterObj filter_obj;
    filter_obj.init_value(condition.right_value);
    filter_unit->set_right(filter_obj);
  }

  filter_unit->set_comp(comp);

  // 检查两个类型是否能够比较
  return rc;
}
