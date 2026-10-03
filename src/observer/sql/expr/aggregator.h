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
 * @note 目前系统里还没有真正的 NULL 类型，这里的 NULL 是一个内容为 "NULL" 的字符串值，只用于输出。
 * 实现 NULL 类型之后，要换成真正的 NULL，并且各个聚合函数要跳过 NULL 值。
 */
class Aggregator
{
public:
  virtual ~Aggregator() = default;

  virtual RC accumulate(const Value &value) = 0;
  virtual RC evaluate(Value &result)        = 0;

protected:
  /// 没有任何值可聚合时的结果
  static Value null_value() { return Value("NULL"); }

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
