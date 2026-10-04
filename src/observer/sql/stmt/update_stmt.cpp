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

#include "sql/stmt/update_stmt.h"
#include "common/log/log.h"
#include "sql/stmt/filter_stmt.h"
#include "storage/db/db.h"
#include "storage/table/table.h"

UpdateStmt::UpdateStmt(Table *table, const FieldMeta *field, const Value &value, FilterStmt *filter_stmt)
    : table_(table), field_(field), value_(value), filter_stmt_(filter_stmt)
{}

UpdateStmt::~UpdateStmt()
{
  if (nullptr != filter_stmt_) {
    delete filter_stmt_;
    filter_stmt_ = nullptr;
  }
}

RC UpdateStmt::create(Db *db, const UpdateSqlNode &update, Stmt *&stmt)
{
  stmt = nullptr;

  const char *table_name = update.relation_name.c_str();
  if (nullptr == db || common::is_blank(table_name)) {
    LOG_WARN("invalid argument. db=%p, table_name=%p", db, table_name);
    return RC::INVALID_ARGUMENT;
  }

  Table *table = db->find_table(table_name);
  if (nullptr == table) {
    LOG_WARN("no such table. db=%s, table_name=%s", db->name(), table_name);
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }

  // 被更新的字段必须存在，并且不能是事务用的系统字段
  const FieldMeta *field = table->table_meta().field(update.attribute_name.c_str());
  if (nullptr == field || !field->visible()) {
    LOG_WARN("no such field. table=%s, field=%s", table_name, update.attribute_name.c_str());
    return RC::SCHEMA_FIELD_NOT_EXIST;
  }

  // 新值要能变成字段的类型。在这里失败，就不会改动任何一行
  Value value = update.value;
  if (value.is_null() && !field->nullable()) {
    LOG_WARN("null value for a not null field. table=%s, field=%s", table_name, field->name());
    return RC::INVALID_ARGUMENT;
  }
  if (!value.is_null() && value.attr_type() != field->type()) {
    Value real_value;
    RC    rc = Value::cast_to(value, field->type(), real_value);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to cast value to the type of field. table=%s, field=%s, rc=%s",
          table_name, field->name(), strrc(rc));
      return rc;
    }
    value = real_value;
  }
  // 超长的字符串，MySQL严格模式下报错，不做截断
  if (field->type() == AttrType::CHARS && value.length() > field->len()) {
    LOG_WARN("value is too long for field. table=%s, field=%s, value length=%d, field length=%d",
        table_name, field->name(), value.length(), field->len());
    return RC::INVALID_ARGUMENT;
  }

  unordered_map<string, Table *> table_map;
  table_map.insert(pair<string, Table *>(string(table_name), table));

  FilterStmt *filter_stmt = nullptr;
  RC          rc          = FilterStmt::create(
      db, table, &table_map, update.conditions.data(), static_cast<int>(update.conditions.size()), filter_stmt);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create filter statement. rc=%d:%s", rc, strrc(rc));
    return rc;
  }

  stmt = new UpdateStmt(table, field, value, filter_stmt);
  return RC::SUCCESS;
}
