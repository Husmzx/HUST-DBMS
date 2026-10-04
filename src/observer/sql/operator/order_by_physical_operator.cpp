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

#include "sql/operator/order_by_physical_operator.h"
#include "common/log/log.h"

#include <algorithm>

RC OrderByPhysicalOperator::open(Trx *trx)
{
  if (children_.size() != 1) {
    LOG_WARN("order by operator should have exactly one child");
    return RC::INTERNAL;
  }

  PhysicalOperator *child = children_[0].get();
  RC                rc    = child->open(trx);
  if (OB_FAIL(rc)) {
    return rc;
  }

  rows_.clear();
  next_row_ = 0;
  while (OB_SUCC(rc = child->next())) {
    Tuple *tuple = child->current_tuple();
    if (nullptr == tuple) {
      child->close();
      return RC::INTERNAL;
    }

    vector<Value> row(tuple->cell_num());
    for (int i = 0; i < tuple->cell_num(); i++) {
      rc = tuple->cell_at(i, row[i]);
      if (OB_FAIL(rc)) {
        child->close();
        return rc;
      }
    }
    rows_.emplace_back(std::move(row));
  }
  child->close();
  if (rc != RC::RECORD_EOF) {
    return rc;
  }

  // 稳定排序：键相同的行保持子算子给出的顺序。Value::compare 里 NULL 最小，所以升序时 NULL 在最前、降序时在最后
  stable_sort(rows_.begin(), rows_.end(), [this](const vector<Value> &left, const vector<Value> &right) {
    for (size_t i = 0; i < key_positions_.size(); i++) {
      const int pos = key_positions_[i];
      const int cmp = left[pos].compare(right[pos]);
      if (cmp != 0) {
        return ascending_[i] ? cmp < 0 : cmp > 0;
      }
    }
    return false;
  });
  return RC::SUCCESS;
}

RC OrderByPhysicalOperator::next()
{
  if (next_row_ >= rows_.size()) {
    return RC::RECORD_EOF;
  }

  const vector<Value> &row = rows_[next_row_++];
  tuple_.set_cells(vector<Value>(row.begin(), row.begin() + visible_cells_));
  return RC::SUCCESS;
}

RC OrderByPhysicalOperator::close()
{
  rows_.clear();
  next_row_ = 0;
  return RC::SUCCESS;
}

RC OrderByPhysicalOperator::tuple_schema(TupleSchema &schema) const
{
  TupleSchema child_schema;
  RC          rc = children_[0]->tuple_schema(child_schema);
  if (OB_FAIL(rc)) {
    return rc;
  }
  // 子算子（投影）后面可能带着 select 里没有的排序键，不能输出
  for (int i = 0; i < visible_cells_ && i < child_schema.cell_num(); i++) {
    schema.append_cell(child_schema.cell_at(i));
  }
  return RC::SUCCESS;
}
