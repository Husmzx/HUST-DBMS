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

#pragma once

#include "common/lang/unordered_map.h"
#include "common/lang/vector.h"
#include "sql/expr/expression.h"
#include "sql/parser/parse_defs.h"
#include "sql/stmt/stmt.h"

class Db;
class Table;
class FieldMeta;
class BinderContext;

struct FilterObj
{
  bool  is_attr;
  Field field;
  Value value;

  void init_attr(const Field &field)
  {
    is_attr     = true;
    this->field = field;
  }

  void init_value(const Value &value)
  {
    is_attr     = false;
    this->value = value;
  }
};

class FilterUnit
{
public:
  FilterUnit() = default;
  ~FilterUnit() {}

  void set_comp(CompOp comp) { comp_ = comp; }

  CompOp comp() const { return comp_; }

  void set_left(const FilterObj &obj) { left_ = obj; }
  void set_right(const FilterObj &obj) { right_ = obj; }

  const FilterObj &left() const { return left_; }
  const FilterObj &right() const { return right_; }

  /// 带子查询的条件：表达式在这里建好（要用到 db），由逻辑计划生成器取走
  void                    set_sub_query_expr(unique_ptr<Expression> expr) { sub_query_expr_ = std::move(expr); }
  unique_ptr<Expression> &sub_query_expr() { return sub_query_expr_; }

  /// `expression comp_op expression` 的两个操作数（常量、列、算术表达式、括号里的子查询），
  /// 绑定时建好。非空时逻辑计划生成器用它，不再看 left_/right_。
  void                    set_left_expr(unique_ptr<Expression> expr) { left_expr_ = std::move(expr); }
  void                    set_right_expr(unique_ptr<Expression> expr) { right_expr_ = std::move(expr); }
  unique_ptr<Expression> &left_expr() { return left_expr_; }
  unique_ptr<Expression> &right_expr() { return right_expr_; }

private:
  CompOp                 comp_ = NO_OP;
  FilterObj              left_;
  FilterObj              right_;
  unique_ptr<Expression> sub_query_expr_;  ///< in/not in 时它就是整个谓词
  unique_ptr<Expression> left_expr_;       ///< 表达式操作数（新路径）
  unique_ptr<Expression> right_expr_;
};

/**
 * @brief Filter/谓词/过滤语句
 * @ingroup Statement
 */
class FilterStmt
{
public:
  FilterStmt() = default;
  virtual ~FilterStmt();

public:
  const vector<FilterUnit *> &filter_units() const { return filter_units_; }

public:
  /// enclosing 是所属查询的绑定上下文（有它才能认出子查询里对父查询列的引用）；顶层查询传 nullptr。
  static RC create(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
      const ConditionSqlNode *conditions, int condition_num, FilterStmt *&stmt, BinderContext *enclosing = nullptr);

  static RC create_filter_unit(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
      const ConditionSqlNode &condition, FilterUnit *&filter_unit, BinderContext &binder_context);

private:
  vector<FilterUnit *> filter_units_;  // 默认当前都是AND关系
};
