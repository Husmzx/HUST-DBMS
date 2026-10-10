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
// Created by Wangyunlai on 2022/07/05.
//

#pragma once

#include "common/lang/string.h"
#include "common/lang/memory.h"
#include "common/lang/unordered_set.h"
#include "common/value.h"
#include "storage/field/field.h"
#include "sql/expr/aggregator.h"
#include "storage/common/chunk.h"

class Tuple;
class Session;
class SelectStmt;
class SelectSqlNode;

/**
 * @defgroup Expression
 * @brief 表达式
 */

/**
 * @brief 表达式类型
 * @ingroup Expression
 */
enum class ExprType
{
  NONE,
  STAR,                 ///< 星号，表示所有字段
  UNBOUND_FIELD,        ///< 未绑定的字段，需要在resolver阶段解析为FieldExpr
  UNBOUND_AGGREGATION,  ///< 未绑定的聚合函数，需要在resolver阶段解析为AggregateExpr

  FIELD,        ///< 字段。在实际执行时，根据行数据内容提取对应字段的值
  VALUE,        ///< 常量值
  CAST,         ///< 需要做类型转换的表达式
  COMPARISON,   ///< 需要做比较的表达式
  CONJUNCTION,  ///< 多个表达式使用同一种关系(AND或OR)来联结
  ARITHMETIC,   ///< 算术运算
  AGGREGATION,  ///< 聚合运算
  UNBOUND_SUB_QUERY,  ///< 括号里的子查询，还没绑定成 SelectStmt（绑定时才知道查哪张表）
  SUB_QUERY,    ///< 子查询
  OUTER_FIELD,  ///< 外层查询的列（相关子查询里引用父查询的列时才出现）
};

/**
 * @brief 表达式的抽象描述
 * @ingroup Expression
 * @details 在SQL的元素中，任何需要得出值的元素都可以使用表达式来描述
 * 比如获取某个字段的值、比较运算、类型转换
 * 当然还有一些当前没有实现的表达式，比如算术运算。
 *
 * 通常表达式的值，是在真实的算子运算过程中，拿到具体的tuple后
 * 才能计算出来真实的值。但是有些表达式可能就表示某一个固定的
 * 值，比如ValueExpr。
 *
 * TODO 区分unbound和bound的表达式
 */
class Expression
{
public:
  Expression() = default;

  virtual ~Expression() = default;

  /**
   * @brief 复制表达式
   */
  virtual unique_ptr<Expression> copy() const = 0;

  /**
   * @brief 判断两个表达式是否相等
   */
  virtual bool equal(const Expression &other) const { return false; }
  /**
   * @brief 根据具体的tuple，来计算当前表达式的值。tuple有可能是一个具体某个表的行数据
   */
  virtual RC get_value(const Tuple &tuple, Value &value) const = 0;

  /**
   * @brief 在没有实际运行的情况下，也就是无法获取tuple的情况下，尝试获取表达式的值
   * @details 有些表达式的值是固定的，比如ValueExpr，这种情况下可以直接获取值
   */
  virtual RC try_get_value(Value &value) const { return RC::UNIMPLEMENTED; }

  /**
   * @brief 从 `chunk` 中获取表达式的计算结果 `column`
   */
  virtual RC get_column(Chunk &chunk, Column &column) { return RC::UNIMPLEMENTED; }

  /**
   * @brief 表达式的类型
   * 可以根据表达式类型来转换为具体的子类
   */
  virtual ExprType type() const = 0;

  /**
   * @brief 表达式值的类型
   * @details 一个表达式运算出结果后，只有一个值
   */
  virtual AttrType value_type() const = 0;

  /**
   * @brief 表达式值的长度
   */
  virtual int value_length() const { return -1; }

  /**
   * @brief 表达式的名字，比如是字段名称，或者用户在执行SQL语句时输入的内容
   */
  virtual const char *name() const { return name_.c_str(); }
  virtual void        set_name(string name) { name_ = name; }

  /**
   * @brief 表达式在下层算子返回的 chunk 中的位置
   */
  virtual int  pos() const { return pos_; }
  virtual void set_pos(int pos) { pos_ = pos; }

  /**
   * @brief 用于 ComparisonExpr 获得比较结果 `select`。
   */
  virtual RC eval(Chunk &chunk, vector<uint8_t> &select) { return RC::UNIMPLEMENTED; }

protected:
  /**
   * @brief 表达式在下层算子返回的 chunk 中的位置
   * @details 当 pos_ = -1 时表示下层算子没有在返回的 chunk 中计算出该表达式的计算结果，
   * 当 pos_ >= 0时表示在下层算子中已经计算出该表达式的值（比如聚合表达式），且该表达式对应的结果位于
   * chunk 中 下标为 pos_ 的列中。
   */
  int pos_ = -1;

private:
  string name_;
};

class StarExpr : public Expression
{
public:
  StarExpr() : table_name_() {}
  StarExpr(const char *table_name) : table_name_(table_name) {}
  virtual ~StarExpr() = default;

  unique_ptr<Expression> copy() const override { return make_unique<StarExpr>(table_name_.c_str()); }

  ExprType type() const override { return ExprType::STAR; }
  AttrType value_type() const override { return AttrType::UNDEFINED; }

  RC get_value(const Tuple &tuple, Value &value) const override { return RC::UNIMPLEMENTED; }  // 不需要实现

  const char *table_name() const { return table_name_.c_str(); }

private:
  string table_name_;
};

class UnboundFieldExpr : public Expression
{
public:
  UnboundFieldExpr(const string &table_name, const string &field_name)
      : table_name_(table_name), field_name_(field_name)
  {}

  virtual ~UnboundFieldExpr() = default;

  unique_ptr<Expression> copy() const override { return make_unique<UnboundFieldExpr>(table_name_, field_name_); }

  ExprType type() const override { return ExprType::UNBOUND_FIELD; }
  AttrType value_type() const override { return AttrType::UNDEFINED; }

  RC get_value(const Tuple &tuple, Value &value) const override { return RC::INTERNAL; }

  const char *table_name() const { return table_name_.c_str(); }
  const char *field_name() const { return field_name_.c_str(); }

private:
  string table_name_;
  string field_name_;
};

/**
 * @brief 字段表达式
 * @ingroup Expression
 */
class FieldExpr : public Expression
{
public:
  FieldExpr() = default;
  FieldExpr(const Table *table, const FieldMeta *field) : field_(table, field) {}
  FieldExpr(const Field &field) : field_(field) {}

  virtual ~FieldExpr() = default;

  bool equal(const Expression &other) const override;

  unique_ptr<Expression> copy() const override { return make_unique<FieldExpr>(field_); }

  ExprType type() const override { return ExprType::FIELD; }
  AttrType value_type() const override { return field_.attr_type(); }
  int      value_length() const override { return field_.meta()->len(); }

  Field &field() { return field_; }

  const Field &field() const { return field_; }

  const char *table_name() const { return field_.table_name(); }
  const char *field_name() const { return field_.field_name(); }

  RC get_column(Chunk &chunk, Column &column) override;

  RC get_value(const Tuple &tuple, Value &value) const override;

private:
  Field field_;
};

/**
 * @brief 常量值表达式
 * @ingroup Expression
 */
class ValueExpr : public Expression
{
public:
  ValueExpr() = default;
  explicit ValueExpr(const Value &value) : value_(value) {}

  virtual ~ValueExpr() = default;

  bool equal(const Expression &other) const override;

  unique_ptr<Expression> copy() const override { return make_unique<ValueExpr>(value_); }

  RC get_value(const Tuple &tuple, Value &value) const override;
  RC get_column(Chunk &chunk, Column &column) override;
  RC try_get_value(Value &value) const override
  {
    value = value_;
    return RC::SUCCESS;
  }

  ExprType type() const override { return ExprType::VALUE; }
  AttrType value_type() const override { return value_.attr_type(); }
  int      value_length() const override { return value_.length(); }

  void         get_value(Value &value) const { value = value_; }
  const Value &get_value() const { return value_; }

private:
  Value value_;
};

/**
 * @brief 类型转换表达式
 * @ingroup Expression
 */
class CastExpr : public Expression
{
public:
  CastExpr(unique_ptr<Expression> child, AttrType cast_type);
  virtual ~CastExpr();

  unique_ptr<Expression> copy() const override { return make_unique<CastExpr>(child_->copy(), cast_type_); }

  ExprType type() const override { return ExprType::CAST; }

  RC get_value(const Tuple &tuple, Value &value) const override;
  RC get_column(Chunk &chunk, Column &column) override;

  RC try_get_value(Value &value) const override;

  AttrType value_type() const override { return cast_type_; }

  unique_ptr<Expression> &child() { return child_; }

private:
  RC cast(const Value &value, Value &cast_value) const;

private:
  unique_ptr<Expression> child_;      ///< 从这个表达式转换
  AttrType               cast_type_;  ///< 想要转换成这个类型
};

/**
 * @brief 比较表达式
 * @ingroup Expression
 */
class ComparisonExpr : public Expression
{
public:
  ComparisonExpr(CompOp comp, unique_ptr<Expression> left, unique_ptr<Expression> right);
  virtual ~ComparisonExpr();

  ExprType type() const override { return ExprType::COMPARISON; }
  RC       get_value(const Tuple &tuple, Value &value) const override;
  AttrType value_type() const override { return AttrType::BOOLEANS; }
  CompOp   comp() const { return comp_; }

  unique_ptr<Expression> copy() const override
  {
    return make_unique<ComparisonExpr>(comp_, left_->copy(), right_->copy());
  }

  /**
   * @brief 根据 ComparisonExpr 获得 `select` 结果。
   * select 的长度与chunk 的行数相同，表示每一行在ComparisonExpr 计算后是否会被输出。
   */
  RC eval(Chunk &chunk, vector<uint8_t> &select) override;

  unique_ptr<Expression> &left() { return left_; }
  unique_ptr<Expression> &right() { return right_; }

  /**
   * 尝试在没有tuple的情况下获取当前表达式的值
   * 在优化的时候，可能会使用到
   */
  RC try_get_value(Value &value) const override;

  /**
   * compare the two tuple cells
   * @param value the result of comparison
   */
  RC compare_value(const Value &left, const Value &right, bool &value) const;

  template <typename T>
  RC compare_column(const Column &left, const Column &right, vector<uint8_t> &result) const;

private:
  CompOp                 comp_;
  unique_ptr<Expression> left_;
  unique_ptr<Expression> right_;
};

/**
 * @brief 联结表达式
 * @ingroup Expression
 * 多个表达式使用同一种关系(AND或OR)来联结
 * 当前miniob仅有AND操作
 */
class ConjunctionExpr : public Expression
{
public:
  enum class Type
  {
    AND,
    OR
  };

public:
  ConjunctionExpr(Type type, vector<unique_ptr<Expression>> &children);
  virtual ~ConjunctionExpr() = default;

  unique_ptr<Expression> copy() const override
  {
    vector<unique_ptr<Expression>> children;
    for (auto &child : children_) {
      children.emplace_back(child->copy());
    }
    return make_unique<ConjunctionExpr>(conjunction_type_, children);
  }

  ExprType type() const override { return ExprType::CONJUNCTION; }
  AttrType value_type() const override { return AttrType::BOOLEANS; }
  RC       get_value(const Tuple &tuple, Value &value) const override;

  Type conjunction_type() const { return conjunction_type_; }

  vector<unique_ptr<Expression>> &children() { return children_; }

private:
  Type                           conjunction_type_;
  vector<unique_ptr<Expression>> children_;
};

/**
 * @brief 算术表达式
 * @ingroup Expression
 */
class ArithmeticExpr : public Expression
{
public:
  enum class Type
  {
    ADD,
    SUB,
    MUL,
    DIV,
    NEGATIVE,
  };

public:
  ArithmeticExpr(Type type, Expression *left, Expression *right);
  ArithmeticExpr(Type type, unique_ptr<Expression> left, unique_ptr<Expression> right);
  virtual ~ArithmeticExpr() = default;

  unique_ptr<Expression> copy() const override
  {
    unique_ptr<ArithmeticExpr> copied;
    if (right_) {
      copied = make_unique<ArithmeticExpr>(arithmetic_type_, left_->copy(), right_->copy());
    } else {
      copied = make_unique<ArithmeticExpr>(arithmetic_type_, left_->copy(), nullptr);
    }
    copied->set_null_on_div_by_zero(null_on_div_by_zero_);
    return copied;
  }

  /**
   * @brief SQL 查询表达式里除零得 NULL（题面"运算出现异常按 NULL"、MySQL 同）。
   * @details `calc` 是 miniob 自己的历史语句，它的期望值是 float 最大值（`basic.result` 记的就是它），
   * 所以这个开关默认关，由 ExpressionBinder 在绑定 SQL 表达式时打开。
   */
  void set_null_on_div_by_zero(bool enabled) { null_on_div_by_zero_ = enabled; }
  bool null_on_div_by_zero() const { return null_on_div_by_zero_; }

  bool     equal(const Expression &other) const override;
  ExprType type() const override { return ExprType::ARITHMETIC; }

  AttrType value_type() const override;
  int value_length() const override { return std::max(left_->value_length(), right_ ? right_->value_length() : 0); };

  RC get_value(const Tuple &tuple, Value &value) const override;

  RC get_column(Chunk &chunk, Column &column) override;

  RC try_get_value(Value &value) const override;

  Type arithmetic_type() const { return arithmetic_type_; }

  unique_ptr<Expression> &left() { return left_; }
  unique_ptr<Expression> &right() { return right_; }

private:
  RC calc_value(const Value &left_value, const Value &right_value, Value &value) const;

  RC calc_column(const Column &left_column, const Column &right_column, Column &column) const;

  template <bool LEFT_CONSTANT, bool RIGHT_CONSTANT>
  RC execute_calc(const Column &left, const Column &right, Column &result, Type type, AttrType attr_type) const;

private:
  Type                   arithmetic_type_;
  unique_ptr<Expression> left_;
  unique_ptr<Expression> right_;
  bool                   null_on_div_by_zero_ = false;
};

class UnboundAggregateExpr : public Expression
{
public:
  UnboundAggregateExpr(const char *aggregate_name, Expression *child);
  UnboundAggregateExpr(const char *aggregate_name, unique_ptr<Expression> child);
  virtual ~UnboundAggregateExpr() = default;

  ExprType type() const override { return ExprType::UNBOUND_AGGREGATION; }

  unique_ptr<Expression> copy() const override
  {
    return make_unique<UnboundAggregateExpr>(aggregate_name_.c_str(), child_->copy());
  }

  const char *aggregate_name() const { return aggregate_name_.c_str(); }

  unique_ptr<Expression> &child() { return child_; }

  RC       get_value(const Tuple &tuple, Value &value) const override { return RC::INTERNAL; }
  AttrType value_type() const override { return child_->value_type(); }

private:
  string                 aggregate_name_;
  unique_ptr<Expression> child_;
};

class AggregateExpr : public Expression
{
public:
  enum class Type
  {
    COUNT,
    SUM,
    AVG,
    MAX,
    MIN,
  };

public:
  AggregateExpr(Type type, Expression *child);
  AggregateExpr(Type type, unique_ptr<Expression> child);
  virtual ~AggregateExpr() = default;

  bool equal(const Expression &other) const override;

  unique_ptr<Expression> copy() const override { return make_unique<AggregateExpr>(aggregate_type_, child_->copy()); }

  ExprType type() const override { return ExprType::AGGREGATION; }

  AttrType value_type() const override
  {
    if (aggregate_type_ == Type::COUNT) {
      return AttrType::INTS;
    } else if (aggregate_type_ == Type::AVG) {
      return AttrType::FLOATS;
    } else {
      return child_->value_type();
    }
  }
  int value_length() const override
  {
    if (aggregate_type_ == Type::COUNT) {
      return sizeof(int);
    } else if (aggregate_type_ == Type::AVG) {
      return sizeof(float);
    } else {
      return child_->value_length();
    }
  }

  RC get_value(const Tuple &tuple, Value &value) const override;

  RC get_column(Chunk &chunk, Column &column) override;

  Type aggregate_type() const { return aggregate_type_; }

  unique_ptr<Expression> &child() { return child_; }

  const unique_ptr<Expression> &child() const { return child_; }

  unique_ptr<Aggregator> create_aggregator() const;

public:
  static RC type_from_string(const char *type_str, Type &type);

private:
  Type                   aggregate_type_;
  unique_ptr<Expression> child_;
};

/**
 * @brief 子查询表达式
 * @ingroup Expression
 * @details 简单子查询（不引用外层的列），所以可以先把子查询整体算完再跑外层：
 * - SCALAR：子查询返回一列，拿它的值当普通值参与比较。0 行 -> NULL；多行 -> 报错（与 MySQL 一致）。
 * - IN / NOT_IN：左操作数在（不在）子查询的结果集合里；NULL 的规则见 00-通用.md V4。
 * 结果由 execute() 一次算好放在 result_ 里；copy() 出来的副本共享同一份结果。
 */
/**
 * @brief 括号里的子查询，例如 where a > (select max(b) from t2)。
 * @details 解析期只能拿到语法树；绑定时（有 db 与表上下文）才解析成 SelectStmt，换成 SubQueryExpr。
 */
class UnboundSubQueryExpr : public Expression
{
public:
  explicit UnboundSubQueryExpr(shared_ptr<SelectSqlNode> node) : node_(std::move(node)) {}

  // 析构在 .cpp 里定义：SelectSqlNode 在这里只有前置声明，shared_ptr 的析构需要完整类型
  virtual ~UnboundSubQueryExpr();

  unique_ptr<Expression> copy() const override { return make_unique<UnboundSubQueryExpr>(node_); }

  ExprType type() const override { return ExprType::UNBOUND_SUB_QUERY; }
  AttrType value_type() const override { return AttrType::UNDEFINED; }

  RC get_value(const Tuple &tuple, Value &value) const override { return RC::INTERNAL; }

  const shared_ptr<SelectSqlNode> &node() const { return node_; }

private:
  shared_ptr<SelectSqlNode> node_;
};

/**
 * @brief 一条语句里所有子查询共享的运行期状态
 * @details 相关子查询每扫到外层一行就要重算一次，重算时内层要能看见外层那一行。
 * 内层执行前，SubQueryExpr 把自己的外层元组压进 tuples；内层用到外层列时按层号取。
 * 层号从 0（最外层查询）开始，tuples[i] 就是第 i 层查询当前的那一行。
 */
struct SubQueryRuntime
{
  vector<const Tuple *> tuples;

  /// 内层要用的外层行还没准备好（计划阶段执行内层就是这种情形）：
  /// 这一次执行作废，改成取值的时候按行重算。
  bool outer_unavailable = false;
};

/**
 * @brief 相关子查询里对父查询某一列的引用，例如 `where csq_2.feat2 > csq_1.feat1` 里的 `csq_1.feat1`
 * @details 绑定期就知道是哪张表的哪一列（所以不用再查元数据），运行期从外层元组栈里取值。
 */
class OuterFieldExpr : public Expression
{
public:
  OuterFieldExpr(const Field &field, int depth, shared_ptr<SubQueryRuntime> runtime)
      : field_(field), depth_(depth), runtime_(std::move(runtime))
  {}

  virtual ~OuterFieldExpr() = default;

  bool equal(const Expression &other) const override;

  unique_ptr<Expression> copy() const override { return make_unique<OuterFieldExpr>(field_, depth_, runtime_); }

  ExprType type() const override { return ExprType::OUTER_FIELD; }
  AttrType value_type() const override { return field_.attr_type(); }
  int      value_length() const override { return field_.meta()->len(); }

  const Field &field() const { return field_; }
  int          depth() const { return depth_; }

  RC get_value(const Tuple &tuple, Value &value) const override;

private:
  Field                       field_;
  int                         depth_ = 0;  ///< 引用的是第几层查询（0 = 最外层）
  shared_ptr<SubQueryRuntime> runtime_;
};

class SubQueryExpr : public Expression
{
public:
  enum class Mode
  {
    SCALAR,
    IN,
    NOT_IN
  };

public:
  SubQueryExpr(shared_ptr<SelectStmt> select_stmt, Mode mode, unique_ptr<Expression> left = nullptr);
  virtual ~SubQueryExpr();

  unique_ptr<Expression> copy() const override;

  ExprType type() const override { return ExprType::SUB_QUERY; }
  AttrType value_type() const override { return value_type_; }

  RC get_value(const Tuple &tuple, Value &value) const override;

  Mode mode() const { return mode_; }

  unique_ptr<Expression> &left() { return left_; }

  /// 相关子查询（内层引用了父查询的列）：不能预先算、不能缓存，要按外层每一行重算
  bool correlated() const { return correlated_; }

  /// 绑定时记下它所在的那一层与外层元组栈（两者都由 BinderContext 一路传下来），
  /// 并在这里判定它是不是相关子查询（内层直接或间接引用了父查询的列）。
  void set_outer_context(int level, shared_ptr<SubQueryRuntime> runtime);

  /**
   * @brief 执行子查询并把结果缓存到表达式里。必须在 get_value 之前、用同一个 trx 调用一次。
   * @details 非相关子查询在这里一次算完；相关子查询这里只记下 session，改到 get_value 时按行重算。
   */
  RC execute(Session *session);

private:
  struct Result
  {
    bool          executed = false;
    RC            status   = RC::SUCCESS;
    vector<Value> values;
  };

  SubQueryExpr(shared_ptr<SelectStmt> select_stmt, Mode mode, unique_ptr<Expression> left, shared_ptr<Result> result);

  /// 真跑一次子查询，结果放进 result_->values（先清空）。相关子查询每外层行调一次。
  RC run(Session *session) const;

  /// 用 result_->values 算出这个表达式在该行上的值：SCALAR 取值，IN / NOT_IN 判成员资格
  RC value_of(const Tuple &tuple, Value &value) const;

  /// 相关子查询取值：把外层这一行压进栈、重算内层、再取值
  RC correlated_value(const Tuple &tuple, Value &value) const;

private:
  shared_ptr<SelectStmt>      select_stmt_;
  Mode                        mode_;
  AttrType                    value_type_ = AttrType::UNDEFINED;
  unique_ptr<Expression>      left_;    ///< IN / NOT_IN 的左操作数
  shared_ptr<Result>          result_;  ///< execute() 的结果，副本之间共享
  bool                        correlated_ = false;
  int                         level_      = 0;  ///< 本子查询在语法树里的层号（最外层查询是 0）
  shared_ptr<SubQueryRuntime> runtime_;         ///< 外层元组栈，同一条语句里共享
  Session                    *session_ = nullptr;  ///< execute() 时记下，相关子查询重算要用
};
