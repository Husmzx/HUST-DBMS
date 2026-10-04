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
// Created by WangYunlai on 2021/6/9.
//

#include "sql/operator/insert_physical_operator.h"
#include "sql/stmt/insert_stmt.h"
#include "storage/table/table.h"
#include "storage/trx/trx.h"

using namespace std;

InsertPhysicalOperator::InsertPhysicalOperator(Table *table, vector<vector<Value>> &&rows)
    : table_(table), rows_(std::move(rows))
{}

RC InsertPhysicalOperator::open(Trx *trx)
{
  // 一条 insert 可以带多行，这些行要么全部成功，要么全部失败。默认的 vacuous 事务没有回滚，所以：
  // 1. 先把每一行都变成记录（类型转换、长度、日期等检查都在这里），任何一行失败就直接返回，还没有写入任何东西；
  // 2. 再逐行写入；写入中途失败（例如唯一索引冲突）时，把已经写入的行逐个删除。
  vector<Record> records(rows_.size());
  for (size_t i = 0; i < rows_.size(); i++) {
    RC rc = table_->make_record(static_cast<int>(rows_[i].size()), rows_[i].data(), records[i]);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to make record. row=%d, rc=%s", static_cast<int>(i), strrc(rc));
      return rc;
    }
  }

  for (size_t i = 0; i < records.size(); i++) {
    RC rc = trx->insert_record(table_, records[i]);
    if (rc == RC::SUCCESS) {
      continue;
    }

    LOG_WARN("failed to insert record by transaction. row=%d, rc=%s", static_cast<int>(i), strrc(rc));
    // 第 i 行自己的写入失败时，存储层已经撤销了它；只需撤销前面成功的行，且倒序删除
    for (size_t j = i; j > 0; j--) {
      RC rc2 = trx->delete_record(table_, records[j - 1]);
      if (rc2 != RC::SUCCESS) {
        LOG_ERROR("failed to roll back row %d of a failed multi-row insert. rc=%s", static_cast<int>(j - 1), strrc(rc2));
      }
    }
    return rc;
  }
  return RC::SUCCESS;
}

RC InsertPhysicalOperator::next() { return RC::RECORD_EOF; }

RC InsertPhysicalOperator::close() { return RC::SUCCESS; }
