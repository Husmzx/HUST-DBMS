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
// Created by WangYunlai on 2022/12/08.
//

#pragma once

#include "sql/operator/logical_operator.h"

/**
 * @brief 排序逻辑算子，放在投影之上
 * @ingroup LogicalOperator
 * @details 子算子（投影）输出的每一行里，前 visible_cells 个是 select 列表，后面可能还有 select 里没有的排序键。
 * 排序键用它们在子算子输出里的位置表示。排序之后只输出前 visible_cells 个单元格。
 */
class OrderByLogicalOperator : public LogicalOperator
{
public:
  OrderByLogicalOperator(vector<int> key_positions, vector<bool> ascending, int visible_cells)
      : key_positions_(std::move(key_positions)), ascending_(std::move(ascending)), visible_cells_(visible_cells)
  {}
  virtual ~OrderByLogicalOperator() = default;

  LogicalOperatorType type() const override { return LogicalOperatorType::ORDER_BY; }
  OpType              get_op_type() const override { return OpType::LOGICALORDERBY; }

  const vector<int>  &key_positions() const { return key_positions_; }
  const vector<bool> &ascending() const { return ascending_; }
  int                 visible_cells() const { return visible_cells_; }

private:
  vector<int>  key_positions_;
  vector<bool> ascending_;
  int          visible_cells_ = 0;
};
