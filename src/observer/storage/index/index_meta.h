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
// Created by Wangyunlai on 2021/5/12.
//

#pragma once

#include <vector>

#include "common/sys/rc.h"
#include "common/lang/string.h"

class TableMeta;
class FieldMeta;

namespace Json {
class Value;
}  // namespace Json

/**
 * @brief 描述一个索引
 * @ingroup Index
 * @details 一个索引包含了表的哪些字段，索引的名称等。
 * 如果以后实现了多种类型的索引，还需要记录索引的类型，对应类型的一些元数据等
 */
class IndexMeta
{
public:
  IndexMeta() = default;

  /**
   * @brief 初始化索引元数据
   * @param fields 索引列的名字，顺序就是索引的列顺序；比较时按这个顺序逐列比
   */
  RC init(const char *name, const vector<string> &fields, bool unique = false);

public:
  const char *name() const;
  /// 索引列名，按索引列顺序
  const vector<string> &fields() const { return fields_; }
  int                   field_num() const { return static_cast<int>(fields_.size()); }
  /// 第 i 列的名字（i 从 0 开始）
  const char *field(int i) const { return fields_[i].c_str(); }
  bool        unique() const { return unique_; }

  void desc(ostream &os) const;

public:
  void      to_json(Json::Value &json_value) const;
  static RC from_json(const TableMeta &table, const Json::Value &json_value, IndexMeta &index);

protected:
  string         name_;    // index's name
  vector<string> fields_;  // field names，按索引列顺序
  bool           unique_ = false;  // 唯一索引：同一个键最多一行（含 NULL 的行不进索引，所以不受限制）
};
