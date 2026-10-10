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
// Created by wangyunlai.wyl on 2021/5/19.
//

#include "storage/index/bplus_tree_index.h"
#include "common/log/log.h"
#include "storage/table/table.h"
#include "storage/db/db.h"

BplusTreeIndex::~BplusTreeIndex() noexcept { close(); }

void BplusTreeIndex::make_user_key(const char *record, char *key) const
{
  int offset = 0;
  for (const FieldMeta &field_meta : field_metas_) {
    if (field_meta.is_null_in(record)) {
      memset(key + offset, 0, field_meta.len());
    } else {
      memcpy(key + offset, record + field_meta.offset(), field_meta.len());
    }
    offset += field_meta.len();
  }
}

bool BplusTreeIndex::should_skip_null(const char *record) const
{
  // 唯一索引：含 NULL 的行不索引，这样可空列上的唯一索引允许有多个 NULL，与 MySQL 一致。
  // 非唯一索引：NULL 也编进索引（NULL 的那几列在键里填 0），否则按索引前缀查会漏掉这样的行
  if (!index_meta_.unique()) {
    return false;
  }

  for (const FieldMeta &field_meta : field_metas_) {
    if (field_meta.is_null_in(record)) {
      return true;
    }
  }
  return false;
}

static vector<IndexKeyColumn> to_key_columns(const vector<FieldMeta> &field_metas)
{
  vector<IndexKeyColumn> columns;
  columns.reserve(field_metas.size());
  for (const FieldMeta &field_meta : field_metas) {
    columns.push_back(IndexKeyColumn{field_meta.type(), field_meta.len()});
  }
  return columns;
}

RC BplusTreeIndex::create(
    Table *table, const char *file_name, const IndexMeta &index_meta, const vector<FieldMeta> &field_metas)
{
  if (inited_) {
    LOG_WARN("Failed to create index due to the index has been created before. file_name:%s, index:%s",
        file_name, index_meta.name());
    return RC::RECORD_OPENNED;
  }

  Index::init(index_meta, field_metas);

  BufferPoolManager &bpm = table->db()->buffer_pool_manager();
  RC rc = index_handler_.create(table->db()->log_handler(), bpm, file_name, to_key_columns(field_metas));
  if (RC::SUCCESS != rc) {
    LOG_WARN("Failed to create index_handler, file_name:%s, index:%s, rc:%s",
        file_name, index_meta.name(), strrc(rc));
    return rc;
  }

  inited_ = true;
  table_  = table;
  LOG_INFO("Successfully create index, file_name:%s, index:%s", file_name, index_meta.name());
  return RC::SUCCESS;
}

RC BplusTreeIndex::open(
    Table *table, const char *file_name, const IndexMeta &index_meta, const vector<FieldMeta> &field_metas)
{
  if (inited_) {
    LOG_WARN("Failed to open index due to the index has been initedd before. file_name:%s, index:%s",
        file_name, index_meta.name());
    return RC::RECORD_OPENNED;
  }

  Index::init(index_meta, field_metas);

  BufferPoolManager &bpm = table->db()->buffer_pool_manager();
  RC rc = index_handler_.open(table->db()->log_handler(), bpm, file_name);
  if (RC::SUCCESS != rc) {
    LOG_WARN("Failed to open index_handler, file_name:%s, index:%s, rc:%s",
        file_name, index_meta.name(), strrc(rc));
    return rc;
  }

  inited_ = true;
  table_  = table;
  LOG_INFO("Successfully open index, file_name:%s, index:%s", file_name, index_meta.name());
  return RC::SUCCESS;
}

RC BplusTreeIndex::close()
{
  if (inited_) {
    LOG_INFO("Begin to close index, index:%s", index_meta_.name());
    index_handler_.close();
    inited_ = false;
  }
  LOG_INFO("Successfully close index.");
  return RC::SUCCESS;
}

RC BplusTreeIndex::insert_entry(const char *record, const RID *rid)
{
  if (should_skip_null(record)) {
    return RC::SUCCESS;
  }

  string key(key_attr_length_, '\0');
  make_user_key(record, key.data());

  if (index_meta_.unique()) {
    // 唯一索引：已经有同样的键就拒绝。调用方（HeapTableEngine::insert_record）会撤销这一行已经写入的记录和其它索引项
    // get_entry 对单列 char 键的约定是"C 字符串，key_len 是字符串长度"（BplusTreeScanner::fix_user_key 里有断言），
    // 而记录里的 char 字段是定长字节、可能写满而没有结束符，不能直接把记录指针传进去：复制一份再按字符串长度查
    int key_len = key_attr_length_;
    if (is_single_char_column()) {
      key_len = static_cast<int>(strlen(key.c_str()));
    }

    list<RID> rids;
    RC        rc = index_handler_.get_entry(key.data(), key_len, rids);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (!rids.empty()) {
      LOG_TRACE("duplicate key in unique index %s", index_meta_.name());
      return RC::RECORD_DUPLICATE_KEY;
    }
  }
  return index_handler_.insert_entry(key.data(), rid);
}

RC BplusTreeIndex::delete_entry(const char *record, const RID *rid)
{
  if (should_skip_null(record)) {
    return RC::SUCCESS;  // 这样的行没有进过索引，见 insert_entry
  }

  string key(key_attr_length_, '\0');
  make_user_key(record, key.data());
  return index_handler_.delete_entry(key.data(), rid);
}

IndexScanner *BplusTreeIndex::create_scanner(
    const char *left_key, int left_len, bool left_inclusive, const char *right_key, int right_len, bool right_inclusive)
{
  BplusTreeIndexScanner *index_scanner = new BplusTreeIndexScanner(index_handler_);
  RC rc = index_scanner->open(left_key, left_len, left_inclusive, right_key, right_len, right_inclusive);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to open index scanner. rc=%d:%s", rc, strrc(rc));
    delete index_scanner;
    return nullptr;
  }
  return index_scanner;
}

RC BplusTreeIndex::sync() { return index_handler_.sync(); }

////////////////////////////////////////////////////////////////////////////////
BplusTreeIndexScanner::BplusTreeIndexScanner(BplusTreeHandler &tree_handler) : tree_scanner_(tree_handler) {}

BplusTreeIndexScanner::~BplusTreeIndexScanner() noexcept { tree_scanner_.close(); }

RC BplusTreeIndexScanner::open(
    const char *left_key, int left_len, bool left_inclusive, const char *right_key, int right_len, bool right_inclusive)
{
  return tree_scanner_.open(left_key, left_len, left_inclusive, right_key, right_len, right_inclusive);
}

RC BplusTreeIndexScanner::next_entry(RID *rid) { return tree_scanner_.next_entry(*rid); }

RC BplusTreeIndexScanner::destroy()
{
  delete this;
  return RC::SUCCESS;
}
