/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "common/type/date_type.h"
#include "common/lang/comparator.h"
#include "common/log/log.h"
#include "common/value.h"
#include "storage/common/column.h"

namespace {

bool is_leap_year(int year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

int days_in_month(int year, int month)
{
  static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month == 2 && is_leap_year(year)) {
    return 29;
  }
  return days[month - 1];
}

/// 从 p 开始读 min_len~max_len 个数字，读到的数字放在 out 里，p 前进到数字后面
bool read_digits(const char *&p, int min_len, int max_len, int &out)
{
  int len = 0;
  out     = 0;
  while (len < max_len && *p >= '0' && *p <= '9') {
    out = out * 10 + (*p - '0');
    ++p;
    ++len;
  }
  return len >= min_len;
}

}  // namespace

bool DateType::is_valid_date(int year, int month, int day)
{
  if (year < 1000 || year > 9999 || month < 1 || month > 12 || day < 1) {
    return false;
  }
  return day <= days_in_month(year, month);
}

RC DateType::parse(const char *str, int &date_value)
{
  if (str == nullptr) {
    return RC::INVALID_ARGUMENT;
  }

  int         year = 0, month = 0, day = 0;
  const char *p = str;
  // 年份必须是4位数字；月、日是1~2位数字；除此之外不能有任何多余的字符
  if (!read_digits(p, 4, 4, year) || *p++ != '-' || !read_digits(p, 1, 2, month) || *p++ != '-' ||
      !read_digits(p, 1, 2, day) || *p != '\0') {
    LOG_TRACE("invalid date format: %s", str);
    return RC::INVALID_ARGUMENT;
  }

  if (!is_valid_date(year, month, day)) {
    LOG_TRACE("invalid date: %s", str);
    return RC::INVALID_ARGUMENT;
  }

  date_value = year * 10000 + month * 100 + day;
  return RC::SUCCESS;
}

string DateType::format(int date_value)
{
  char buf[16];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", date_value / 10000, date_value / 100 % 100, date_value % 100);
  return buf;
}

int DateType::compare(const Value &left, const Value &right) const
{
  ASSERT(left.attr_type() == AttrType::DATES, "left type is not date");
  if (right.attr_type() != AttrType::DATES) {
    return INT32_MAX;
  }
  return common::compare_int((void *)&left.value_.int_value_, (void *)&right.value_.int_value_);
}

int DateType::compare(const Column &left, const Column &right, int left_idx, int right_idx) const
{
  ASSERT(left.attr_type() == AttrType::DATES, "left type is not date");
  ASSERT(right.attr_type() == AttrType::DATES, "right type is not date");
  return common::compare_int((void *)&((int *)left.data())[left_idx], (void *)&((int *)right.data())[right_idx]);
}

RC DateType::cast_to(const Value &val, AttrType type, Value &result) const
{
  switch (type) {
    case AttrType::CHARS: {
      result.set_string(format(val.value_.int_value_).c_str());
      return RC::SUCCESS;
    }
    default: {
      LOG_WARN("unsupported cast from date to %s", attr_type_to_string(type));
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
  }
}

RC DateType::set_value_from_str(Value &val, const string &data) const
{
  int date_value = 0;
  RC  rc         = parse(data.c_str(), date_value);
  if (OB_SUCC(rc)) {
    val.set_date(date_value);
  }
  return rc;
}

RC DateType::to_string(const Value &val, string &result) const
{
  result = format(val.value_.int_value_);
  return RC::SUCCESS;
}
