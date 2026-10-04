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
// Created by Wangyunlai on 2024/05/29.
//

#pragma once

#include "common/value.h"
#include "common/sys/rc.h"

/**
 * @brief 聚合函数的计算器
 * @details 每个分组、每个聚合函数有一个。先对分组内的每个值调用 accumulate，最后调用 evaluate 取结果。
 * 没有累计过任何值时，count 的结果是 0，其它聚合函数的结果是 NULL。
 * @note 聚合函数都跳过 NULL 值（count(*) 例外：它的参数是常量 1）；没有任何非 NULL 值时结果是真正的 NULL。
 */
class Aggregator
{
public:
  virtual ~Aggregator() = default;

  virtual RC accumulate(const Value &value) = 0;
  virtual RC evaluate(Value &result)        = 0;

protected:
  /// 没有任何值可聚合时的结果
  static Value null_value() { return Value::null_value(); }

protected:
  Value value_;
};

class SumAggregator : public Aggregator
{
public:
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;
};

/// count(x)，count(*) 在绑定时已经改写成 count(1)，所以每个值都计数
class CountAggregator : public Aggregator
{
public:
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  int count_ = 0;
};

/// avg(x)，结果总是浮点数，即使参数是整数。用 double 累加，避免大整数相加时丢精度
class AvgAggregator : public Aggregator
{
public:
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  double sum_   = 0;
  int    count_ = 0;
};

/// max(x)，按参数类型自己的比较规则比较，所以字符串、日期也可以
class MaxAggregator : public Aggregator
{
public:
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  bool has_value_ = false;
};

/// min(x)
class MinAggregator : public Aggregator
{
public:
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;

private:
  bool has_value_ = false;
};
