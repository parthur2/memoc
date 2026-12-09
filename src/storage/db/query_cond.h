// storage/db/query_cond.h —— 查询条件结构族：调用方构造，db 自己拼 SQL
// 不含"业务字段常量"；field/order/table 全部 std::string，db 层不感知具体业务。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::db {

// WHERE 子项（field OP values）。Op 是原子操作枚举，无业务语义。
struct WhereItem {
    enum class Op { Eq, Ne, Lt, Le, Gt, Ge, In, NotIn, Like, NotLike, IsNull, IsNotNull };

    std::string         field;
    Op                  op = Op::Eq;
    std::vector<Param>  values;
};

// ORDER BY 子项。
struct OrderItem {
    std::string field;
    bool        asc = true;
};

// JOIN 子项（type: "INNER"/"LEFT"/"RIGHT"/"FULL"）。on 是 [(左表列, 右表列)]。
struct JoinItem {
    std::string                                          type;
    std::string                                          table;
    std::string                                          alias;
    std::vector<std::pair<std::string, std::string>>     on;
};

// SELECT 查询条件。Db::query(QueryCond) 内部拼 SQL 并执行。
struct QueryCond {
    std::string          table;
    std::string          alias;
    std::string          fields = "*";
    std::vector<JoinItem> joins;
    std::vector<WhereItem> wheres;
    std::vector<OrderItem> orders;
    std::string          group_by;
    std::string          having;
    int                  limit = 0;
    int                  offset = 0;
};

// INSERT 规格：多行 VALUES。rows[i] 长度必须等于 columns 长度。
struct InsertSpec {
    std::string                       table;
    std::vector<std::string>          columns;
    std::vector<std::vector<Param>>   rows;
};

// UPDATE 规格：SET 子句 + WHERE 子句。
struct UpdateSpec {
    std::string                                                       table;
    std::vector<std::pair<std::string, std::vector<Param>>>           sets;
    std::vector<WhereItem>                                            wheres;
};

// DELETE 规格：WHERE 子句。
struct DeleteSpec {
    std::string                table;
    std::vector<WhereItem>     wheres;
};

}  // namespace agent::storage::db