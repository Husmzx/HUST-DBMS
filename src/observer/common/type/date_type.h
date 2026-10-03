/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once

#include "common/type/data_type.h"

/**
 * @brief 日期类型
 * @ingroup DataType
 * @details 日期用一个 int 存储，值是 YYYYMMDD，比如 2020-01-21 存为 20200121。
 * 这样日期的大小顺序和整数的大小顺序一致，B+树等需要比较的地方可以直接按整数比较。
 * 合法的日期按MySQL的范围，年份在 1000~9999 之间，并且要检查每个月的天数和闰年。
 */
class DateType : public DataType
{
public:
  DateType() : DataType(AttrType::DATES) {}
  virtual ~DateType() = default;

  int compare(const Value &left, const Value &right) const override;
  int compare(const Column &left, const Column &right, int left_idx, int right_idx) const override;

  RC cast_to(const Value &val, AttrType type, Value &result) const override;

  RC set_value_from_str(Value &val, const string &data) const override;

  RC to_string(const Value &val, string &result) const override;

public:
  /// 年月日是否是一个真实存在的日期（检查每月的天数，以及闰年）
  static bool is_valid_date(int year, int month, int day);

  /**
   * @brief 解析 "YYYY-M-D" 格式的日期，月和日可以只写一位数字
   * @param date_value 解析成功时返回 YYYYMMDD
   * @return 格式不对或者日期不存在，返回 INVALID_ARGUMENT
   */
  static RC parse(const char *str, int &date_value);

  /// YYYYMMDD 格式化成 "YYYY-MM-DD"
  static string format(int date_value);
};
