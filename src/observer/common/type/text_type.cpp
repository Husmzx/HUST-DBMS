/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "common/lang/comparator.h"
#include "common/log/log.h"
#include "common/type/date_type.h"
#include "common/type/text_type.h"
#include "common/value.h"

int TextType::compare(const Value &left, const Value &right) const
{
  ASSERT((left.attr_type() == AttrType::TEXTS || left.attr_type() == AttrType::CHARS) &&
             (right.attr_type() == AttrType::TEXTS || right.attr_type() == AttrType::CHARS),
      "invalid type");
  return common::compare_string(
      (void *)left.value_.pointer_value_, left.length_, (void *)right.value_.pointer_value_, right.length_);
}

RC TextType::set_value_from_str(Value &val, const string &data) const
{
  val.set_string(data.c_str());
  val.set_type(AttrType::TEXTS);
  return RC::SUCCESS;
}

RC TextType::cast_to(const Value &val, AttrType type, Value &result) const
{
  switch (type) {
    case AttrType::CHARS:
    case AttrType::TEXTS: {
      result.set_string(val.value_.pointer_value_, val.length_);
      result.set_type(AttrType::TEXTS);
      return RC::SUCCESS;
    }
    case AttrType::DATES: {
      int date_value = 0;
      RC  rc         = DateType::parse(val.value_.pointer_value_, date_value);
      if (OB_SUCC(rc)) {
        result.set_date(date_value);
      }
      return rc;
    }
    default: return RC::UNIMPLEMENTED;
  }
  return RC::SUCCESS;
}

int TextType::cast_cost(AttrType type)
{
  if (type == AttrType::TEXTS) {
    return 0;
  }
  // 文本列不做隐式类型转换，避免被当成其它类型参与运算/比较
  return INT32_MAX;
}

RC TextType::to_string(const Value &val, string &result) const
{
  stringstream ss;
  ss << val.value_.pointer_value_;
  result = ss.str();
  return RC::SUCCESS;
}
