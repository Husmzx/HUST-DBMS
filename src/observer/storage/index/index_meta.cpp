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
// Created by Wangyunlai.wyl on 2021/5/18.
//

#include "storage/index/index_meta.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "storage/field/field_meta.h"
#include "storage/table/table_meta.h"
#include "json/json.h"

const static Json::StaticString FIELD_NAME("name");
const static Json::StaticString FIELD_FIELD_NAME("field_name");        // 旧格式：单个字符串
const static Json::StaticString FIELD_FIELD_NAMES("field_names");      // 新格式：字符串数组
const static Json::StaticString FIELD_UNIQUE("unique");

RC IndexMeta::init(const char *name, const vector<string> &fields, bool unique)
{
  if (common::is_blank(name)) {
    LOG_ERROR("Failed to init index, name is empty.");
    return RC::INVALID_ARGUMENT;
  }
  if (fields.empty()) {
    LOG_ERROR("Failed to init index [%s], no field specified.", name);
    return RC::INVALID_ARGUMENT;
  }

  name_   = name;
  fields_ = fields;
  unique_ = unique;
  return RC::SUCCESS;
}

void IndexMeta::to_json(Json::Value &json_value) const
{
  Json::Value field_names(Json::arrayValue);
  for (const string &field : fields_) {
    field_names.append(field);
  }

  json_value[FIELD_NAME]        = name_;
  json_value[FIELD_FIELD_NAMES] = field_names;
  json_value[FIELD_UNIQUE]      = unique_;
}

RC IndexMeta::from_json(const TableMeta &table, const Json::Value &json_value, IndexMeta &index)
{
  const Json::Value &name_value = json_value[FIELD_NAME];
  if (!name_value.isString()) {
    LOG_ERROR("Index name is not a string. json value=%s", name_value.toStyledString().c_str());
    return RC::INTERNAL;
  }

  // 新格式是 field_names 数组；旧元数据（单列索引）只有 field_name 字符串，兼容读
  vector<string> fields;
  const Json::Value &field_names_value = json_value[FIELD_FIELD_NAMES];
  if (field_names_value.isArray()) {
    for (const Json::Value &field_value : field_names_value) {
      if (!field_value.isString()) {
        LOG_ERROR("Field name of index [%s] is not a string. json value=%s",
            name_value.asCString(), field_value.toStyledString().c_str());
        return RC::INTERNAL;
      }
      fields.emplace_back(field_value.asCString());
    }
  } else {
    const Json::Value &field_value = json_value[FIELD_FIELD_NAME];
    if (!field_value.isString()) {
      LOG_ERROR("Field name of index [%s] is not a string. json value=%s",
          name_value.asCString(), field_value.toStyledString().c_str());
      return RC::INTERNAL;
    }
    fields.emplace_back(field_value.asCString());
  }

  if (fields.empty()) {
    LOG_ERROR("Deserialize index [%s]: no field.", name_value.asCString());
    return RC::INTERNAL;
  }

  for (const string &field_name : fields) {
    const FieldMeta *field = table.field(field_name.c_str());
    if (nullptr == field) {
      LOG_ERROR("Deserialize index [%s]: no such field: %s", name_value.asCString(), field_name.c_str());
      return RC::SCHEMA_FIELD_MISSING;
    }
  }

  // 旧的元数据里没有 unique，缺省为普通索引
  const bool unique = json_value[FIELD_UNIQUE].isBool() ? json_value[FIELD_UNIQUE].asBool() : false;
  return index.init(name_value.asCString(), fields, unique);
}

const char *IndexMeta::name() const { return name_.c_str(); }

void IndexMeta::desc(ostream &os) const
{
  os << "index name=" << name_ << ", fields=";
  for (size_t i = 0; i < fields_.size(); i++) {
    if (i != 0) {
      os << ",";
    }
    os << fields_[i];
  }
  os << ", unique=" << (unique_ ? "yes" : "no");
}