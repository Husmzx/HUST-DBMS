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
// Created by Wangyunlai on 2022/6/6.
//

#include "sql/stmt/select_stmt.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "sql/stmt/filter_stmt.h"
#include "storage/db/db.h"
#include "storage/table/table.h"
#include "sql/parser/expression_binder.h"

using namespace std;
using namespace common;

SelectStmt::~SelectStmt()
{
  if (nullptr != filter_stmt_) {
    delete filter_stmt_;
    filter_stmt_ = nullptr;
  }
}

RC SelectStmt::create(Db *db, SelectSqlNode &select_sql, Stmt *&stmt, BinderContext *outer)
{
  if (nullptr == db) {
    LOG_WARN("invalid argument. db is null");
    return RC::INVALID_ARGUMENT;
  }

  BinderContext binder_context;
  binder_context.set_db(db);  // 括号里的子查询要用它去库里找表
  if (outer != nullptr) {
    // 子查询：比父查询深一层，共用同一条语句的外层元组栈（相关子查询每外层行重算时要用）
    binder_context.set_outer(outer);
    binder_context.set_level(outer->level() + 1);
    binder_context.set_sub_query_runtime(outer->sub_query_runtime());
  } else {
    binder_context.set_level(0);
    binder_context.set_sub_query_runtime(make_shared<SubQueryRuntime>());
  }

  // collect tables in `from` statement
  vector<Table *>                tables;
  unordered_map<string, Table *> table_map;
  for (size_t i = 0; i < select_sql.relations.size(); i++) {
    const char *table_name = select_sql.relations[i].c_str();
    if (nullptr == table_name) {
      LOG_WARN("invalid argument. relation name is null. index=%d", i);
      return RC::INVALID_ARGUMENT;
    }

    Table *table = db->find_table(table_name);
    if (nullptr == table) {
      LOG_WARN("no such table. db=%s, table_name=%s", db->name(), table_name);
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }

    // 同一张表在 from 里出现两次且没有别名（别名不支持），MySQL 报 Not unique table/alias
    if (!table_map.insert({table_name, table}).second) {
      LOG_WARN("table appears more than once in the from list. table_name=%s", table_name);
      return RC::INVALID_ARGUMENT;
    }

    binder_context.add_table(table);
    tables.push_back(table);
  }

  // 不带表名的 * 只能是选择列表的第一项：MySQL 对 `select id, *`、`select *, *` 报语法错误。
  // t.* 不受此限：它也是 StarExpr，但带着表名。
  for (size_t i = 1; i < select_sql.expressions.size(); i++) {
    Expression *expression = select_sql.expressions[i].get();
    if (expression->type() == ExprType::STAR && is_blank(static_cast<StarExpr *>(expression)->table_name())) {
      LOG_INFO("a bare '*' is only allowed as the first select item");
      return RC::INVALID_ARGUMENT;
    }
  }

  // collect query fields in `select` statement
  vector<unique_ptr<Expression>> bound_expressions;
  ExpressionBinder expression_binder(binder_context);
  
  for (unique_ptr<Expression> &expression : select_sql.expressions) {
    RC rc = expression_binder.bind_expression(expression, bound_expressions);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind expression failed. rc=%s", strrc(rc));
      return rc;
    }
  }

  vector<unique_ptr<Expression>> group_by_expressions;
  for (unique_ptr<Expression> &expression : select_sql.group_by) {
    RC rc = expression_binder.bind_expression(expression, group_by_expressions);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind expression failed. rc=%s", strrc(rc));
      return rc;
    }
  }

  // order by 的键：绑定成字段表达式（表名限定符、不带表名的列、未知列的规则与 select 列表一致）
  vector<unique_ptr<Expression>> order_by_expressions;
  vector<bool>                   order_ascending;
  for (const OrderByItem &item : select_sql.order_by) {
    unique_ptr<Expression>         key(new UnboundFieldExpr(item.attr.relation_name, item.attr.attribute_name));
    vector<unique_ptr<Expression>> bound;
    RC rc = expression_binder.bind_expression(key, bound);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind order by key failed. rc=%s", strrc(rc));
      return rc;
    }
    if (bound.size() != 1 || bound[0]->type() != ExprType::FIELD) {
      return RC::INVALID_ARGUMENT;
    }
    order_by_expressions.emplace_back(std::move(bound[0]));
    order_ascending.push_back(item.ascending);
  }
  if (!order_by_expressions.empty()) {
    bool has_aggregate = false;
    for (const unique_ptr<Expression> &expression : bound_expressions) {
      has_aggregate = has_aggregate || expression->type() == ExprType::AGGREGATION;
    }
    if (!group_by_expressions.empty()) {
      return RC::UNSUPPORTED;  // 分组之后的排序归 group-by 题
    }
    if (has_aggregate) {
      // 没有 group by 的聚合只有一行结果，排序没有意义，MySQL 也照常返回这一行（键上面已经校验过存在）
      order_by_expressions.clear();
      order_ascending.clear();
    }
  }

  Table *default_table = nullptr;
  if (tables.size() == 1) {
    default_table = tables[0];
  }

  // create filter statement in `where` statement
  FilterStmt *filter_stmt = nullptr;
  RC          rc          = FilterStmt::create(db,
      default_table,
      &table_map,
      select_sql.conditions.data(),
      static_cast<int>(select_sql.conditions.size()),
      filter_stmt,
      &binder_context);
  if (rc != RC::SUCCESS) {
    LOG_WARN("cannot construct filter stmt");
    return rc;
  }

  // everything alright
  SelectStmt *select_stmt = new SelectStmt();

  select_stmt->tables_.swap(tables);
  select_stmt->query_expressions_.swap(bound_expressions);
  select_stmt->filter_stmt_ = filter_stmt;
  select_stmt->group_by_.swap(group_by_expressions);
  select_stmt->order_by_.swap(order_by_expressions);
  select_stmt->order_ascending_.swap(order_ascending);
  stmt                      = select_stmt;
  return RC::SUCCESS;
}
