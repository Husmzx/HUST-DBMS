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

#include "common/sys/rc.h"
#include "common/value.h"
#include "sql/stmt/stmt.h"

class Table;
class FieldMeta;
class FilterStmt;

/**
 * @brief 更新语句
 * @ingroup Statement
 * @details 只支持更新一个字段。表、字段、新值的类型都在这里校验，所以执行时不会因为这些原因失败，
 * 也就不会出现更新了一部分行的情况。
 */
class UpdateStmt : public Stmt
{
public:
  UpdateStmt(Table *table, const FieldMeta *field, const Value &value, FilterStmt *filter_stmt);
  ~UpdateStmt() override;

  StmtType type() const override { return StmtType::UPDATE; }

public:
  static RC create(Db *db, const UpdateSqlNode &update_sql, Stmt *&stmt);

public:
  Table           *table() const { return table_; }
  const FieldMeta *field() const { return field_; }
  /// 新值，类型已经转换成和字段一致
  const Value &value() const { return value_; }
  FilterStmt  *filter_stmt() const { return filter_stmt_; }

private:
  Table           *table_       = nullptr;
  const FieldMeta *field_       = nullptr;
  Value            value_;
  FilterStmt      *filter_stmt_ = nullptr;
};
