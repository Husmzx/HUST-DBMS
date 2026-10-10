
%{

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/log/log.h"
#include "common/lang/string.h"
#include "sql/parser/parse_defs.h"
#include "sql/parser/yacc_sql.hpp"
#include "sql/parser/lex_sql.h"
#include "sql/expr/expression.h"

using namespace std;

string token_name(const char *sql_string, YYLTYPE *llocp)
{
  return string(sql_string + llocp->first_column, llocp->last_column - llocp->first_column + 1);
}

int yyerror(YYLTYPE *llocp, const char *sql_string, ParsedSqlResult *sql_result, yyscan_t scanner, const char *msg)
{
  unique_ptr<ParsedSqlNode> error_sql_node = make_unique<ParsedSqlNode>(SCF_ERROR);
  error_sql_node->error.error_msg = msg;
  error_sql_node->error.line = llocp->first_line;
  error_sql_node->error.column = llocp->first_column;
  sql_result->add_sql_node(std::move(error_sql_node));
  return 0;
}

ArithmeticExpr *create_arithmetic_expression(ArithmeticExpr::Type type,
                                             Expression *left,
                                             Expression *right,
                                             const char *sql_string,
                                             YYLTYPE *llocp)
{
  ArithmeticExpr *expr = new ArithmeticExpr(type, left, right);
  expr->set_name(token_name(sql_string, llocp));
  return expr;
}

UnboundAggregateExpr *create_aggregate_expression(const char *aggregate_name,
                                           Expression *child,
                                           const char *sql_string,
                                           YYLTYPE *llocp)
{
  UnboundAggregateExpr *expr = new UnboundAggregateExpr(aggregate_name, child);
  expr->set_name(token_name(sql_string, llocp));
  return expr;
}

// `(select ...) op a` 等价于 `a 翻转(op) (select ...)`：子查询统一放比较的右边，后面只处理一种形状
CompOp flip_comp_op(CompOp comp)
{
  switch (comp) {
    case LESS_THAN: return GREAT_THAN;
    case GREAT_THAN: return LESS_THAN;
    case LESS_EQUAL: return GREAT_EQUAL;
    case GREAT_EQUAL: return LESS_EQUAL;
    default: return comp;  // = 和 <> 两边可以互换
  }
}

%}

%define api.pure full
%define parse.error verbose
/** 启用位置标识 **/
%locations
%lex-param { yyscan_t scanner }
/** 这些定义了在yyparse函数中的参数 **/
%parse-param { const char * sql_string }
%parse-param { ParsedSqlResult * sql_result }
%parse-param { void * scanner }

//标识tokens
%token  SEMICOLON
        BY
        CREATE
        DROP
        GROUP
        TABLE
        TABLES
        INDEX
        CALC
        SELECT
        DESC
        SHOW
        SYNC
        INSERT
        DELETE
        UPDATE
        LBRACE
        RBRACE
        COMMA
        TRX_BEGIN
        TRX_COMMIT
        TRX_ROLLBACK
        INT_T
        STRING_T
        FLOAT_T
        VECTOR_T
        DATE_T
        TEXT_T
        HELP
        EXIT
        DOT //QUOTE
        INTO
        VALUES
        FROM
        WHERE
        AND
        SET
        ON
        INNER
        JOIN
        LOAD
        DATA
        INFILE
        EXPLAIN
        STORAGE
        FORMAT
        PRIMARY
        KEY
        ANALYZE
        FIELDS
        TERMINATED
        ENCLOSED
        EQ
        LT
        GT
        LE
        GE
        NE
        NOT
        IN
        NULL_T
        NULLABLE
        IS
        UNIQUE
        ORDER
        ASC

/** union 中定义各种数据类型，真实生成的代码也是union类型，所以不能有非POD类型的数据 **/
%union {
  ParsedSqlNode *                            sql_node;
  ConditionSqlNode *                         condition;
  Value *                                    value;
  enum CompOp                                comp;
  RelAttrSqlNode *                           rel_attr;
  vector<AttrInfoSqlNode> *                  attr_infos;
  AttrInfoSqlNode *                          attr_info;
  Expression *                               expression;
  vector<unique_ptr<Expression>> *           expression_list;
  vector<Value> *                            value_list;
  vector<vector<Value>> *                    insert_rows;
  vector<OrderByItem> *                      order_by_list;
  OrderByItem *                              order_by_item;
  vector<ConditionSqlNode> *                 condition_list;
  vector<RelAttrSqlNode> *                   rel_attr_list;
  vector<string> *                           relation_list;
  vector<string> *                           key_list;
  JoinSqlNode *                              join_clause;
  vector<JoinSqlNode> *                      join_clause_list;
  char *                                     cstring;
  int                                        number;
  float                                      floats;
}

%destructor { delete $$; } <condition>
%destructor { delete $$; } <value>
%destructor { delete $$; } <rel_attr>
%destructor { delete $$; } <attr_infos>
%destructor { delete $$; } <expression>
%destructor { delete $$; } <expression_list>
%destructor { delete $$; } <value_list>
%destructor { delete $$; } <insert_rows>
%destructor { delete $$; } <order_by_list>
%destructor { delete $$; } <order_by_item>
%destructor { delete $$; } <condition_list>
// %destructor { delete $$; } <rel_attr_list>
%destructor { delete $$; } <relation_list>
%destructor { delete $$; } <key_list>
%destructor { delete $$; } <join_clause>
%destructor { delete $$; } <join_clause_list>

%token <number> NUMBER
%token <floats> FLOAT
%token <cstring> ID
%token <cstring> SSS
//非终结符

/** type 定义了各种解析后的结果输出的是什么类型。类型对应了 union 中的定义的成员变量名称 **/
%type <number>              type
%type <condition>           condition
%type <value>               value
%type <value>               unsigned_value
%type <number>              number
%type <cstring>             relation
%type <comp>                comp_op
%type <comp>                null_test
%type <number>              nullable_spec
%type <rel_attr>            rel_attr
%type <attr_infos>          attr_def_list
%type <attr_info>           attr_def
%type <value_list>          value_list
%type <insert_rows>          insert_row_list
%type <order_by_list>        order_by
%type <order_by_list>        order_item_list
%type <order_by_item>        order_item
%type <condition_list>      where
%type <condition_list>      on_clause
%type <condition_list>      condition_list
%type <cstring>             storage_format
%type <key_list>            primary_key
%type <key_list>            attr_list
%type <relation_list>       rel_list
%type <join_clause_list>    from_clause
%type <join_clause_list>    join_clause_list
%type <join_clause>         join_clause
%type <expression>          expression
%type <expression>          aggregate_expression
%type <expression_list>     expression_list
%type <expression_list>     group_by
%type <cstring>             fields_terminated_by
%type <cstring>             enclosed_by
%type <sql_node>            calc_stmt
%type <sql_node>            select_stmt
%type <sql_node>            insert_stmt
%type <sql_node>            update_stmt
%type <sql_node>            delete_stmt
%type <sql_node>            create_table_stmt
%type <sql_node>            drop_table_stmt
%type <sql_node>            analyze_table_stmt
%type <sql_node>            show_tables_stmt
%type <sql_node>            desc_table_stmt
%type <sql_node>            create_index_stmt
%type <sql_node>            drop_index_stmt
%type <sql_node>            sync_stmt
%type <sql_node>            begin_stmt
%type <sql_node>            commit_stmt
%type <sql_node>            rollback_stmt
%type <sql_node>            load_data_stmt
%type <sql_node>            explain_stmt
%type <sql_node>            set_variable_stmt
%type <sql_node>            help_stmt
%type <sql_node>            exit_stmt
%type <sql_node>            command_wrapper
// commands should be a list but I use a single command instead
%type <sql_node>            commands

%left '+' '-'
%left '*' '/'
%right UMINUS
%%

commands: command_wrapper opt_semicolon  //commands or sqls. parser starts here.
  {
    unique_ptr<ParsedSqlNode> sql_node = unique_ptr<ParsedSqlNode>($1);
    sql_result->add_sql_node(std::move(sql_node));
  }
  ;

command_wrapper:
    calc_stmt
  | select_stmt
  | insert_stmt
  | update_stmt
  | delete_stmt
  | create_table_stmt
  | drop_table_stmt
  | analyze_table_stmt
  | show_tables_stmt
  | desc_table_stmt
  | create_index_stmt
  | drop_index_stmt
  | sync_stmt
  | begin_stmt
  | commit_stmt
  | rollback_stmt
  | load_data_stmt
  | explain_stmt
  | set_variable_stmt
  | help_stmt
  | exit_stmt
    ;

exit_stmt:      
    EXIT {
      (void)yynerrs;  // 这么写为了消除yynerrs未使用的告警。如果你有更好的方法欢迎提PR
      $$ = new ParsedSqlNode(SCF_EXIT);
    };

help_stmt:
    HELP {
      $$ = new ParsedSqlNode(SCF_HELP);
    };

sync_stmt:
    SYNC {
      $$ = new ParsedSqlNode(SCF_SYNC);
    }
    ;

begin_stmt:
    TRX_BEGIN  {
      $$ = new ParsedSqlNode(SCF_BEGIN);
    }
    ;

commit_stmt:
    TRX_COMMIT {
      $$ = new ParsedSqlNode(SCF_COMMIT);
    }
    ;

rollback_stmt:
    TRX_ROLLBACK  {
      $$ = new ParsedSqlNode(SCF_ROLLBACK);
    }
    ;

drop_table_stmt:    /*drop table 语句的语法解析树*/
    DROP TABLE ID {
      $$ = new ParsedSqlNode(SCF_DROP_TABLE);
      $$->drop_table.relation_name = $3;
    };

analyze_table_stmt:  /* analyze table 语法的语法解析树*/
    ANALYZE TABLE ID {
      $$ = new ParsedSqlNode(SCF_ANALYZE_TABLE);
      $$->analyze_table.relation_name = $3;
    }
    ;

show_tables_stmt:
    SHOW TABLES {
      $$ = new ParsedSqlNode(SCF_SHOW_TABLES);
    }
    ;

desc_table_stmt:
    DESC ID  {
      $$ = new ParsedSqlNode(SCF_DESC_TABLE);
      $$->desc_table.relation_name = $2;
    }
    ;

create_index_stmt:    /*create index 语句的语法解析树*/
    CREATE INDEX ID ON ID LBRACE attr_list RBRACE
    {
      $$ = new ParsedSqlNode(SCF_CREATE_INDEX);
      CreateIndexSqlNode &create_index = $$->create_index;
      create_index.index_name = $3;
      create_index.relation_name = $5;
      create_index.attribute_names.swap(*$7);
      delete $7;
    }
    | CREATE UNIQUE INDEX ID ON ID LBRACE attr_list RBRACE
    {
      $$ = new ParsedSqlNode(SCF_CREATE_INDEX);
      CreateIndexSqlNode &create_index = $$->create_index;
      create_index.unique = true;
      create_index.index_name = $4;
      create_index.relation_name = $6;
      create_index.attribute_names.swap(*$8);
      delete $8;
    }
    ;

drop_index_stmt:      /*drop index 语句的语法解析树*/
    DROP INDEX ID ON ID
    {
      $$ = new ParsedSqlNode(SCF_DROP_INDEX);
      $$->drop_index.index_name = $3;
      $$->drop_index.relation_name = $5;
    }
    ;
create_table_stmt:    /*create table 语句的语法解析树*/
    CREATE TABLE ID LBRACE attr_def_list primary_key RBRACE storage_format
    {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      CreateTableSqlNode &create_table = $$->create_table;
      create_table.relation_name = $3;
      //free($3);

      create_table.attr_infos.swap(*$5);
      delete $5;

      if ($6 != nullptr) {
        create_table.primary_keys.swap(*$6);
        delete $6;
      }
      if ($8 != nullptr) {
        create_table.storage_format = $8;
      }
    }
    ;
    
attr_def_list:
    attr_def
    {
      $$ = new vector<AttrInfoSqlNode>;
      $$->emplace_back(*$1);
      delete $1;
    }
    | attr_def_list COMMA attr_def
    {
      $$ = $1;
      $$->emplace_back(*$3);
      delete $3;
    }
    ;
    
attr_def:
    ID type LBRACE number RBRACE nullable_spec
    {
      $$ = new AttrInfoSqlNode;
      $$->type = (AttrType)$2;
      $$->name = $1;
      $$->length = $4;
      $$->nullable = $6 != 0;
    }
    | ID type nullable_spec
    {
      $$ = new AttrInfoSqlNode;
      $$->type = (AttrType)$2;
      $$->name = $1;
      $$->length = 4;
      $$->nullable = $3 != 0;
    }
    | ID TEXT_T nullable_spec
    {
      // text 是固定 4096 字节的字符串类型，超出部分写入时截断（00-通用.md V3）。
      // 单独一条规则，避免走 `ID type nullable_spec` 被当成默认长度 4。
      $$ = new AttrInfoSqlNode;
      $$->type = AttrType::TEXTS;
      $$->name = $1;
      $$->length = 4096;
      $$->nullable = $3 != 0;
    }
    | ID NULLABLE
    {
      // 题目文档里的示例 `address nullable` 没有写类型，按 char 处理（char 不带长度时长度是 4，见 00-通用.md V9）
      $$ = new AttrInfoSqlNode;
      $$->type = AttrType::CHARS;
      $$->name = $1;
      $$->length = 4;
      $$->nullable = true;
    }
    ;
nullable_spec:
    /* empty */ { $$ = 0; }      // 默认不可空，与 MySQL 不同（00-通用.md V5）
    | NULLABLE  { $$ = 1; }
    | NULL_T    { $$ = 1; }
    | NOT NULL_T { $$ = 0; }
    ;
number:
    NUMBER {$$ = $1;}
    ;
type:
    INT_T      { $$ = static_cast<int>(AttrType::INTS); }
    | STRING_T { $$ = static_cast<int>(AttrType::CHARS); }
    | FLOAT_T  { $$ = static_cast<int>(AttrType::FLOATS); }
    | VECTOR_T { $$ = static_cast<int>(AttrType::VECTORS); }
    | DATE_T   { $$ = static_cast<int>(AttrType::DATES); }
    ;
primary_key:
    /* empty */
    {
      $$ = nullptr;
    }
    | COMMA PRIMARY KEY LBRACE attr_list RBRACE
    {
      $$ = $5;
    }
    ;

attr_list:
    ID {
      $$ = new vector<string>();
      $$->push_back($1);
    }
    | ID COMMA attr_list {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<string>;
      }

      $$->insert($$->begin(), $1);
    }
    ;

insert_stmt:        /*insert   语句的语法解析树*/
    INSERT INTO ID VALUES insert_row_list
    {
      $$ = new ParsedSqlNode(SCF_INSERT);
      $$->insertion.relation_name = $3;
      $$->insertion.rows.swap(*$5);
      delete $5;
    }
    ;
insert_row_list:
    LBRACE value_list RBRACE
    {
      $$ = new vector<vector<Value>>;
      $$->emplace_back(std::move(*$2));
      delete $2;
    }
    | insert_row_list COMMA LBRACE value_list RBRACE
    {
      $$ = $1;
      $$->emplace_back(std::move(*$4));
      delete $4;
    }
    ;

value_list:
    value
    {
      $$ = new vector<Value>;
      $$->emplace_back(*$1);
      delete $1;
    }
    | value_list COMMA value { 
      $$ = $1;
      $$->emplace_back(*$3);
      delete $3;
    }
    ;
value:
    unsigned_value {
      $$ = $1;
    }
    | '-' value {
      // 带负号的字面量，用在 insert / update / where 里。词法里的数字没有符号（否则 1-1 会被切成 1 和 -1），
      // 所以负号在这里处理；可以叠加（--5 等于 5，与 MySQL 一致），只能用于数字。
      // 表达式（select 列表、calc）里的负号是 expression 规则里的 UMINUS，用的是 unsigned_value，两者不会冲突。
      Value *v = $2;
      if (v->attr_type() == AttrType::INTS) {
        v->set_int((int)(0u - (unsigned)v->get_int()));  // 无符号运算，-2147483648 不会溢出
      } else if (v->attr_type() == AttrType::FLOATS) {
        float negated = -v->get_float();
        v->set_float(negated == 0.0f ? 0.0f : negated);  // MySQL 的 -0.0 是 DECIMAL，没有负零
      } else {
        delete v;  // YYERROR 不会销毁出错规则的右侧符号，这里自己释放
        yyerror(&@$, sql_string, sql_result, scanner, "the minus sign can only be applied to numbers");
        YYERROR;
      }
      $$ = v;
    }
    ;
unsigned_value:
    NUMBER {
      $$ = new Value((int)$1);
      @$ = @1;
    }
    |FLOAT {
      $$ = new Value((float)$1);
      @$ = @1;
    }
    |SSS {
      char *tmp = common::substr($1,1,strlen($1)-2);
      $$ = new Value(tmp);
      free(tmp);
    }
    |NULL_T {
      $$ = new Value(Value::null_value());
    }
    ;
storage_format:
    /* empty */
    {
      $$ = nullptr;
    }
    | STORAGE FORMAT EQ ID
    {
      $$ = $4;
    }
    ;
    
delete_stmt:    /*  delete 语句的语法解析树*/
    DELETE FROM ID where 
    {
      $$ = new ParsedSqlNode(SCF_DELETE);
      $$->deletion.relation_name = $3;
      if ($4 != nullptr) {
        $$->deletion.conditions.swap(*$4);
        delete $4;
      }
    }
    ;
update_stmt:      /*  update 语句的语法解析树*/
    UPDATE ID SET ID EQ value where 
    {
      $$ = new ParsedSqlNode(SCF_UPDATE);
      $$->update.relation_name = $2;
      $$->update.attribute_name = $4;
      $$->update.value = *$6;
      if ($7 != nullptr) {
        $$->update.conditions.swap(*$7);
        delete $7;
      }
    }
    ;
select_stmt:        /*  select 语句的语法解析树*/
    SELECT expression_list FROM from_clause where group_by order_by
    {
      $$ = new ParsedSqlNode(SCF_SELECT);
      if ($2 != nullptr) {
        $$->selection.expressions.swap(*$2);
        delete $2;
      }

      // from 子句里的表按 from/join 书写顺序依次加入；join 的 on 条件并进 conditions（内连接下等价于 where）
      if ($4 != nullptr) {
        for (JoinSqlNode &item : *$4) {
          $$->selection.relations.push_back(item.relation_name);
          for (ConditionSqlNode &condition : item.conditions) {
            $$->selection.conditions.push_back(condition);
          }
        }
        delete $4;
      }

      if ($5 != nullptr) {
        for (ConditionSqlNode &condition : *$5) {
          $$->selection.conditions.push_back(condition);
        }
        delete $5;
      }

      if ($6 != nullptr) {
        $$->selection.group_by.swap(*$6);
        delete $6;
      }

      if ($7 != nullptr) {
        $$->selection.order_by.swap(*$7);
        delete $7;
      }
    }
    ;
calc_stmt:
    CALC expression_list
    {
      $$ = new ParsedSqlNode(SCF_CALC);
      $$->calc.expressions.swap(*$2);
      delete $2;
    }
    ;

expression_list:
    expression
    {
      $$ = new vector<unique_ptr<Expression>>;
      $$->emplace_back($1);
    }
    | expression COMMA expression_list
    {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<unique_ptr<Expression>>;
      }
      $$->emplace($$->begin(), $1);
    }
    ;
expression:
    expression '+' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::ADD, $1, $3, sql_string, &@$);
    }
    | expression '-' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::SUB, $1, $3, sql_string, &@$);
    }
    | expression '*' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::MUL, $1, $3, sql_string, &@$);
    }
    | expression '/' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::DIV, $1, $3, sql_string, &@$);
    }
    | LBRACE expression RBRACE {
      if ($2->type() == ExprType::STAR) {
        // MySQL 不接受 (*)；不拦住的话 select (*), id 会被当成 select *, id
        delete $2;  // YYERROR 不会销毁出错规则的右侧符号，这里自己释放
        yyerror(&@$, sql_string, sql_result, scanner, "'*' cannot be put in parentheses");
        YYERROR;
      }
      $$ = $2;
      $$->set_name(token_name(sql_string, &@$));
    }
    | '-' expression %prec UMINUS {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::NEGATIVE, $2, nullptr, sql_string, &@$);
    }
    | '*' {
      $$ = new StarExpr();
    }
    | ID DOT '*' {
      // t.*：带表名的星号，展开成这张表的全部列。ID 的内存由词法器统一释放，StarExpr 自己拷贝表名
      $$ = new StarExpr($1);
    }
    | unsigned_value {
      $$ = new ValueExpr(*$1);
      $$->set_name(token_name(sql_string, &@$));
      delete $1;
    }
    | rel_attr {
      RelAttrSqlNode *node = $1;
      $$ = new UnboundFieldExpr(node->relation_name, node->attribute_name);
      $$->set_name(token_name(sql_string, &@$));
      delete $1;
    }
    | aggregate_expression {
      $$ = $1;
    }
    ;

aggregate_expression:
    ID LBRACE expression RBRACE {
      $$ = create_aggregate_expression($1, $3, sql_string, &@$);
    }
    ;

rel_attr:
    ID {
      $$ = new RelAttrSqlNode;
      $$->attribute_name = $1;
    }
    | ID DOT ID {
      $$ = new RelAttrSqlNode;
      $$->relation_name  = $1;
      $$->attribute_name = $3;
    }
    ;

relation:
    ID {
      $$ = $1;
    }
    ;
rel_list:
    relation {
      $$ = new vector<string>();
      $$->push_back($1);
    }
    | relation COMMA rel_list {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<string>;
      }

      $$->insert($$->begin(), $1);
    }
    ;

// from 子句：逗号列表，后面可选地跟一串 join。每一项都是 (表名, on 条件) 的形式，
// 逗号列表里的表 on 条件为空。join 的 on 条件内连接下等价于 where，交给 select_stmt 并进 conditions。
from_clause:
    rel_list {
      $$ = new vector<JoinSqlNode>();
      if ($1 != nullptr) {
        for (string &name : *$1) {
          JoinSqlNode item;
          item.relation_name = name;
          $$->emplace_back(std::move(item));
        }
        delete $1;
      }
    }
    | rel_list join_clause_list {
      $$ = new vector<JoinSqlNode>();
      if ($1 != nullptr) {
        for (string &name : *$1) {
          JoinSqlNode item;
          item.relation_name = name;
          $$->emplace_back(std::move(item));
        }
        delete $1;
      }
      if ($2 != nullptr) {
        for (JoinSqlNode &item : *$2) {
          $$->emplace_back(std::move(item));
        }
        delete $2;
      }
    }
    ;

join_clause_list:
    join_clause {
      $$ = new vector<JoinSqlNode>();
      if ($1 != nullptr) {
        $$->emplace_back(std::move(*$1));
        delete $1;
      }
    }
    | join_clause_list join_clause {
      $$ = $1;
      if ($$ == nullptr) {
        $$ = new vector<JoinSqlNode>();
      }
      if ($2 != nullptr) {
        $$->emplace_back(std::move(*$2));
        delete $2;
      }
    }
    ;

join_clause:
    INNER JOIN relation on_clause {
      $$ = new JoinSqlNode;
      if ($3 != nullptr) {
        $$->relation_name = $3;
      }
      if ($4 != nullptr) {
        $$->conditions.swap(*$4);
        delete $4;
      }
    }
    | JOIN relation on_clause {
      $$ = new JoinSqlNode;
      if ($2 != nullptr) {
        $$->relation_name = $2;
      }
      if ($3 != nullptr) {
        $$->conditions.swap(*$3);
        delete $3;
      }
    }
    ;

// ON 子句可省略：`t1 inner join t2` 等价于笛卡尔积（与 MySQL 一致）
on_clause:
    /* empty */ {
      $$ = nullptr;
    }
    | ON condition_list {
      $$ = $2;
    }
    ;

where:
    /* empty */
    {
      $$ = nullptr;
    }
    | WHERE condition_list {
      $$ = $2;  
    }
    ;
condition_list:
    condition {
      $$ = new vector<ConditionSqlNode>;
      $$->emplace_back(*$1);
      delete $1;
    }
    | condition AND condition_list {
      $$ = $3;
      $$->emplace_back(*$1);
      delete $1;
    }
    ;
condition:
    rel_attr comp_op value
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr = 1;
      $$->left_attr = *$1;
      $$->right_is_attr = 0;
      $$->right_value = *$3;
      $$->comp = $2;

      delete $1;
      delete $3;
    }
    | value comp_op value 
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr = 0;
      $$->left_value = *$1;
      $$->right_is_attr = 0;
      $$->right_value = *$3;
      $$->comp = $2;

      delete $1;
      delete $3;
    }
    | rel_attr comp_op rel_attr
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr = 1;
      $$->left_attr = *$1;
      $$->right_is_attr = 1;
      $$->right_attr = *$3;
      $$->comp = $2;

      delete $1;
      delete $3;
    }
    | value comp_op rel_attr
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr = 0;
      $$->left_value = *$1;
      $$->right_is_attr = 1;
      $$->right_attr = *$3;
      $$->comp = $2;

      delete $1;
      delete $3;
    }
    | rel_attr IS null_test
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr = 1;
      $$->left_attr = *$1;
      $$->right_is_attr = 0;
      $$->right_value = Value::null_value();  // 占位，is [not] null 只看左边
      $$->comp = $3;

      delete $1;
    }
    | value IS null_test
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr = 0;
      $$->left_value = *$1;
      $$->right_is_attr = 0;
      $$->right_value = Value::null_value();
      $$->comp = $3;

      delete $1;
    }
    // 子查询：where a in (select ...) / not in / a op (select ...) / (select ...) op a
    | rel_attr IN LBRACE select_stmt RBRACE
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 1;
      $$->left_attr     = *$1;
      $$->right_is_attr = 0;
      $$->comp          = EQUAL_TO;
      $$->is_in         = true;
      $$->sub_query     = make_shared<SelectSqlNode>(std::move($4->selection));

      delete $1;
      delete $4;
    }
    | rel_attr NOT IN LBRACE select_stmt RBRACE
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 1;
      $$->left_attr     = *$1;
      $$->right_is_attr = 0;
      $$->comp          = NOT_EQUAL;
      $$->is_in         = true;
      $$->sub_query     = make_shared<SelectSqlNode>(std::move($5->selection));

      delete $1;
      delete $5;
    }
    | rel_attr comp_op LBRACE select_stmt RBRACE
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr       = 1;
      $$->left_attr          = *$1;
      $$->right_is_attr      = 0;
      $$->right_is_sub_query = true;
      $$->comp               = $2;
      $$->sub_query          = make_shared<SelectSqlNode>(std::move($4->selection));

      delete $1;
      delete $4;
    }
    | LBRACE select_stmt RBRACE comp_op rel_attr
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr      = 1;
      $$->left_attr         = *$5;
      $$->right_is_attr     = 0;
      $$->right_is_sub_query = true;
      $$->comp              = flip_comp_op($4);
      $$->sub_query         = make_shared<SelectSqlNode>(std::move($2->selection));

      delete $2;
      delete $5;
    }
    ;

null_test:
      NULL_T     { $$ = IS_NULL; }
    | NOT NULL_T { $$ = IS_NOT_NULL; }
    ;

comp_op:
      EQ { $$ = EQUAL_TO; }
    | LT { $$ = LESS_THAN; }
    | GT { $$ = GREAT_THAN; }
    | LE { $$ = LESS_EQUAL; }
    | GE { $$ = GREAT_EQUAL; }
    | NE { $$ = NOT_EQUAL; }
    ;

// your code here
group_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | GROUP BY expression_list
    {
      // group by 的表达式范围与select查询值的表达式范围是不同的，比如group by不支持 *
      // 但是这里没有处理。
      $$ = $3;
    }
    ;
order_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | ORDER BY order_item_list
    {
      $$ = $3;
    }
    ;
order_item_list:
    order_item
    {
      $$ = new vector<OrderByItem>;
      $$->emplace_back(std::move(*$1));
      delete $1;
    }
    | order_item_list COMMA order_item
    {
      $$ = $1;
      $$->emplace_back(std::move(*$3));
      delete $3;
    }
    ;
order_item:
    rel_attr
    {
      $$ = new OrderByItem;
      $$->attr = *$1;
      $$->ascending = true;
      delete $1;
    }
    | rel_attr ASC
    {
      $$ = new OrderByItem;
      $$->attr = *$1;
      $$->ascending = true;
      delete $1;
    }
    | rel_attr DESC
    {
      $$ = new OrderByItem;
      $$->attr = *$1;
      $$->ascending = false;
      delete $1;
    }
    ;
load_data_stmt:
    LOAD DATA INFILE SSS INTO TABLE ID fields_terminated_by enclosed_by
    {
      char *tmp_file_name = common::substr($4, 1, strlen($4) - 2);
      
      $$ = new ParsedSqlNode(SCF_LOAD_DATA);
      $$->load_data.relation_name = $7;
      $$->load_data.file_name = tmp_file_name;
      if ($8 != nullptr) {
        char *tmp = common::substr($8,1,strlen($8)-2);
        $$->load_data.terminated = $8;
        free(tmp);
      }
      if ($9 != nullptr) {
        char *tmp = common::substr($9,1,strlen($9)-2);
        $$->load_data.enclosed = $9;
        free(tmp);
      }
      free(tmp_file_name);
    }
    ;

fields_terminated_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | FIELDS TERMINATED BY SSS
    {
      $$ = $4;
    };

enclosed_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | ENCLOSED BY SSS
    {
      $$ = $3;
    };

explain_stmt:
    EXPLAIN command_wrapper
    {
      $$ = new ParsedSqlNode(SCF_EXPLAIN);
      $$->explain.sql_node = unique_ptr<ParsedSqlNode>($2);
    }
    ;

set_variable_stmt:
    SET ID EQ value
    {
      $$ = new ParsedSqlNode(SCF_SET_VARIABLE);
      $$->set_variable.name  = $2;
      $$->set_variable.value = *$4;
      delete $4;
    }
    ;

opt_semicolon: /*empty*/
    | SEMICOLON
    ;
%%
//_____________________________________________________________________
extern void scan_string(const char *str, yyscan_t scanner);

int sql_parse(const char *s, ParsedSqlResult *sql_result) {
  yyscan_t scanner;
  std::vector<char *> allocated_strings;
  yylex_init_extra(static_cast<void*>(&allocated_strings),&scanner);
  scan_string(s, scanner);
  int result = yyparse(s, sql_result, scanner);

  for (char *ptr : allocated_strings) {
    free(ptr);
  }
  allocated_strings.clear();

  yylex_destroy(scanner);
  return result;
}