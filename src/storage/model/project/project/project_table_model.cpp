// model/project/project/project_table_model.cpp —— ProjectTableModel 实现
#include "project/project_table_model.h"

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::ProjectTableRow;

long long ProjectTableModel::initOrTouch(long long pid, std::string_view path,
                                         std::string_view display_name,
                                         std::string* err) {
    auto& db = projectDb_(pid);
    // 已存在则更新 path/display_name/touch;
    // 不存在则 insert。ON CONFLICT 不行(PK 不在 UNIQUE 上,project_id 是整数主键),
    // 所以分两步:SELECT + INSERT 或 UPDATE。
    {
        db::QueryCond cond;
        cond.table = "project";
        cond.fields = "project_id";
        cond.wheres.push_back({"project_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
        cond.limit = 1;
        auto rows = db.query(cond, err);
        if (!rows.empty()) {
            // 已存在 → UPDATE path/display_name/last_update_at
            db::UpdateSpec spec;
            spec.table = "project";
            spec.sets.push_back({"path", {db::Param::t(std::string(path))}});
            spec.sets.push_back({"display_name", {db::Param::t(std::string(display_name))}});
            spec.sets.push_back({"last_update_at", {db::Param::n(db::infra::nowMs())}});
            spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
            if (db.execute(spec, err) < 0) return 0;
            return pid;
        }
    }
    // 不存在 → INSERT
    long long now = db::infra::nowMs();
    db::InsertSpec ins;
    ins.table = "project";
    ins.columns = {"project_id", "path", "display_name", "session_count",
                   "last_update_at", "created_at", "schema_version"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::t(std::string(path)),
                        db::Param::t(std::string(display_name)),
                        db::Param::n(0),
                        db::Param::n(now),
                        db::Param::n(now),
                        db::Param::n(1)});
    long long id = db.insert(ins, err);
    return id > 0 ? id : pid;
}

bool ProjectTableModel::get(long long pid, ProjectTableRow* out, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "project";
    cond.fields = "*";
    cond.wheres.push_back({"project_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = ProjectTableRow::fromRawRow(rows[0]);
    return true;
}

bool ProjectTableModel::setSessionCount(long long pid, long long n, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "project";
    spec.sets.push_back({"session_count", {db::Param::n(n)}});
    spec.sets.push_back({"last_update_at", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
    return db.execute(spec, err) > 0;
}

bool ProjectTableModel::touch(long long pid, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "project";
    spec.sets.push_back({"last_update_at", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
    return db.execute(spec, err) > 0;
}

bool ProjectTableModel::updateSchema(long long pid, int schema_version, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "project";
    spec.sets.push_back({"schema_version", {db::Param::n(schema_version)}});
    spec.sets.push_back({"last_update_at", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
    return db.execute(spec, err) > 0;
}

}  // namespace agent::storage::model
