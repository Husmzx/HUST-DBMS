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
// Created by Meiyi & Wangyunlai on 2021/5/12.
//

#pragma once

#include "common/sys/rc.h"
#include "common/lang/string.h"
#include "sql/parser/parse_defs.h"

namespace Json {
class Value;
}  // namespace Json

/**
 * @brief 字段元数据
 *
 */
class FieldMeta
{
public:
  FieldMeta();
  FieldMeta(const char *name, AttrType attr_type, int attr_offset, int attr_len, bool visible, int field_id,
      bool nullable = false);
  ~FieldMeta() = default;

  RC init(const char *name, AttrType attr_type, int attr_offset, int attr_len, bool visible, int field_id,
      bool nullable = false);

public:
  const char *name() const;
  AttrType    type() const;
  int         offset() const;
  int         len() const;
  bool        visible() const;
  int         field_id() const;
  bool        nullable() const;

  /**
   * 可空字段在记录里比数据多占 1 个字节，紧挨在数据前面（offset() - 1），非 0 表示这个字段是 NULL。
   * 不可空字段没有这个字节，这两个函数什么也不做。
   */
  bool is_null_in(const char *record) const { return nullable_ && record[attr_offset_ - 1] != 0; }
  void set_null_in(char *record, bool is_null) const
  {
    if (nullable_) {
      record[attr_offset_ - 1] = is_null ? 1 : 0;
    }
  }

public:
  void desc(ostream &os) const;

public:
  void      to_json(Json::Value &json_value) const;
  static RC from_json(const Json::Value &json_value, FieldMeta &field);

protected:
  string   name_;
  AttrType attr_type_;
  int      attr_offset_;
  int      attr_len_;
  bool     visible_;
  int      field_id_;
  bool     nullable_ = false;
};
