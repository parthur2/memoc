// model/round/round_model.cpp —— RoundModel 实现（业务键寻址，见 round_model.h 顶部说明）
#include "round/round_model.h"

#include <cstdlib>

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::RoundRow;

namespace {

// 业务键 (convId, subid, round_no, rtype) → 行 id；找不到返回 0。
// 🔴 rtype 是业务键的一部分：普通轮传 0、压缩行传 1。
//    不带 rtype 会同时命中同轮号的普通行与压缩行 ⇒ 后续覆盖会毁掉其中一行。
long long findByKey(db::Db& db, long long conv_id, int subid, int round_no, int rtype,
                    std::string* err) {
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "round_id";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.wheres.push_back({"round_no", db::WhereItem::Op::Eq, {db::Param::n(round_no)}});
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(rtype)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return 0;
    return std::atoll(rows[0].get("round_id").c_str());
}

// 普通轮的业务键三段 + 行类型 → WHERE 条件（所有**普通轮**更新共用）。
// 🔴 固定带 rtype=0：压缩行与普通轮同号，不带就会两行一起改。
void pushKeyWheres(db::UpdateSpec& spec, long long conv_id, int subid, int round_no) {
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    spec.wheres.push_back({"round_no", db::WhereItem::Op::Eq, {db::Param::n(round_no)}});
    spec.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
}

}  // namespace

long long RoundModel::ensure(long long pid, long long conv_id, int round_no,
                             int subid, long long messageId,
                             std::string_view model_id, std::string_view systemmsg,
                             std::string_view usermsg, std::string* err) {
    auto& db = projectDb_(pid);
    const long long now = db::infra::nowMs();
    // 幂等：业务键命中已有行 ⇒ 覆盖信封列（messageId/model/system/user），不新建行。
    // 🔴 只命中**普通轮**（rtype=0）—— 同轮号可能还有一行压缩标签行，不能被覆盖。
    // round_no<=0 是老口径（无有效轮号），不参与命中 —— 老行可能多条同为 0，命中会改错行。
    if (round_no > 0) {
        const long long exist = findByKey(db, conv_id, subid, round_no, 0, err);
        if (exist > 0) {
            db::UpdateSpec spec;
            spec.table = "roundlist";
            // messageId=0 表示「本轮没有消息 id」⇒ 不覆盖已有值（否则会抹掉归属）。
            if (messageId > 0) spec.sets.push_back({"msg_id", {db::Param::n(messageId)}});
            spec.sets.push_back({"model_id", {db::Param::t(std::string(model_id))}});
            spec.sets.push_back({"systemmsg", {db::Param::t(std::string(systemmsg))}});
            spec.sets.push_back({"usermsg", {db::Param::t(std::string(usermsg))}});
            spec.sets.push_back({"lastupdate", {db::Param::n(now)}});
            spec.wheres.push_back({"round_id", db::WhereItem::Op::Eq, {db::Param::n(exist)}});
            return db.execute(spec, err) >= 0 ? exist : -1;
        }
    }
    db::InsertSpec ins;
    ins.table = "roundlist";
    ins.columns = {"project_id", "conv_id", "subid", "msg_id", "round_no", "model_id",
                   "systemmsg", "usermsg", "think", "content",
                   "createtime", "lastupdate", "usage_tokens", "performtk"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::n(conv_id),
                        db::Param::n(subid),
                        db::Param::n(messageId),
                        db::Param::n(round_no),
                        db::Param::t(std::string(model_id)),
                        db::Param::t(std::string(systemmsg)),
                        db::Param::t(std::string(usermsg)),
                        db::Param::t(""),
                        db::Param::t(""),
                        db::Param::n(now),
                        db::Param::n(now),
                        db::Param::n(0),
                        db::Param::f(0.0)});
    return db.insert(ins, err);
}

// 幂等：同一 (convId, subid, round_no) 下**最多一行**压缩标签行 ⇒ 命中就覆盖载荷，不新建。
// round_no<=0 不参与命中（老口径，同 ensure 的约定）。
// rtype=1 = 压缩标签行
long long RoundModel::insertCompressRound(long long pid, long long conv_id, int round_no,
                                          int subid, long long messageId,
                                          const entity::CompressRoundSpec& spec,
                                          std::string* err) {
    auto& db = projectDb_(pid);
    const long long now = db::infra::nowMs();
    if (round_no > 0) {
        const long long exist = findByKey(db, conv_id, subid, round_no, 1, err);
        if (exist > 0) {
            db::UpdateSpec up;
            up.table = "roundlist";
            if (messageId > 0) up.sets.push_back({"msg_id", {db::Param::n(messageId)}});
            up.sets.push_back({"model_id", {db::Param::t(spec.model_id)}});
            up.sets.push_back({"systemmsg", {db::Param::t(spec.systemmsg)}});
            up.sets.push_back({"usermsg", {db::Param::t(spec.usermsg)}});
            up.sets.push_back({"think", {db::Param::t(spec.think)}});
            up.sets.push_back({"content", {db::Param::t(spec.content)}});
            up.sets.push_back({"usage", {db::Param::t(spec.usage_json)}});
            up.sets.push_back({"usage_tokens", {db::Param::n(spec.usage_tokens)}});
            up.sets.push_back({"performtk", {db::Param::f(spec.performtk)}});
            up.sets.push_back({"lastupdate", {db::Param::n(now)}});
            up.wheres.push_back({"round_id", db::WhereItem::Op::Eq, {db::Param::n(exist)}});
            return db.execute(up, err) >= 0 ? exist : -1;
        }
    }
    db::InsertSpec ins;
    ins.table = "roundlist";
    ins.columns = {"project_id", "conv_id", "subid", "msg_id", "round_no", "rtype", "model_id",
                   "systemmsg", "usermsg", "think", "content", "usage",
                   "createtime", "lastupdate", "usage_tokens", "performtk"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::n(conv_id),
                        db::Param::n(subid),
                        db::Param::n(messageId),
                        db::Param::n(round_no),
                        db::Param::n(1),
                        db::Param::t(spec.model_id),
                        db::Param::t(spec.systemmsg),
                        db::Param::t(spec.usermsg),
                        db::Param::t(spec.think),
                        db::Param::t(spec.content),
                        db::Param::t(spec.usage_json),
                        db::Param::n(now),
                        db::Param::n(now),
                        db::Param::n(spec.usage_tokens),
                        db::Param::f(spec.performtk)});
    return db.insert(ins, err);
}

bool RoundModel::updateLLM(long long pid, long long conv_id, int subid, int round_no,
                           std::string_view systemmsg, std::string_view usermsg,
                           long long usage_tokens, double performtk, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "roundlist";
    spec.sets.push_back({"systemmsg", {db::Param::t(std::string(systemmsg))}});
    spec.sets.push_back({"usermsg", {db::Param::t(std::string(usermsg))}});
    spec.sets.push_back({"usage_tokens", {db::Param::n(usage_tokens)}});
    spec.sets.push_back({"performtk", {db::Param::f(performtk)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    pushKeyWheres(spec, conv_id, subid, round_no);
    return db.execute(spec, err) > 0;
}

bool RoundModel::appendThink(long long pid, long long conv_id, int subid, int round_no,
                             std::string_view text, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql = "UPDATE roundlist SET think=substr(think||?1,1,1000000),"
                      " lastupdate=?2 WHERE conv_id=?3 AND subid=?4 AND round_no=?5 AND rtype=0";
    return db.execute(sql, {db::Param::t(std::string(text)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(subid),
                            db::Param::n(round_no)}, err) >= 0;
}

bool RoundModel::appendContent(long long pid, long long conv_id, int subid, int round_no,
                               std::string_view text, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql = "UPDATE roundlist SET content=content||?1, lastupdate=?2"
                      " WHERE conv_id=?3 AND subid=?4 AND round_no=?5 AND rtype=0";
    return db.execute(sql, {db::Param::t(std::string(text)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(subid),
                            db::Param::n(round_no)}, err) >= 0;
}

bool RoundModel::setToolCalls(long long pid, long long conv_id, int subid, int round_no,
                              std::string_view toolcalls, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql = "UPDATE roundlist SET toolcalls=?1, lastupdate=?2"
                      " WHERE conv_id=?3 AND subid=?4 AND round_no=?5 AND rtype=0";
    return db.execute(sql, {db::Param::t(std::string(toolcalls)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(subid),
                            db::Param::n(round_no)}, err) >= 0;
}

bool RoundModel::setSection(long long pid, long long conv_id, int subid, int round_no,
                            std::string_view section, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql = "UPDATE roundlist SET section=?1, lastupdate=?2"
                      " WHERE conv_id=?3 AND subid=?4 AND round_no=?5 AND rtype=0";
    return db.execute(sql, {db::Param::t(std::string(section)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(subid),
                            db::Param::n(round_no)}, err) >= 0;
}

bool RoundModel::setUsage(long long pid, long long conv_id, int subid, int round_no,
                          std::string_view usage_json, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql = "UPDATE roundlist SET usage=?1, lastupdate=?2"
                      " WHERE conv_id=?3 AND subid=?4 AND round_no=?5 AND rtype=0";
    return db.execute(sql, {db::Param::t(std::string(usage_json)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(subid),
                            db::Param::n(round_no)}, err) >= 0;
}

bool RoundModel::setCompressedCtx(long long pid, long long conv_id, int subid, int round_no,
                                  std::string_view compressed_ctx, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql = "UPDATE roundlist SET compressed_ctx=?1, lastupdate=?2"
                      " WHERE conv_id=?3 AND subid=?4 AND round_no=?5 AND rtype=0";
    return db.execute(sql, {db::Param::t(std::string(compressed_ctx)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(subid),
                            db::Param::n(round_no)}, err) >= 0;
}

// 本轮错误信息 → roundlist.error（空串 = 本轮正常）。
// 🔴 只写普通轮（rtype=0）：压缩标签行不带错误。
bool RoundModel::setError(long long pid, long long conv_id, int subid, int round_no,
                           std::string_view error, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql = "UPDATE roundlist SET error=?1, lastupdate=?2"
                      " WHERE conv_id=?3 AND subid=?4 AND round_no=?5 AND rtype=0";
    return db.execute(sql, {db::Param::t(std::string(error)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(subid),
                            db::Param::n(round_no)}, err) >= 0;
}

// 用户「插入」的补充信息 → roundlist.insert_msg。
// 按 messageId 定位本轮所属的**第一行**轮次（一个提问可能拆成多个执行轮，
// 插入信息只属于这一提问 ⇒ 只写第一行，不在每个执行轮重复写）。
bool RoundModel::setInsertMsgByMessage(long long pid, long long conv_id, long long message_id,
                                       std::string_view insert_msg, std::string* err) {
    auto& db = projectDb_(pid);
    std::string sql =
        "UPDATE roundlist SET insert_msg=?1, lastupdate=?2"
        " WHERE conv_id=?3 AND msg_id=?4 AND subid=0 AND rtype=0"
        " AND round_no=(SELECT MIN(x.round_no) FROM roundlist x"
        "               WHERE x.conv_id=?3 AND x.msg_id=?4 AND x.subid=0 AND x.rtype=0)";
    return db.execute(sql, {db::Param::t(std::string(insert_msg)),
                            db::Param::n(db::infra::nowMs()),
                            db::Param::n(conv_id),
                            db::Param::n(message_id)}, err) >= 0;
}

// 该会话的**全部**轮次行（**含**压缩标签行 rtype=1）；主会话视角只取 subid=0。
std::vector<RoundRow> RoundModel::listBy(long long pid, long long conv_id,
                                          std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    cond.orders.push_back({"round_id", true});
    return RoundRow::fromRawRows(db.query(cond, err));
}

// 该会话某 subid 的**普通轮**行（rtype=0），按 round_no 升序。
std::vector<RoundRow> RoundModel::listBySub(long long pid, long long conv_id, long long subid,
                                            std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    cond.orders.push_back({"round_no", true});
    return RoundRow::fromRawRows(db.query(cond, err));
}

std::vector<RoundRow> RoundModel::listByMessageIds(long long pid,
                                                    const std::vector<long long>& message_ids,
                                                    std::string* err) {
    if (message_ids.empty()) return {};
    auto& db = projectDb_(pid);
    // 🔴 只取**普通轮**（rtype=0）：本方法的用途是「历史回放还原逐轮正文/思考」，
    //    压缩标签行的 content 是**内部压缩的摘要**（不是助手正文）⇒ 混进来会让回放多出一段摘要。
    // 🔴 conv_round = **有效轮号**：round_no>0 取 round_no（新行），否则取会话内同 subid 的行序
    //    （老行没有 round_no ⇒ 回落推断；老行的真实轮号本来就是会话内序号，两者一致）。
    //    roundlist.id 是**项目内全局自增 PK**，与轮号不是一回事（第 2 个会话起就错位），
    //    而 toolcalls.roundid / uipc 的 ev.r 用的是会话累计轮号 ⇒ 对齐工具卡必须用 conv_round。
    //    行序子查询也只数普通轮（rtype=0）⇒ 压缩行不占会话内轮序号。
    // 🔴 只取**主会话**（subid=0）的行：子 Agent 的轮次行 msg_id=0，历史回放/主会话轮次列表
    //    不该把它们捞进来（子 Agent 的轮次要用 listBySub 按 subid 取）。
    std::string sql =
        "SELECT r.*, CASE WHEN r.round_no > 0 THEN r.round_no ELSE "
        " (SELECT COUNT(*) FROM roundlist x"
        "   WHERE x.conv_id=r.conv_id AND x.subid=r.subid AND x.round_id<=r.round_id AND x.rtype=0) "
        " END AS conv_round FROM roundlist r WHERE r.rtype=0 AND r.subid=0 AND r.msg_id IN (";
    std::vector<db::Param> params;
    params.reserve(message_ids.size());
    for (size_t i = 0; i < message_ids.size(); ++i) {
        if (i) sql += ",";
        sql += "?";
        params.push_back(db::Param::n(message_ids[i]));
    }
    sql += ") ORDER BY r.round_id ASC";
    return RoundRow::fromRawRows(db.query(sql, params, err));
}

long long RoundModel::countByConv(long long pid, long long conv_id, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "count(*) AS cnt";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    // 只数主会话(subid=0)的行 —— 轮号基线是「本会话第几个执行轮」，
    // 子 agent 的行不占主会话的轮号（否则主会话轮号会跳号，与 toolcalls.roundid 对不上）。
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    // 🔴 只数**普通轮**（rtype=0）：压缩标签行不是一次执行轮，算进去会让轮号基线凭空 +1。
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    return db.count(cond, err);
}

long long RoundModel::countAllByConv(long long pid, long long conv_id, std::string* err) {
    // conv_id<=0 不是合法会话行号（conversationlist.id 从 1 起）⇒ 直接 0 轮。
    // 不查库是刻意的：若照查 `convId=0`，会命中「没有会话的孤儿行」⇒ 报出编出来的数。
    if (conv_id <= 0) return 0;
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "count(*) AS cnt";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    // 🔴 只数**普通轮**（rtype=0）：压缩标签行不是一次执行轮，不计入「总执行轮数」。
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    // ⚠️ 本方法**不限 subid**（与 countByConv 的「只数主会话 subid=0」口径不同）。
    //   两个口径各有用途，不能互相替代：
    //   · countByConv  = 轮号接排基线（子 agent 的轮不占主会话轮号）
    //   · countAllByConv = 该会话落库的**全部**执行轮数（含子 agent）
    //   口径错位会让「绝对轮次序号」基准与 toolcalls.roundid / uipc 事件 r 对不上。
    //
    // ⚠️ 查询失败必须返回 **-1**（不是 0）：Db::count() 出错时返回空行 ⇒ 0，
    //   会把「查失败」与「真的 0 轮」混为一谈。调用方（session_store::countRounds）
    //   按 -1 = 查询失败处理（不得按 0 基准），按 0 = 真的没有轮次处理。
    std::string e;
    const long long n = db.count(cond, &e);
    if (!e.empty()) { if (err) *err = e; return -1; }
    return n;
}

// 数该 (会话, 子 Agent) 下的普通轮数（rtype=0）；查询失败返回 -1（区分「查失败」与「0 轮」）。
long long RoundModel::countByConvSub(long long pid, long long conv_id, long long subid,
                                      std::string* err) {
    if (conv_id <= 0) return 0;
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "count(*) AS cnt";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    std::string e;
    const long long n = db.count(cond, &e);
    if (!e.empty()) { if (err) *err = e; return -1; }
    return n;
}

// 只数主会话(subid=0)的普通轮 —— 口径同 countByConv，出错时返回 -1（可区分「查失败」与「0 轮」）。
long long RoundModel::countMainByConv(long long pid, long long conv_id, std::string* err) {
    return countByConvSub(pid, conv_id, 0, err);
}

long long RoundModel::countByMessageId(long long pid, long long message_id, std::string* err) {
    // message_id<=0 不是合法消息行号（messagelist.id 从 1 起）⇒ 直接 0 轮。
    // 🔴 特别地：roundlist.messageId=0 表示「该轮没有关联消息」（见 ensure 的信封列口径），
    //    那些行**不属于任何一条消息** ⇒ 不能算到某条消息头上 ⇒ 绝不能拿 message_id=0 去查。
    if (message_id <= 0) return 0;
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "count(*) AS cnt";
    cond.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(message_id)}});
    // 🔴 只数**普通轮**（rtype=0）：压缩标签行不是一次执行轮。
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    // 与 countAllByConv 同一套错误口径：查询失败返回 -1，让调用方能区分「查失败」与「0 轮」。
    std::string e;
    const long long n = db.count(cond, &e);
    if (!e.empty()) { if (err) *err = e; return -1; }
    return n;
}

bool RoundModel::get(long long pid, long long conv_id, int subid, int round_no,
                     RoundRow* out, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.wheres.push_back({"round_no", db::WhereItem::Op::Eq, {db::Param::n(round_no)}});
    // 🔴 只取**普通轮**（rtype=0）：同轮号可能还有一行压缩标签行，不能被当成普通轮返回。
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = RoundRow::fromRawRow(rows[0]);
    return true;
}

// 按**全局行号**（roundlist.round_id，项目内自增 PK）取行；会话/子 Agent 不匹配时返回 false。
bool RoundModel::getByRowId(long long pid, long long conv_id, long long subid,
                             long long round_id, RoundRow* out, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "*";
    cond.wheres.push_back({"round_id", db::WhereItem::Op::Eq, {db::Param::n(round_id)}});
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = RoundRow::fromRawRow(rows[0]);
    return true;
}

bool RoundModel::deleteByConv(long long pid, long long conv_id, std::string* err) {
    auto& db = projectDb_(pid);
    db::DeleteSpec spec;
    spec.table = "roundlist";
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    return db.execute(spec, err) > 0;
}

bool RoundModel::markEnd(long long pid, long long conv_id, int subid, int round_no,
                         long long lastupdate_ms, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "roundlist";
    spec.sets.push_back({"lastupdate", {db::Param::n(lastupdate_ms)}});
    pushKeyWheres(spec, conv_id, subid, round_no);
    return db.execute(spec, err) > 0;
}

std::vector<RoundRow> RoundModel::listByRound(long long pid, long long conv_id, int sub_id,
                                                 long long since_round_no,
                                                 std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "roundlist";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(sub_id)}});
    // 🔴 只取**普通轮**（rtype=0）：压缩标签行不参与轮次序列。
    cond.wheres.push_back({"rtype", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    if (since_round_no > 0) {
        cond.wheres.push_back({"round_no", db::WhereItem::Op::Ge, {db::Param::n(since_round_no)}});
    }
    cond.orders.push_back({"round_id", true});
    return RoundRow::fromRawRows(db.query(cond, err));
}

}  // namespace agent::storage::model
