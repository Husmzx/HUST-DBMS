/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "sql/operator/update_physical_operator.h"
#include "common/log/log.h"
#include "storage/field/field_meta.h"
#include "storage/table/table.h"
#include "storage/trx/trx.h"

RC UpdatePhysicalOperator::open(Trx *trx)
{
  if (children_.empty()) {
    return RC::SUCCESS;
  }

  unique_ptr<PhysicalOperator> &child = children_[0];

  RC rc = child->open(trx);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to open child operator: %s", strrc(rc));
    return rc;
  }

  trx_ = trx;

  // 先把要更新的行全部取出来，再修改。一边扫描一边修改，扫描可能会看到刚插入的新行，同一行就会被更新多次。
  // 扫描器给出的记录只是指向页面的指针，扫描关闭后就不可靠了，所以要把数据复制出来。
  while (OB_SUCC(rc = child->next())) {
    Tuple *tuple = child->current_tuple();
    if (nullptr == tuple) {
      LOG_WARN("failed to get current record");
      child->close();
      return RC::INTERNAL;
    }

    RowTuple *row_tuple = static_cast<RowTuple *>(tuple);
    Record   &record    = row_tuple->record();

    Record old_record;
    rc = old_record.copy_data(record.data(), record.len());
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to copy record: %s", strrc(rc));
      child->close();
      return rc;
    }
    old_record.set_rid(record.rid());
    records_.emplace_back(std::move(old_record));
  }

  child->close();
  if (rc != RC::RECORD_EOF) {
    LOG_WARN("failed to scan records to update: %s", strrc(rc));
    return rc;
  }

  // 一条 update 要么改完所有行，要么一行都不改（唯一索引冲突、写入失败都会让整条语句失败）。默认的 vacuous 事务
  // 没有回滚，所以记下每一行"旧记录/新记录"，中途失败就倒序撤销。
  //
  // 每一行是先删旧行、再插新行：先插新行的话，唯一索引下只改非键列也会因为同键冲突而失败。
  vector<pair<Record, Record>> done;  // <旧记录, 新记录>，新记录带着插入后的 rid
  auto undo_all = [this, &done]() {
    for (size_t i = done.size(); i > 0; i--) {
      Record &old_rec = done[i - 1].first;
      Record &new_rec = done[i - 1].second;
      RC      rc2     = trx_->delete_record(table_, new_rec);
      if (OB_SUCC(rc2)) {
        rc2 = trx_->insert_record(table_, old_rec);
      }
      if (OB_FAIL(rc2)) {
        LOG_ERROR("failed to roll back an updated row: %s", strrc(rc2));
      }
    }
    done.clear();
  };

  for (Record &old_record : records_) {
    Record new_record;
    rc = table_->make_updated_record(old_record, field_, value_, new_record);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to make the updated record: %s", strrc(rc));
      undo_all();
      return rc;
    }

    // 新值和旧值相同，这一行不用动
    // （可空字段的 NULL 标志在数据前面 1 个字节，也要一起比较，否则 0 和 NULL 会被当成没变）
    const int cmp_start = field_->offset() - (field_->nullable() ? 1 : 0);
    const int cmp_len   = field_->len() + (field_->nullable() ? 1 : 0);
    if (0 == memcmp(old_record.data() + cmp_start, new_record.data() + cmp_start, cmp_len)) {
      continue;
    }

    rc = trx_->delete_record(table_, old_record);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to delete the old record: %s", strrc(rc));
      undo_all();
      return rc;
    }

    rc = trx_->insert_record(table_, new_record);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to insert the updated record: %s", strrc(rc));
      // 新行写不进去（比如键重复），先把这一行的旧记录放回去，再撤销前面已经改好的行
      RC rc2 = trx_->insert_record(table_, old_record);
      if (OB_FAIL(rc2)) {
        LOG_ERROR("failed to put the old record back: %s", strrc(rc2));
      }
      undo_all();
      return rc;
    }

    done.emplace_back(old_record, new_record);
  }

  return RC::SUCCESS;
}

RC UpdatePhysicalOperator::next() { return RC::RECORD_EOF; }

RC UpdatePhysicalOperator::close() { return RC::SUCCESS; }
