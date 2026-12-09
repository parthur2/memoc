// project_bridge_queue.cpp —— 会话消息队列命令（project.db messagequeuelist）。
// 队列存**待发**的用户消息：入队一律追加队尾（不插队），消费时取出即删 ⇒ 已发生/正在发生的不在列表。
#include "project_bridge_internal.h"
#include "../config/session_store.h"
#include "../chat/queue_pump.h"

namespace midware {

namespace {

// 队列命令公共入口：project_id + conversation_id（TEXT sid）→ 会话行号（conversationlist.id）。
bool resolveQueueTarget(const Value& a, long long* pid, long long* sid, std::string* cid,
                        std::string* err) {
    const long long p = getLL(a, "project_id");
    const std::string convId = getStr(a, "conversation_id");
    if (p < 0 || convId.empty()) {
        *err = "缺 project_id / conversation_id";
        return false;
    }
    registry_store::SessionInfo s;
    if (!registry_store::findSessionByConversation(p, convId, &s)) {
        *err = "该 conversation_id 在本项目下不存在";
        return false;
    }
    *pid = p;
    *sid = s.session_id;
    *cid = s.conversation_id;
    return true;
}

Value queueRowVal(const session_store::QueueItem& q) {
    Value v = obj();
    v.obj["id"]         = num(q.id);
    v.obj["mid"]        = num(q.mid);
    v.obj["msgtype"]    = num(q.msgtype);
    v.obj["msgflag"]    = num(q.msgflag);
    v.obj["message"]    = str(q.message);
    v.obj["createts"]   = num(q.createts);
    v.obj["lastupdate"] = num(q.lastupdate);
    v.obj["sort"]       = num(q.sort);
    return v;
}

std::string queueFail(int reqId, const std::string& what, const std::string& err) {
    return errRes(what + (err.empty() ? std::string("失败") : (": " + err)), reqId);
}

}  // namespace

// queue_add {project_id, conversation_id, mid, msgtype, message} → {ok, id}
std::string cmdQueueAdd(const Value& a, int reqId) {
    long long pid = 0, sid = 0;
    std::string cid, err;
    if (!resolveQueueTarget(a, &pid, &sid, &cid, &err)) return errRes(err, reqId, "not_found");
    const std::string msg = getStr(a, "message");
    if (msg.empty()) return errRes("queue_add: message 为空", reqId);
    const long long mid = getLL(a, "mid");
    const int msgtype = static_cast<int>(getLL(a, "msgtype", 1));
    const long long id = session_store::addQueueItem(pid, sid, mid, msgtype, msg, &err);
    if (id <= 0) return queueFail(reqId, "queue_add", err);
    Value o = obj();
    o.obj["id"] = num(id);
    return okRes(std::move(o), reqId);
}

// queue_list {project_id, conversation_id} → {ok, rows[], last_failed}
std::string cmdQueueList(const Value& a, int reqId) {
    long long pid = 0, sid = 0;
    std::string cid, err;
    if (!resolveQueueTarget(a, &pid, &sid, &cid, &err)) return errRes(err, reqId, "not_found");
    const auto rows = session_store::listQueueItems(pid, sid, &err);
    if (!err.empty()) return queueFail(reqId, "queue_list", err);
    std::vector<Value> vals;
    vals.reserve(rows.size());
    for (const auto& r : rows) vals.push_back(queueRowVal(r));
    Value o = obj();
    o.obj["rows"] = arrOf(vals);
    // last_failed：上次收口是不是失败（LLM 调用失败等）⇒ 队列消费闸门开着。
    // 前端据此决定「用户新发的消息直接发送」（不入队）—— 否则失败后队列非空 ⇒
    // 用户重发也进队列 ⇒ 谁都跑不起来（死锁）。
    o.obj["last_failed"] = boolean(sessionLastRunFailed(cid));
    return okRes(std::move(o), reqId);
}

// queue_update {project_id, conversation_id, id, message} → {ok}
std::string cmdQueueUpdate(const Value& a, int reqId) {
    long long pid = 0, sid = 0;
    std::string cid, err;
    if (!resolveQueueTarget(a, &pid, &sid, &cid, &err)) return errRes(err, reqId, "not_found");
    const long long id = getLL(a, "id");
    const std::string msg = getStr(a, "message");
    if (id <= 0 || msg.empty()) return errRes("queue_update: 缺 id 或 message", reqId);
    if (!session_store::updateQueueItem(pid, sid, id, msg, &err))
        return queueFail(reqId, "queue_update", err);
    return okRes(obj(), reqId);
}

// queue_delete {project_id, conversation_id, id} → {ok}
std::string cmdQueueDelete(const Value& a, int reqId) {
    long long pid = 0, sid = 0;
    std::string cid, err;
    if (!resolveQueueTarget(a, &pid, &sid, &cid, &err)) return errRes(err, reqId, "not_found");
    const long long id = getLL(a, "id");
    if (id <= 0) return errRes("queue_delete: 缺 id", reqId);
    if (!session_store::removeQueueItem(pid, sid, id, &err))
        return queueFail(reqId, "queue_delete", err);
    return okRes(obj(), reqId);
}

// queue_set_flag {project_id, conversation_id, id, msgflag} → {ok}
std::string cmdQueueSetFlag(const Value& a, int reqId) {
    long long pid = 0, sid = 0;
    std::string cid, err;
    if (!resolveQueueTarget(a, &pid, &sid, &cid, &err)) return errRes(err, reqId, "not_found");
    const long long id = getLL(a, "id");
    const int flag = static_cast<int>(getLL(a, "msgflag"));
    if (id <= 0) return errRes("queue_set_flag: 缺 id", reqId);
    if (flag != 0 && flag != 1) return errRes("queue_set_flag: msgflag 只能是 0 或 1", reqId);
    if (!session_store::setQueueFlag(pid, sid, id, flag, &err))
        return queueFail(reqId, "queue_set_flag", err);
    return okRes(obj(), reqId);
}

// queue_take {project_id, conversation_id} → {ok, ids[], message, mid, msgtype, inserts}
// 只读窥探（不删行）：队首**普通项**（msgflag=0）+ 全部**插入项**（msgflag=1）。
// 没有普通项 ⇒ 不起新轮（插入项要等下一轮才有地方并入）⇒ ids/message/inserts 全空。
std::string cmdQueueTake(const Value& a, int reqId) {
    long long pid = 0, sid = 0;
    std::string cid, err;
    if (!resolveQueueTarget(a, &pid, &sid, &cid, &err)) return errRes(err, reqId, "not_found");
    const auto rows = session_store::listQueueItems(pid, sid, &err);
    if (!err.empty()) return queueFail(reqId, "queue_take", err);
    const session_store::QueueItem* head = nullptr;
    for (const auto& r : rows) {
        if (r.msgflag == 1) continue;
        head = &r;
        break;
    }
    std::vector<long long> ids;
    std::string inserts;
    if (head) {
        ids.push_back(head->id);
        for (const auto& r : rows) {
            if (r.msgflag != 1) continue;
            ids.push_back(r.id);
            if (!inserts.empty()) inserts += "\n";
            inserts += r.message;
        }
    }
    std::vector<Value> idv;
    idv.reserve(ids.size());
    for (const long long i : ids) idv.push_back(num(i));
    Value o = obj();
    o.obj["ids"]     = arrOf(idv);
    o.obj["message"] = str(head ? head->message : std::string());
    o.obj["mid"]     = num(head ? head->mid : 0);
    o.obj["msgtype"] = num(head ? head->msgtype : 1);
    o.obj["inserts"] = str(inserts);
    return okRes(std::move(o), reqId);
}

// queue_pump {project_id, conversation_id, priority_id?} → {ok, started, running}
// 请后端看一眼这个会话的队列：能起轮就起（**起哪条、起几轮由后端决定**）。
// started = 本次真的起了新一轮；running = 当前有一轮在跑；priority_id > 0 ⇒ 该行优先当队首。
std::string cmdQueuePump(const Value& a, int reqId) {
    long long pid = 0, sid = 0;
    std::string cid, err;
    if (!resolveQueueTarget(a, &pid, &sid, &cid, &err)) return errRes(err, reqId, "not_found");
    const long long priorityId = getLL(a, "priority_id");
    const PumpOutcome out = PumpQueueNow(cid, priorityId);
    Value o = obj();
    o.obj["started"] = boolean(out.started);
    o.obj["running"] = boolean(out.running);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
