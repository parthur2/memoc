// midware/_util/midware_storage_impl.h —— midware 存储适配层内部共享头
// 承载各 midware_storage_*.cpp 共用的 include 与内部 helper(行读取/参数拼装/诊断翻译/会话 config 补丁)。
// helper 直接置于 namespace midware,调用点与拆分前一致;完整设计原则见 doc/product/official/agent/storage_bridge.md。
#pragma once

#include "midware/_util/midware_storage.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <sstream>
#include <unordered_set>

#include "midware/_util/session_config.h"
#include "support/warn_log.h"   // memoc::util::logWarn（CEF 无关的落盘通道，ag 目标也能链）
#include "support/url_util.h"   // memoc::util::llmChatEndpointPath（端点路径去重）
#include "storage/db/db.h"
#include "storage/db/db_types.h"
#include "storage/model/entity/config.h"
#include "storage/model/entity/message.h"
#include "storage/model/entity/project.h"
#include "storage/model/entity/provider.h"
#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/workspace.h"
#include "storage/product/register/config/config_store.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/project/message/message_store.h"
#include "storage/product/register/paths/paths.h"
#include "storage/product/register/project/project_store.h"
#include "storage/product/register/provider/provider_store.h"
#include "storage/product/project/round/round_store.h"
#include "storage/product/project/session/session_store.h"
#include "storage/product/register/workspace/workspace_store.h"

#include "utils/support/settings.h"   // agent::AgentSettings / ModelDef

namespace midware {

using agent::storage::db::Param;
using agent::storage::db::RawRow;
using NewCfgTable = agent::storage::model::entity::CfgTable;
using NewCfgDiag  = agent::storage::model::entity::CfgDiag;

// 旧 CfgTable::Base / Agent → 新 CfgTable::Base / Agent(枚举值一致)
inline NewCfgTable toNew(CfgTable t) { return t == CfgTable::Base ? NewCfgTable::Base : NewCfgTable::Agent; }

inline NewCfgDiag* newDiagOf(CfgDiag* mid, NewCfgDiag* buf) {
    // 诊断结构翻译：storage 的 CfgDiag(present/clamped/invalid 都是 vector<string>)
    // 与 midware 的 CfgDiag(present/fallback_used 都是单串)布局不同 —— 按指针互转会让
    // storage 把 midware 的 std::string 当 vector 用(push_back 进字符串的 SSO 缓冲)，
    // 直接踩内存(桌面端 read_ui_config 阶段崩在 std::string 移动构造)。只能按字段搬。
    if (mid) buf->source = mid->source;
    return mid ? buf : nullptr;
}
inline void mergeDiag(CfgDiag* mid, const NewCfgDiag& buf) {
    if (!mid) return;
    if (!buf.invalid.empty()) mid->fallback_used = "值非法:" + buf.invalid.front();
    else if (!buf.clamped.empty()) mid->fallback_used = "已钳位:" + buf.clamped.front();
}


// 取列辅助 —— 真源在 db 层（storage/db/db_types.h 的 rowInt64/rowInt/rowStr）。
// 本文件保留同名转发：midware 剩余 TU 的调用点不用改，行为与 db 层完全一致。
inline long long getRowInt64(const RawRow& r, const std::string& col, long long def = 0) {
    return agent::storage::db::rowInt64(r, col, def);
}
inline std::string getRowStr(const RawRow& r, const std::string& col, const std::string& def = "") {
    return agent::storage::db::rowStr(r, col, def);
}
inline int getRowInt(const RawRow& r, const std::string& col, int def = 0) {
    return agent::storage::db::rowInt(r, col, def);
}

// Param 构造辅助 —— Db::query/execute 第二个参数要 std::vector<Param> 而非 {id} 隐式
inline std::vector<Param> P0() { return {}; }
inline std::vector<Param> P1(long long a) { return {Param::n(a)}; }
inline std::vector<Param> P1s(const std::string& s) { return {Param::t(s)}; }
inline std::vector<Param> P2(long long a, long long b) { return {Param::n(a), Param::n(b)}; }
inline std::vector<Param> P2ns(long long a, const std::string& s) { return {Param::n(a), Param::t(s)}; }
inline std::vector<Param> P2s(const std::string& a, const std::string& b) { return {Param::t(a), Param::t(b)}; }
inline std::vector<Param> P3(long long a, long long b, long long c) { return {Param::n(a), Param::n(b), Param::n(c)}; }
inline std::vector<Param> P3ns(long long a, long long b, const std::string& s) { return {Param::n(a), Param::n(b), Param::t(s)}; }
inline std::vector<Param> P3n1s(long long a, long long b, long long c, const std::string& s) { return {Param::n(a), Param::n(b), Param::n(c), Param::t(s)}; }
inline std::vector<Param> P4(long long a, long long b, long long c, long long d) { return {Param::n(a), Param::n(b), Param::n(c), Param::n(d)}; }
inline std::vector<Param> P4n1s(long long a, long long b, long long c, long long d, const std::string& s) { return {Param::n(a), Param::n(b), Param::n(c), Param::n(d), Param::t(s)}; }
inline std::vector<Param> P5n1s(long long a, long long b, long long c, long long d, long long e, const std::string& s) { return {Param::n(a), Param::n(b), Param::n(c), Param::n(d), Param::n(e), Param::t(s)}; }
inline std::vector<Param> P6n2s(long long a, long long b, long long c, long long d, long long e, long long f, const std::string& s1, const std::string& s2) { return {Param::n(a), Param::n(b), Param::n(c), Param::n(d), Param::n(e), Param::n(f), Param::t(s1), Param::t(s2)}; }


inline std::string diagSource() {
    return "db: " + agent::storage::product::paths::registryDb(
        agent::storage::Storage::instance().root().empty()
            ? agent::storage::product::paths::storageRoot()
            : agent::storage::Storage::instance().root());
}

// conversationlist 行 → midware::SessionRow(含 config JSON 派生字段)
inline void fillSessionRow(const RawRow& r, midware::SessionRow* out) {
    out->session_id      = getRowInt64(r, "conv_id");
    out->conversation_id = getRowStr(r, "conversationId");
    out->project_id      = getRowInt64(r, "project_id");
    out->title           = getRowStr(r, "title");
    out->created_at      = getRowInt64(r, "createtime");
    out->updated_at      = getRowInt64(r, "lastupdate");
    out->parent_id       = getRowInt64(r, "parent_id");
    out->conv_status     = getRowInt(r, "status", 0);
    out->config          = getRowStr(r, "config");
    // 会话的「主会话轮数」= roundlist 里 subid=0 的普通轮数（子 Agent 的轮不占主会话轮号）。
    out->round_count     = getRowInt64(r, "round_count");
    auto cfg = midware::SessionConfig::parse(out->config);
    out->agent_id     = cfg.getInt("agent_id");
    out->cwd          = cfg.getStr("cwd");
    out->mcp_status   = cfg.getStr("mcp_status");
    out->state        = cfg.getStr("state");
    out->window_id    = cfg.getInt("window_id");
    out->title_locked = cfg.getBool("title_locked");
}

inline long long resolveConvRowId(long long pid, const std::string& cid, std::string* err) {
    // 业务 conversation_id → conversationlist.id(行号);查不到返回 0 并写 err
    // 🔴 2026-10-25（B1a）：SQL 归位 model 层（SessionModel::findByConversation）。
    //    错误文案**逐字保留旧口径**：查询失败 → err = DB 错误原文；查不到 → err =「会话不存在 pid=… cid=…」。
    //    （model 层把「查失败」和「查不到」都表达成 false，故用独立的 e 通道把两者分开。）
    agent::storage::model::entity::ConversationRow row;
    std::string e;
    if (!agent::storage::Storage::instance().sessions(pid).findByConversation(
            pid, cid, &row, &e)) {
        if (!e.empty()) { if (err) *err = e; return 0; }
        if (err) *err = "会话不存在 pid=" + std::to_string(pid) + " cid=" + cid;
        return 0;
    }
    return row.conv_id;
}

// 读-改-写 conversationlist.config(会话扩展元数据唯一写入口)
// sid = conversationlist.id(行号);patch 就地改 config JSON,再整列写回。
inline bool patchSessionConfig(long long pid, const std::string& sid,
                        const std::function<void(midware::SessionConfig&)>& patch,
                        std::string* err) {
    const long long rowid = std::atoll(sid.c_str());
    if (rowid <= 0) {
        if (err) *err = "会话 id 不是有效行号: " + sid;
        return false;
    }
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    auto rows = db.project(pid).query(
        "SELECT config FROM conversationlist WHERE conv_id=? LIMIT 1", P1(rowid), &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    if (rows.empty()) {
        if (err) *err = "会话行不存在 pid=" + std::to_string(pid) + " sid=" + sid;
        return false;
    }
    auto cfg = midware::SessionConfig::parse(getRowStr(rows.front(), "config"));
    patch(cfg);
    return agent::storage::Storage::instance().sessions(pid).setConfig(pid, rowid, cfg.toJson(), err);
}

}  // namespace midware
