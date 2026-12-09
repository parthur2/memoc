// product/bridge/agent_api/session_lifecycle.cpp —— 会话生命周期实现
// 注:SessionStore 暂时不暴露 findByConversation,本类直接走 sqlite3 读 project.db
//    拿 rowid(只读,不绕架构)；后续 store 加了 findByConversation 可无缝替换。
#include "storage/product/bridge/agent_api/session_lifecycle.h"

#include <sqlite3.h>
#include <string>

#include "storage/model/project/session/session_model.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/paths/paths.h"

namespace agent::storage::product::bridge {

namespace {

// project.db 路径按项目所在工作区解析（DbManager 的 pid→ws 路由表，来源 = registry.projectlist.workspace_id），
// 找不到时回落到默认工作区 1。
// 🔴 必须与 DbManager::project(pid) 用**同一套**解析：两处不一致 ⇒ 同一会话被建两行 （这里按 registry 的 workspace_id 算，DbManager 却按 ws=1 找 ⇒ 查不到已有行）。
std::string projDbPath(long long pid) {
    auto& st = agent::storage::Storage::instance();
    // pid=0 = 未指定项目 ⇒ 落**当前活跃工作区**的 <root>/<ws>/0/project.db
    //（与 DbManager::project(0) 同一个库；旧实现恒落 ws=1 ⇒ 切工作区后读写的是另一个库的会话）。
    const long long ws_id = st.db().resolveProjectWs(pid);
    return agent::storage::product::paths::projectDb(st.root(), ws_id, pid);
}

}  // namespace

long long SessionLifecycle::begin(long long pid,
                                   const std::string& conv_id,
                                   const std::string& title,
                                   const std::string& cwd,
                                   std::string* err) {
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return 0; }
    // 先查 rowid(避免重复创建)
    long long existing = rowidByConv(pid, conv_id, err);
    if (existing > 0) return existing;
    agent::storage::model::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = conv_id;
    spec.title = title;
    // 🔴 agent 归属存 **agent_id**（registry.db.agentlist 的自增 id）。
    //    "memc" 是历史写死的名字（agent yaml 里并没有这个文件）⇒ 查不到就落 0（不编 id）。
    spec.agent_id = agent::storage::Storage::instance().agents().agentIdByName("memc");
    spec.cwd = cwd;
    spec.mcp_status = "off";
    long long id = st.sessions(pid).createSession(spec, err);
    if (id > 0 && err) err->clear();
    return id;
}

long long SessionLifecycle::rowidByConv(long long pid, const std::string& conv_id, std::string* err) {
    sqlite3* db = nullptr;
    std::string path = projDbPath(pid);
    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK) {
        if (err) *err = "open project.db failed";
        if (db) sqlite3_close(db);
        return 0;
    }
    sqlite3_stmt* st = nullptr;
    std::string sql = "SELECT conv_id FROM conversationlist WHERE conversationId=?1 LIMIT 1";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db);
        sqlite3_close(db);
        return 0;
    }
    sqlite3_bind_text(st, 1, conv_id.c_str(), (int)conv_id.size(), SQLITE_TRANSIENT);
    long long id = 0;
    if (sqlite3_step(st) == SQLITE_ROW) id = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    sqlite3_close(db);
    return id;
}

bool SessionLifecycle::end(long long pid, long long rowid, int status, std::string* err) {
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return false; }
    return st.sessions(pid).updateStatus(pid, rowid, status, err);
}

bool SessionLifecycle::setConfig(long long pid, long long rowid,
                                  const std::string& config_json, std::string* err) {
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return false; }
    return st.sessions(pid).setConfig(pid, rowid, config_json, err);
}

}  // namespace agent::storage::product::bridge
