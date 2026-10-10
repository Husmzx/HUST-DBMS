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

#pragma once

#include "common/lang/memory.h"
#include "common/lang/vector.h"
#include "common/sys/rc.h"
#include "common/type/attr_type.h"
#include "sql/stmt/filter_stmt.h"

class Stmt;
class CalcStmt;
class SelectStmt;
class FilterStmt;
class InsertStmt;
class DeleteStmt;
class UpdateStmt;
class ExplainStmt;
class LogicalOperator;
class Expression;

class LogicalPlanGenerator
{
public:
  LogicalPlanGenerator()          = default;
  virtual ~LogicalPlanGenerator() = default;

  RC create(Stmt *stmt, unique_ptr<LogicalOperator> &logical_operator);

private:
  RC create_plan(CalcStmt *calc_stmt, unique_ptr<LogicalOperator> &logical_operator);
  RC create_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator);
  RC create_plan(FilterStmt *filter_stmt, unique_ptr<LogicalOperator> &logical_operator);
  RC create_plan(InsertStmt *insert_stmt, unique_ptr<LogicalOperator> &logical_operator);
  RC create_plan(DeleteStmt *delete_stmt, unique_ptr<LogicalOperator> &logical_operator);
  RC create_plan(UpdateStmt *update_stmt, unique_ptr<LogicalOperator> &logical_operator);
  RC create_plan(ExplainStmt *explain_stmt, unique_ptr<LogicalOperator> &logical_operator);

  RC create_group_by_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator);

  /// 生成 select 的扫描 / 连接 / 过滤部分（不含 group by / project / order by）
  /// 多表时会按条件引用的表集合把条件下推到表扫描和对应的连接步骤，避免先materialize笛卡尔积
  RC create_scan_and_filter_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator);

  /// 把一个 filter unit 转成比较表达式（含隐式类型转换逻辑）
  RC create_filter_unit_expression(const FilterUnit *filter_unit, unique_ptr<Expression> &expression);

  /// 把一组 filter unit 转成一组比较表达式（它们之间是 AND 关系）
  RC create_filter_expressions(const vector<FilterUnit *> &filter_units, vector<unique_ptr<Expression>> &expressions);

  int implicit_cast_cost(AttrType from, AttrType to);
};
