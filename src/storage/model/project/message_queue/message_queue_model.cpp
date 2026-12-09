// model/message_queue/message_queue_model.cpp —— MessageQueueModel 实现
#include "message_queue/message_queue_model.h"

#include <cstdlib>
#include <string>

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::QueueRow;

namespace {

// 会话当前最大 sort（无行 ⇒ 0）：入队顺序 = max+1，不插队。
long long maxSort(db::Db& db, long long pid, long long conv_id, std::string* err) {
    const std::string sql = "SELECT COALESCE(MAX(sort),0) AS m FROM messagequeuelist"
                            " WHERE project_id=? AND conv_id=?";
    auto rows = db.query(sql, {db::Param::n(pid), db::Param::n(conv_id)}, err);
    if (rows.empty()) return 0;
    return std::atoll(rows[0].get("m").c_str());
}

}  // namespace

long long MessageQueueModel::add(long long pid, long long conv_id, long long mid,
                                 int msgtype, std::string_view message, std::string* err) {
    auto& db = projectDb_(pid);
    const long long now = db::infra::nowMs();
    std::string e;
    const long long sort = maxSort(db, pid, conv_id, &e) + 1;
    if (!e.empty()) { if (err) *err = e; return 0; }
    db::InsertSpec ins;
    ins.table = "messagequeuelist";
    ins.columns = {"project_id", "conv_id", "mid", "msgtype", "msgflag",
                   "message", "createts", "lastupdate", "sort"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::n(conv_id),
                        db::Param::n(mid),
                        db::Param::n(msgtype),
                        db::Param::n(0),
                        db::Param::t(std::string(message)),
                        db::Param::n(now),
                        db::Param::n(now),
                        db::Param::n(sort)});
    return db.insert(ins, err);
}

std::vector<QueueRow> MessageQueueModel::list(long long pid, long long conv_id,
                                               std::string* err) {
    auto& db = projectDb_(pid);
    const std::string sql = "SELECT * FROM messagequeuelist WHERE project_id=? AND conv_id=?"
                            " ORDER BY sort ASC, msgqueue_id ASC";
    auto rows = db.query(sql, {db::Param::n(pid), db::Param::n(conv_id)}, err);
    return QueueRow::fromRawRows(rows);
}

bool MessageQueueModel::updateMessage(long long pid, long long conv_id, long long id,
                                      std::string_view message, std::string* err) {
    auto& db = projectDb_(pid);
    const std::string sql = "UPDATE messagequeuelist SET message=?, lastupdate=?"
                            " WHERE project_id=? AND conv_id=? AND msgqueue_id=?";
    return db.execute(sql, {db::Param::t(std::string(message)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(pid),
                            db::Param::n(conv_id),
                            db::Param::n(id)}, err) > 0;
}

bool MessageQueueModel::setFlag(long long pid, long long conv_id, long long id,
                                int msgflag, std::string* err) {
    auto& db = projectDb_(pid);
    const std::string sql = "UPDATE messagequeuelist SET msgflag=?, lastupdate=?"
                            " WHERE project_id=? AND conv_id=? AND msgqueue_id=?";
    return db.execute(sql, {db::Param::n(msgflag),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(pid),
                            db::Param::n(conv_id),
                            db::Param::n(id)}, err) > 0;
}

bool MessageQueueModel::remove(long long pid, long long conv_id, long long id,
                               std::string* err) {
    auto& db = projectDb_(pid);
    const std::string sql = "DELETE FROM messagequeuelist"
                            " WHERE project_id=? AND conv_id=? AND msgqueue_id=?";
    return db.execute(sql, {db::Param::n(pid), db::Param::n(conv_id), db::Param::n(id)},
                      err) > 0;
}

bool MessageQueueModel::removeByIds(long long pid, long long conv_id,
                                    const std::vector<long long>& ids, std::string* err) {
    if (ids.empty()) return true;
    auto& db = projectDb_(pid);
    std::string sql = "DELETE FROM messagequeuelist"
                      " WHERE project_id=? AND conv_id=? AND msgqueue_id IN (";
    std::vector<db::Param> params = {db::Param::n(pid), db::Param::n(conv_id)};
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) sql += ",";
        sql += "?";
        params.push_back(db::Param::n(ids[i]));
    }
    sql += ")";
    return db.execute(sql, params, err) > 0;
}

}  // namespace agent::storage::model
