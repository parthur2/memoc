// model/entity/message_queue.cpp —— QueueRow 转换实现
#include "storage/model/entity/message_queue.h"

#include <cstdlib>

namespace agent::storage::model::entity {

QueueRow QueueRow::fromRawRow(const db::RawRow& r) {
    QueueRow q;
    q.msgqueue_id = std::atoll(r.get("msgqueue_id").c_str());
    q.project_id  = std::atoll(r.get("project_id").c_str());
    q.conv_id     = std::atoll(r.get("conv_id").c_str());
    q.mid         = std::atoll(r.get("mid").c_str());
    q.msgtype     = std::atoi(r.get("msgtype").c_str());
    q.msgflag     = std::atoi(r.get("msgflag").c_str());
    q.message     = r.get("message");
    q.created_at  = std::atoll(r.get("createts").c_str());
    q.last_update = std::atoll(r.get("lastupdate").c_str());
    q.sort        = std::atoll(r.get("sort").c_str());
    return q;
}

std::vector<QueueRow> QueueRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<QueueRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity
