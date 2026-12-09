// project_bridge_common.cpp —— 行记录 → JSON（工作区 / 项目 / 会话）：字段名与 webui 的 state shape 对齐。
#include "project_bridge_internal.h"

#include "support/json_mini.h"

#include <string>
#include <vector>

namespace midware {

using json_mini::Value;

// 字段名与 webui/src/lib/projects.js 的 state shape **逐字对齐**（reducer 直接吃这些键）。
// missing 用 0/1（不是 true/false）：前端 mock 与 reducer 都按数字写，ProjectTree 走真值判断。

Value wsVal(const registry_store::WorkspaceInfo& w) {
    Value o = obj();
    o.obj["workspace_id"] = num(w.workspace_id);
    o.obj["name"]         = str(w.name);
    o.obj["sort_order"]   = num(w.sort_order);
    o.obj["created_at"]   = num(w.created_at);
    o.obj["last_open_at"] = num(w.last_open_at);
    return o;
}

Value projVal(const registry_store::ProjectInfo& p) {
    Value o = obj();
    o.obj["project_id"]      = num(p.project_id);
    o.obj["workspace_id"]    = num(p.workspace_id);
    o.obj["path"]            = str(p.path);
    o.obj["path_key"]        = str(p.path_key);
    o.obj["display_name"]    = str(p.display_name);
    o.obj["root_dir"]        = str(p.root_dir);
    o.obj["session_count"]   = num(p.session_count);
    o.obj["created_at"]      = num(p.created_at);
    o.obj["last_session_at"] = num(p.last_session_at);
    o.obj["missing"]         = num(p.missing ? 1 : 0);
    return o;
}

Value sessVal(const registry_store::SessionInfo& s) {
    Value o = obj();
    o.obj["session_id"]      = num(s.session_id);
    o.obj["conversation_id"] = str(s.conversation_id);
    o.obj["project_id"]      = num(s.project_id);
    o.obj["title"]           = str(s.title);
    o.obj["title_locked"]    = num(s.title_locked ? 1 : 0);
    o.obj["agent_name"]      = str(s.agent_name);
    o.obj["cwd"]             = str(s.cwd);
    o.obj["state"]           = str(s.state);
    o.obj["round_count"]     = num(s.round_count);
    o.obj["created_at"]      = num(s.created_at);
    o.obj["updated_at"]      = num(s.updated_at);
    o.obj["exit_code"] = s.has_exit_code ? num(s.exit_code) : Value::makeNull();
    o.obj["window_id"]  = num(s.window_id);
    o.obj["mcp_status"] = str(s.mcp_status);
    // 会话对话状态（conversationlist.status）：0=挂起｜1=对话中｜2=已收口。
    o.obj["conv_status"] = num(s.conv_status);
    return o;
}

}  // namespace midware
