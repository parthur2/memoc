// model/tool_call/tool_call_model.cpp —— ToolCallModel 实现
#include "tool_call/tool_call_model.h"

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::ToolCallRow;

// 落一行工具调用；返回新行 toolcall_id（<=0 = 失败，err 非空）。
// 参数：pid = 项目 id；conv_id = 会话；round_no = 会话累计轮号；msg_id = 消息行号；
//       subid = 子 Agent 序号（0 = 主会话）；spec = 工具调用内容；err = 出错原因（可空）。
long long ToolCallModel::append(long long pid, long long conv_id, int round_no,
                                long long msg_id, long long subid, const ToolCallSpec& spec,
                                std::string* err) {
    auto& db = projectDb_(pid);
    long long now = db::infra::nowMs();
    db::InsertSpec ins;
    ins.table = "toolcalls";
    ins.columns = {"project_id", "conv_id", "msg_id", "roundid", "subid", "tool_name",
                   "input", "output", "createtime", "durations_ms", "status", "errormsg",
                   "tag"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::n(conv_id),
                        db::Param::n(msg_id),
                        db::Param::n(round_no),
                        db::Param::n(subid),
                        db::Param::t(spec.tool_name),
                        db::Param::t(spec.input),
                        db::Param::t(spec.output),
                        db::Param::n(now),
                        db::Param::n(spec.duration_ms),
                        db::Param::t(spec.ok ? "done" : "error"),
                        db::Param::t(spec.errormsg),
                        db::Param::t(spec.tag)});
    return db.insert(ins, err);
}

// 该会话的全部工具调用（**不限 subid**）；按 toolcall_id 升序。
std::vector<ToolCallRow> ToolCallModel::listBy(long long pid, long long conv_id,
                                                std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "toolcalls";
    cond.fields = "*";
    if (conv_id > 0) {
        cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    }
    cond.orders.push_back({"toolcall_id", true});
    return ToolCallRow::fromRawRows(db.query(cond, err));
}

// 主会话视角：只取 subid=0 的行（子 Agent 的工具调用不进主会话视图）。
std::vector<ToolCallRow> ToolCallModel::listByMain(long long pid, long long conv_id,
                                                    std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "toolcalls";
    cond.fields = "*";
    if (conv_id > 0) {
        cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    }
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    cond.orders.push_back({"toolcall_id", true});
    return ToolCallRow::fromRawRows(db.query(cond, err));
}

bool ToolCallModel::get(long long pid, long long toolcall_id, ToolCallRow* out,
                        std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "toolcalls";
    cond.fields = "*";
    cond.wheres.push_back({"toolcall_id", db::WhereItem::Op::Eq, {db::Param::n(toolcall_id)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = ToolCallRow::fromRawRow(rows[0]);
    return true;
}

bool ToolCallModel::setResult(long long pid, long long toolcall_id,
                              std::string_view output, std::string_view status,
                              std::string_view errormsg, long long durations_ms,
                              std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "toolcalls";
    spec.sets.push_back({"output", {db::Param::t(std::string(output))}});
    spec.sets.push_back({"status", {db::Param::t(std::string(status))}});
    spec.sets.push_back({"errormsg", {db::Param::t(std::string(errormsg))}});
    spec.sets.push_back({"durations_ms", {db::Param::n(durations_ms)}});
    spec.wheres.push_back({"toolcall_id", db::WhereItem::Op::Eq, {db::Param::n(toolcall_id)}});
    return db.execute(spec, err) > 0;
}

bool ToolCallModel::deleteByConv(long long pid, long long cid, std::string* err) {
    auto& db = projectDb_(pid);
    db::DeleteSpec spec;
    spec.table = "toolcalls";
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(cid)}});
    return db.execute(spec, err) > 0;
}

// 按 (会话, 子 Agent, 轮号) 取工具调用行；按 toolcall_id 升序。
std::vector<ToolCallRow> ToolCallModel::listByRound(long long pid, long long conv_id,
                                                     long long subid, long long roundid,
                                                     std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "toolcalls";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.wheres.push_back({"roundid", db::WhereItem::Op::Eq, {db::Param::n(roundid)}});
    cond.orders.push_back({"toolcall_id", true});
    return ToolCallRow::fromRawRows(db.query(cond, err));
}

}  // namespace agent::storage::model