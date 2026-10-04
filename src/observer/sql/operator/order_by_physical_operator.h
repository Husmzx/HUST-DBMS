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

#include "sql/expr/tuple.h"
#include "sql/operator/physical_operator.h"

/**
 * @brief 排序物理算子
 * @ingroup PhysicalOperator
 * @details open 时把子算子（投影）的所有行取出来存成值，稳定排序；之后逐行输出前 visible_cells 个单元格。
 * 子算子给出的元组引用着页面里的记录，扫描关闭后就不可靠，所以必须复制出值，不能只记元组指针。
 */
class OrderByPhysicalOperator : public PhysicalOperator
{
public:
  OrderByPhysicalOperator(vector<int> key_positions, vector<bool> ascending, int visible_cells)
      : key_positions_(std::move(key_positions)), ascending_(std::move(ascending)), visible_cells_(visible_cells)
  {}
  virtual ~OrderByPhysicalOperator() = default;

  PhysicalOperatorType type() const override { return PhysicalOperatorType::ORDER_BY; }
  OpType               get_op_type() const override { return OpType::ORDERBY; }

  RC open(Trx *trx) override;
  RC next() override;
  RC close() override;

  Tuple *current_tuple() override { return &tuple_; }

  RC tuple_schema(TupleSchema &schema) const override;

private:
  vector<int>  key_positions_;
  vector<bool> ascending_;
  int          visible_cells_ = 0;

  vector<vector<Value>> rows_;
  size_t                next_row_ = 0;
  ValueListTuple        tuple_;
};
