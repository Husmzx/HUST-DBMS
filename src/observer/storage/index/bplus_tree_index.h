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

#pragma once

#include "storage/index/bplus_tree.h"
#include "storage/index/index.h"

/**
 * @brief B+树索引
 * @ingroup Index
 */
class BplusTreeIndex : public Index
{
public:
  BplusTreeIndex() = default;
  virtual ~BplusTreeIndex() noexcept;

  RC create(Table *table, const char *file_name, const IndexMeta &index_meta,
      const vector<FieldMeta> &field_metas) override;
  RC open(Table *table, const char *file_name, const IndexMeta &index_meta,
      const vector<FieldMeta> &field_metas) override;
  RC close();

  RC insert_entry(const char *record, const RID *rid) override;
  RC delete_entry(const char *record, const RID *rid) override;

  /**
   * 扫描指定范围的数据
   */
  IndexScanner *create_scanner(const char *left_key, int left_len, bool left_inclusive, const char *right_key,
      int right_len, bool right_inclusive) override;

  RC sync() override;

private:
  /**
   * @brief 按索引列顺序，把记录里的各列值拼成用户键
   * @param[out] key  长度至少 key_attr_length_
   * @details 某一列为 NULL 时填 0：非唯一索引把这样的行也编进索引（否则按索引前缀查会漏掉它），
   * 唯一索引不索引这样的行，见 should_skip_null()
   */
  void make_user_key(const char *record, char *key) const;

  /// 唯一索引不索引含 NULL 的行（MySQL 里 NULL 不参与唯一性），这样可空列上的唯一索引允许多个 NULL
  bool should_skip_null(const char *record) const;

  /// 键里某一列是否需要用 C 字符串长度（只有单列 CHARS 索引如此，见 BplusTreeScanner::fix_user_key）
  bool is_single_char_column() const
  {
    return field_metas_.size() == 1 && field_metas_[0].type() == AttrType::CHARS;
  }

private:
  bool             inited_ = false;
  Table           *table_  = nullptr;
  BplusTreeHandler index_handler_;
};

/**
 * @brief B+树索引扫描器
 * @ingroup Index
 */
class BplusTreeIndexScanner : public IndexScanner
{
public:
  BplusTreeIndexScanner(BplusTreeHandler &tree_handle);
  ~BplusTreeIndexScanner() noexcept override;

  RC next_entry(RID *rid) override;
  RC destroy() override;

  RC open(const char *left_key, int left_len, bool left_inclusive, const char *right_key, int right_len,
      bool right_inclusive);

private:
  BplusTreeScanner tree_scanner_;
};
