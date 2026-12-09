// storage/db/db_types.cpp —— Param / RawRow 静态工厂与查找方法实现
#include "storage/db/db_types.h"

#include <cstdlib>
#include <utility>

namespace agent::storage::db {

Param Param::t(std::string v) {
    Param p;
    p.is_text = true;
    p.text = std::move(v);
    return p;
}

Param Param::n(long long v) {
    Param p;
    p.is_text = false;
    p.num = v;
    return p;
}

Param Param::f(double v) {
    Param p;
    p.is_text = false;
    p.is_real = true;
    p.real = v;
    return p;
}

int RawRow::index(const std::string& col) const {
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] == col) return (int)i;
    }
    return -1;
}

bool RawRow::has(const std::string& col) const {
    return index(col) >= 0;
}

std::string RawRow::get(const std::string& col) const {
    int i = index(col);
    if (i < 0 || i >= (int)values.size()) return {};
    return values[(size_t)i];
}

long long rowInt64(const RawRow& r, const std::string& col, long long def) {
    if (!r.has(col)) return def;
    return std::atoll(r.get(col).c_str());
}

int rowInt(const RawRow& r, const std::string& col, int def) {
    if (!r.has(col)) return def;
    return std::atoi(r.get(col).c_str());
}

std::string rowStr(const RawRow& r, const std::string& col, const std::string& def) {
    if (!r.has(col)) return def;
    return r.get(col);
}

}  // namespace agent::storage::db