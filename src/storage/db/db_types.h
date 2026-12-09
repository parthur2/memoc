// storage/db/db_types.h —— db 层基础数据类型：Param / RawRow / SqlOp / OpPriority
// 不绑定业务字段；model 层负责 RawRow → entity 转换。
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace agent::storage::db {

// 批量写优先级：数值越大越重要。队列满时按优先级丢低优先级任务。
enum class OpPriority : int { Think = 0, Other = 1, Mcp = 2, Tool = 3, Content = 4 };

// 参数值（替代散落的 string/long long/double 三选一）。
// 静态工厂方法 t(n/f) 直接构造；Param 不可变，避免误用。
struct Param {
    bool        is_text = true;
    std::string text;
    long long   num = 0;
    double      real = 0.0;
    bool        is_real = false;

    static Param t(std::string v);
    static Param n(long long v);
    static Param f(double v);
};

// 单行结果（列名 → 值）。两个 std::vector 而非 std::map，
// 保证 db 层无固定 map 定义；RawRow::get/has/index 提供简单列名查找。
struct RawRow {
    std::vector<std::string> names;
    std::vector<std::string> values;

    std::string get(const std::string& col) const;
    bool has(const std::string& col) const;
    int  index(const std::string& col) const;
};

// 一条待写入的批量操作（stmt + 参数绑定）。
// batch_writer.cpp 按名字查语句表，避免业务层写裸 SQL。
struct SqlOp {
    OpPriority         prio = OpPriority::Other;
    std::string        stmt;
    std::vector<Param> params;
};

// ====== RawRow → 标量：db 层通用取列 ======
// db 层只认「列名 → 字符串」这一种事实转换，不懂业务字段语义；
// 「这列是整数还是文本」由调用方（model 层）按列的口径指定。
// 放在 db 层而不是上层：model 层的读模型（跨表 SQL 拼装）与
// midware 的适配层共用同一套取列口径，避免两处各写一份而漂移。
long long   rowInt64(const RawRow& r, const std::string& col, long long def = 0);
int         rowInt(const RawRow& r, const std::string& col, int def = 0);
std::string rowStr(const RawRow& r, const std::string& col, const std::string& def = "");

}  // namespace agent::storage::db