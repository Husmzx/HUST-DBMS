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

#pragma once

#include "sql/expr/expression.h"

class Db;

class BinderContext
{
public:
  BinderContext()          = default;
  virtual ~BinderContext() = default;

  void add_table(Table *table) { query_tables_.push_back(table); }

  Table *find_table(const char *table_name) const;

  const vector<Table *> &query_tables() const { return query_tables_; }

  /// 绑子查询要用 db（子查询里的表要从库里找）。不是所有绑定上下文都需要，所以默认是空的。
  void set_db(Db *db) { db_ = db; }
  Db  *db() const { return db_; }

  /// 父查询的绑定上下文。相关子查询里的列在本层找不到时，顺着这条链往外层找。
  void set_outer(BinderContext *outer) { outer_ = outer; }
  BinderContext *outer() const { return outer_; }

  /// 本层查询的层号：最外层是 0，每进一层子查询加一。
  void set_level(int level) { level_ = level; }
  int  level() const { return level_; }

  /// 一条语句里所有子查询共享的外层元组栈（相关子查询每外层行重算时要往里压行）。
  void set_sub_query_runtime(shared_ptr<SubQueryRuntime> runtime) { sub_query_runtime_ = std::move(runtime); }
  const shared_ptr<SubQueryRuntime> &sub_query_runtime() const { return sub_query_runtime_; }

  /// 顺链找表（从本层往外层）。找到就把它的层号写进 level。
  Table *find_table_in_chain(const char *table_name, int *level) const;

  /// 顺链找"哪一层有这一列"（从本层往外层，同一层里几张表都有这一列算歧义，返回 nullptr）。
  Table *find_field_table_in_chain(const char *field_name, int *level) const;

private:
  vector<Table *>             query_tables_;
  Db                         *db_ = nullptr;
  BinderContext              *outer_ = nullptr;
  int                         level_ = 0;
  shared_ptr<SubQueryRuntime> sub_query_runtime_;
};

/**
 * @brief 绑定表达式
 * @details 绑定表达式，就是在SQL解析后，得到文本描述的表达式，将表达式解析为具体的数据库对象
 */
class ExpressionBinder
{
public:
  ExpressionBinder(BinderContext &context) : context_(context) {}
  virtual ~ExpressionBinder() = default;

  RC bind_expression(unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions);

private:
  RC bind_star_expression(unique_ptr<Expression> &star_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_unbound_field_expression(
      unique_ptr<Expression> &unbound_field_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_field_expression(unique_ptr<Expression> &field_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_value_expression(unique_ptr<Expression> &value_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_cast_expression(unique_ptr<Expression> &cast_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_comparison_expression(
      unique_ptr<Expression> &comparison_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_conjunction_expression(
      unique_ptr<Expression> &conjunction_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_arithmetic_expression(
      unique_ptr<Expression> &arithmetic_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_aggregate_expression(
      unique_ptr<Expression> &aggregate_expr, vector<unique_ptr<Expression>> &bound_expressions);
  RC bind_unbound_sub_query_expression(
      unique_ptr<Expression> &sub_query_expr, vector<unique_ptr<Expression>> &bound_expressions);

private:
  BinderContext &context_;
};
