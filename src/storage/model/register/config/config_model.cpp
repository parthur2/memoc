// model/config/config_model.cpp —— ConfigModel 实现
#include "config/config_model.h"

#include <cstdlib>
#include <cstring>

#include "storage/db/infra/exec.h"
#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::ConfigRow;
using entity::CfgTable;

const char* ConfigModel::tableName_(CfgTable t) const {
    return t == CfgTable::Base ? "base_config" : "agent_config";
}

bool ConfigModel::ensureSchema(std::string* err) {
    auto& db = mgr_.registry();
    return db.execMulti(R"SQL(
        CREATE TABLE IF NOT EXISTS base_config (
          id INTEGER PRIMARY KEY AUTOINCREMENT,
          keypath TEXT NOT NULL,
          "desc" TEXT NOT NULL DEFAULT '',
          keyname TEXT NOT NULL,
          val TEXT NOT NULL DEFAULT '',
          createtime INTEGER NOT NULL,
          lastupdate INTEGER NOT NULL,
          UNIQUE(keypath, keyname));
        CREATE TABLE IF NOT EXISTS agent_config (
          id INTEGER PRIMARY KEY AUTOINCREMENT,
          keypath TEXT NOT NULL,
          "desc" TEXT NOT NULL DEFAULT '',
          keyname TEXT NOT NULL,
          val TEXT NOT NULL DEFAULT '',
          createtime INTEGER NOT NULL,
          lastupdate INTEGER NOT NULL,
          UNIQUE(keypath, keyname));
    )SQL", err);
}

bool ConfigModel::getRaw(CfgTable t, std::string_view keypath, std::string_view keyname,
                         std::string* out) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = tableName_(t);
    cond.fields = "val";
    cond.wheres.push_back({"keypath", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(keypath))}});
    cond.wheres.push_back({"keyname", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(keyname))}});
    cond.limit = 1;
    auto rows = db.query(cond);
    if (rows.empty()) return false;
    if (out) *out = rows[0].get("val");
    return true;
}

bool ConfigModel::setRaw(CfgTable t, std::string_view keypath, std::string_view keyname,
                         std::string_view val, std::string_view desc, std::string* err) {
    auto& db = mgr_.registry();
    std::string now = std::to_string(db::infra::nowMs());
    std::string sql = "INSERT INTO " + std::string(tableName_(t)) +
                      " (keypath, \"desc\", keyname, val, createtime, lastupdate) "
                      "VALUES(?1, ?2, ?3, ?4, ?5, ?5) "
                      "ON CONFLICT(keypath, keyname) DO UPDATE SET val=?4, lastupdate=?5";
    return db.execute(sql, {db::Param::t(std::string(keypath)),
                            db::Param::t(std::string(desc)),
                            db::Param::t(std::string(keyname)),
                            db::Param::t(std::string(val)),
                            db::Param::n(db::infra::nowMs())}, err) >= 0;
}

std::vector<ConfigRow> ConfigModel::listPrefix(CfgTable t, std::string_view prefix) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = tableName_(t);
    cond.fields = "*";
    if (!prefix.empty()) {
        cond.wheres.push_back({"keypath", db::WhereItem::Op::Like,
                               {db::Param::t(std::string(prefix) + "%")}});
    }
    cond.orders.push_back({"keypath", true});
    cond.orders.push_back({"keyname", true});
    auto rows = db.query(cond);
    std::vector<ConfigRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) out.push_back(ConfigRow::fromRawRow(r));
    return out;
}

bool ConfigModel::deleteRaw(CfgTable t, std::string_view keypath, std::string_view keyname,
                            std::string* err) {
    auto& db = mgr_.registry();
    db::DeleteSpec spec;
    spec.table = tableName_(t);
    spec.wheres.push_back({"keypath", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(keypath))}});
    spec.wheres.push_back({"keyname", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(keyname))}});
    return db.execute(spec, err) > 0;
}

bool ConfigModel::updateDesc(CfgTable t, std::string_view keypath, std::string_view keyname,
                             std::string_view desc, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = tableName_(t);
    spec.sets.push_back({"desc", {db::Param::t(std::string(desc))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"keypath", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(keypath))}});
    spec.wheres.push_back({"keyname", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(keyname))}});
    return db.execute(spec, err) > 0;
}

std::vector<ConfigRow> ConfigModel::listAll(CfgTable t) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = tableName_(t);
    cond.fields = "*";
    cond.orders.push_back({"keypath", true});
    cond.orders.push_back({"keyname", true});
    auto rows = db.query(cond);
    std::vector<ConfigRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) out.push_back(ConfigRow::fromRawRow(r));
    return out;
}

int ConfigModel::getInt(CfgTable t, const char* keypath, const char* keyname, int def,
                        entity::CfgDiag* diag, const char* label) {
    std::string val;
    if (!getRaw(t, keypath, keyname, &val)) return def;
    if (val.empty()) return def;
    char* end = nullptr;
    long v = std::strtol(val.c_str(), &end, 10);
    if (end == val.c_str() || *end != '\0') {
        if (diag) diag->invalid.push_back(label ? label : keyname);
        return def;
    }
    if (diag) diag->present.push_back(label ? label : keyname);
    return (int)v;
}

bool ConfigModel::getBool(CfgTable t, const char* keypath, const char* keyname, bool def,
                          entity::CfgDiag* diag, const char* label) {
    std::string val;
    if (!getRaw(t, keypath, keyname, &val)) return def;
    if (val.empty()) return def;
    std::string s = val;
    for (auto& c : s) c = (char)std::tolower(c);
    if (s == "true" || s == "yes" || s == "on" || s == "1") return true;
    if (s == "false" || s == "no" || s == "off" || s == "0") return false;
    if (diag) diag->invalid.push_back(label ? label : keyname);
    return def;
}

std::string ConfigModel::getStr(CfgTable t, const char* keypath, const char* keyname,
                                std::string_view def, entity::CfgDiag* diag,
                                const char* label) {
    std::string val;
    if (!getRaw(t, keypath, keyname, &val)) return std::string(def);
    if (diag && !val.empty()) diag->present.push_back(label ? label : keyname);
    return val.empty() ? std::string(def) : val;
}

}  // namespace agent::storage::model