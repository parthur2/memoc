// model/op_log/op_log_model.cpp —— OpLogModel 实现
#include "op_log/op_log_model.h"

#include "storage/db/infra/infra.h"
#include "storage/model/entity/op_log.h"

namespace agent::storage::model {

using entity::OpLogRow;

long long OpLogModel::append(long long pid, long long conv_id, long long message_id, int round,
                             std::string_view logtype, std::string_view content,
                             std::string* err) {
    auto& db = projectDb_(pid);
    db::InsertSpec ins;
    ins.table = "oplogs";
    ins.columns = {"project_id", "conv_id", "msg_id", "roundid", "logtype",
                   "content", "createtime"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::n(conv_id),
                        db::Param::n(message_id),
                        db::Param::n(round),
                        db::Param::t(std::string(logtype)),
                        db::Param::t(std::string(content)),
                        db::Param::n(db::infra::nowMs())});
    return db.insert(ins, err);
}

long long OpLogModel::trim(long long pid, int keep, std::string* err) {
    if (keep <= 0) return 0;
    auto& db = projectDb_(pid);
    std::string sql = "DELETE FROM oplogs WHERE project_id=? AND oplog_id <= "
                      "(SELECT oplog_id FROM oplogs WHERE project_id=? ORDER BY oplog_id DESC LIMIT 1 OFFSET ?)";
    db.execute(sql, {db::Param::n(pid), db::Param::n(pid), db::Param::n(keep)}, err);
    return db.count({"oplogs", {}}, err);
}

std::vector<OpLogRow> OpLogModel::listBy(long long pid, long long cid, int limit,
                                          std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "oplogs";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(cid)}});
    cond.orders.push_back({"oplog_id", true});
    if (limit > 0) cond.limit = limit;
    return OpLogRow::fromRawRows(db.query(cond, err));
}

std::vector<OpLogRow> OpLogModel::listByRound(long long pid, long long roundid,
                                                std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "oplogs";
    cond.fields = "*";
    cond.wheres.push_back({"roundid", db::WhereItem::Op::Eq, {db::Param::n(roundid)}});
    cond.orders.push_back({"oplog_id", true});
    return OpLogRow::fromRawRows(db.query(cond, err));
}

bool OpLogModel::deleteByConv(long long pid, long long cid, std::string* err) {
    auto& db = projectDb_(pid);
    db::DeleteSpec spec;
    spec.table = "oplogs";
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(cid)}});
    return db.execute(spec, err) > 0;
}

std::vector<OpLogRow> OpLogModel::listByLevel(long long pid, long long cid,
                                                std::string_view level,
                                                std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "oplogs";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(cid)}});
    cond.wheres.push_back({"logtype", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(level))}});
    cond.orders.push_back({"oplog_id", true});
    return OpLogRow::fromRawRows(db.query(cond, err));
}

}  // namespace agent::storage::model