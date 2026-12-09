// project_bridge_session.cpp —— session 域：会话列表、删除、改名、历史与日志读取、草稿存取、模型绑定。
// Worker-7:已剥离旧的 db/db.h include;setActiveWorkspace 走 midware。
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"
#include "../config/registry_store.h"
#include "../config/agent_config.h"
#include "../_util/text_truncate.h"
#include "../config/ui_config.h"
#include "../exec/desktop_shell.h"  // M9：窗口标题更新（与窗口层解耦的 sink）
#include "../config/session_store.h"  // M11：sweep_now 保留期清扫
#include "../config/provider_store.h" // 模型供应商 / 端点 / 模型库门面（存 registry.db）
#include "../_util/tool_meta.h"      // 工具定义表 + 卡头摘要/悬浮正文的取值口径
#include "../uipc/model_cmd.h"         // 模型管理 12 条命令的**唯一词表**（命令名 / 字段名 / reason）
#include "model_url.h"                 // modelsEndpointOf：聊天端点 → models 端点（纯函数）
#include "support/http_client.h"       // llm_fetch_models 的 GET
#include "support/text_util.h"
#include "support/warn_log.h"

#include "support/json_mini.h"   // 真源路径（不走 build/shim 副本，避免同 TU 双份定义）

#include <cmath>
#include <chrono>    // llm_test_chat 的耗时（elapsed_ms）
#include <cstdint>   // intptr_t（ShellExecuteW 的返回值判据）
#include <cstdlib>
#include <algorithm> // std::sort（cmdListDir 排序目录在前 → 字典序）
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>            // ShellExecuteW
#include <shlobj.h>              // pick_folder：IFileDialog / SHCreateItemFromParsingName
#endif

namespace midware {

// list_sessions_db { project_id }
std::string cmdListSessionsDb(const Value& a, int reqId) {
    const long long id = getLL(a, "project_id");
    if (id <= 0) return errRes("list_sessions_db: 缺 project_id", reqId);
    std::vector<Value> rows;
    for (const auto& s : registry_store::listSessions(id)) rows.push_back(sessVal(s));
    Value o = obj();
    o.obj["project_id"] = num(id);
    o.obj["sessions"] = arrOf(rows);
    return okRes(std::move(o), reqId);
}

// delete_session { conversation_id, project_id } —— 真删：会话行 + messagelist / roundlist /
// toolcalls / oplogs / subagentlist 的该会话行一起删（不留软删标记）。
// 🔴 project_id=0 合法（inbox 会话）。
std::string cmdDeleteSession(const Value& a, int reqId) {
    const std::string cid = getStr(a, "conversation_id");
    const long long pid = getLL(a, "project_id");
    if (cid.empty()) return errRes("delete_session: 缺 conversation_id", reqId);
    if (pid < 0) return errRes("delete_session: 缺 project_id", reqId);
    std::string e;
    if (!registry_store::deleteSessionByConversation(pid, cid, &e))
        return errRes(e.empty() ? "delete_session 失败" : e, reqId, "not_found");
    Value o = obj();
    o.obj["conversation_id"] = str(cid);
    o.obj["project_id"] = num(pid);
    return okRes(std::move(o), reqId);
}

// set_active_workspace { workspace_id } —— 前端 Rail 段A 切工作区时同步后端，
// 让 pid=0（inbox）的路由落到**当前选中**工作区的未指定项目库 <root>/<ws>/0/project.db。
// 后端只记数字（<=0 回落 1）；不校验存在性 —— 校验在 list_workspaces 侧已完成。
std::string cmdSetActiveWorkspace(const Value& a, int reqId) {
    const long long ws = getLL(a, "workspace_id");
    // Worker-7:agent::db::setActiveWorkspace → midware::Store::setActiveWorkspace(适配层)。
    midware::Store::instance().setActiveWorkspace(ws > 0 ? ws : 1);
    Value o = obj();
    o.obj["workspace_id"] = num(ws > 0 ? ws : 1);
    return okRes(std::move(o), reqId);
}

std::string cmdClearInbox(int reqId) {
    // clear_inbox {} —— 「未指定项目」组菜单的「删除会话」= 清空该分类全部会话。
    // 逐条按 cid 真删（复用 deleteSessionByConversation，与单删同口径：会话行 + 5 张子表行一起删）。
    // 连 is_delete=1 的历史软删会话一起清（include_deleted=true）—— 否则旧版软删留下的
    // messagelist/roundlist/toolcalls 行会永远留在库里，「清空」名不副实。
    // 无确认弹窗（用户拍板）；失败不中断 —— 返回 deleted/failed 计数让前端如实提示。
    const auto rows = registry_store::listSessions(0, /*include_deleted=*/true);
    int deleted = 0, failed = 0;
    for (const auto& s : rows) {
        std::string e;
        if (registry_store::deleteSessionByConversation(0, s.conversation_id, &e)) ++deleted;
        else ++failed;
    }
    Value o = obj();
    o.obj["deleted"] = num(deleted);
    o.obj["failed"] = num(failed);
    return okRes(std::move(o), reqId);
}

// rename_session { conversation_id, title, project_id } —— 用户手改 → title_locked=1（库内写）。
std::string cmdRenameSession(const Value& a, int reqId) {
    const std::string cid = getStr(a, "conversation_id");
    const std::string title = getStr(a, "title");
    const long long pid = getLL(a, "project_id");
    if (cid.empty() || title.empty()) return errRes("rename_session: 缺 conversation_id / title", reqId);
    if (pid < 0) return errRes("rename_session: 缺 project_id", reqId);
    if (!registry_store::renameSessionByConversation(pid, cid, title))
        return errRes("rename_session 失败", reqId, "not_found");
    Value o = obj();
    o.obj["conversation_id"] = str(cid);
    o.obj["title"] = str(title);
    return okRes(std::move(o), reqId);
}

// create_session_in_project { project_id, conversation_id, title? }
// 🔴 conversation_id 由前端生成，且必须与 App session store 用**同一个** id：
//    否则点开该会话时 chat_start 带的是另一个 sid，同一会话在库里落成两行。
std::string cmdCreateSessionInProject(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    if (pid < 0) return errRes("create_session_in_project: 缺 project_id", reqId);
    const std::string cid = getStr(a, "conversation_id");
    if (cid.empty()) return errRes("create_session_in_project: 缺 conversation_id", reqId);

    std::string projPath;
    if (pid > 0) {
        registry_store::ProjectInfo p;
        if (!registry_store::getProject(pid, &p)) return errRes("项目不存在", reqId, "not_found");
        projPath = p.path;
    }

    const std::string agent = AgentConfig::instance().st.default_main_agent;
    int wid = 0;
    {
        const size_t us = cid.find('_');
        if (us != std::string::npos && us > 0) wid = std::atoi(cid.substr(0, us).c_str());
    }
    registry_store::SessionInfo s;
    std::string e;
    if (!registry_store::createSessionInProject(pid, cid, getStr(a, "title"), agent, projPath,
                                                wid, &s, &e))
        return errRes(e.empty() ? "create_session_in_project 失败" : e, reqId);
    Value o = obj();
    o.obj["session"] = sessVal(s);
    return okRes(std::move(o), reqId);
}

// load_session_history { project_id, conversation_id, max_turns?, max_msgs?, before_id? }
namespace {

// 拉历史正文：max_msgs>0 走分页（before_id 游标），否则按轮数取整段。
bool loadHistoryTurns(long long pid, const std::string& cid, const Value& a,
                      std::vector<registry_store::HistoryTurn>* turns,
                      bool* has_more, std::string* err) {
    const long long max_msgs = getLL(a, "max_msgs");
    if (max_msgs > 0) {
        return registry_store::loadHistoryPage(pid, cid, getLL(a, "before_id"),
                                               static_cast<int>(max_msgs), has_more, turns, err);
    }
    return registry_store::loadHistory(pid, cid, static_cast<int>(getLL(a, "max_turns")),
                                       turns, err);
}

// 历史轮 → 对话区行：逐执行轮拆分（round = roundlist.id，与工具行的 round 同源）。
std::vector<Value> turnsToValues(const std::vector<registry_store::HistoryTurn>& turns) {
    std::vector<Value> rows;
    rows.reserve(turns.size());
    for (const auto& t : turns) {
        Value m = obj();
        m.obj["id"]    = num(t.id);
        m.obj["role"]  = str(t.role);
        m.obj["text"]  = str(t.text);
        m.obj["reasoning"] = str(t.reasoning);
        m.obj["at_ms"] = num(t.at_ms);
        std::vector<Value> rds;
        rds.reserve(t.rounds.size());
        for (const auto& r : t.rounds) {
            Value rb = obj();
            rb.obj["round"] = num(r.round);
            rb.obj["text"] = str(r.text);
            rb.obj["reasoning"] = str(r.reasoning);
            // 该轮 token 用量明细 JSON 原文（对话区轮次徽标算上下文占用用；没落的轮为空串）
            rb.obj["usage"] = str(r.usage);
            // 用户「插入」的补充信息（对话区单独样式展示；空串 = 该轮无插入）
            rb.obj["insert_msg"] = str(r.insert_msg);
            rds.push_back(std::move(rb));
        }
        m.obj["rounds"] = arrOf(std::move(rds));
        rows.push_back(std::move(m));
    }
    return rows;
}

}  // namespace

std::string cmdLoadSessionHistory(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("load_session_history: 缺 project_id / conversation_id", reqId);
    std::vector<registry_store::HistoryTurn> turns;
    std::string e;
    bool has_more = false;
    if (!loadHistoryTurns(pid, cid, a, &turns, &has_more, &e))
        return errRes(e.empty() ? "load_session_history 失败" : e, reqId, "not_found");
    Value o = obj();
    o.obj["project_id"]      = num(pid);
    o.obj["conversation_id"] = str(cid);
    o.obj["messages"]        = arrOf(turnsToValues(turns));
    o.obj["has_more"]        = boolean(has_more);
    {
        std::string tsErr;
        o.obj["tasksteps"] = str(session_store::latestTaskSteps(pid, cid, &tsErr));
    }
    return okRes(std::move(o), reqId);
}

std::string cmdLoadSessionTaskSteps(const Value& a, int reqId) {
    // load_session_tasksteps { project_id, conversation_id }
    // → { project_id, conversation_id, tasksteps }
    //
    // 「任务步骤」面板的**唯一数据源**：该会话最新一份非空 messagelist.tasksteps 原文
    //   （`<section tp=tasksteps>…</section>`；该会话从未产出过 → 空串）。
    // 与 load_session_history 顶层的 tasksteps **同口径**（同一个 session_store::latestTaskSteps），
    // 但不拉历史正文 —— 打开会话的「快路径」（内存里已有该会话条目）只想要步骤清单，
    // 走这条薄命令即可，不必为一份步骤把整段历史拉回来。
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("load_session_tasksteps: 缺 project_id / conversation_id", reqId);
    std::string e;
    Value o = obj();
    o.obj["project_id"]      = num(pid);
    o.obj["conversation_id"] = str(cid);
    o.obj["tasksteps"]       = str(session_store::latestTaskSteps(pid, cid, &e));
    return okRes(std::move(o), reqId);
}

// 一条日志行 → 回包对象（工具行额外带 target/note：卡头摘要与悬浮正文的唯一口径）。
// 参数：l = 日志行；defs = 进程级工具定义表。返回：回包对象。
static Value logEntryValue(const registry_store::LogEntry& l, const ToolDefMap& defs) {
    Value m = obj();
    m.obj["round"]    = num(l.round);
    m.obj["ts_ms"]    = num(l.ts_ms);
    m.obj["log_type"] = str(l.log_type);
    m.obj["content"]  = str(l.content);
    m.obj["status"]   = str(l.status);
    // 工具行的真实列（历史工具卡片的头 / 入参 / ±行数）
    m.obj["tool_name"]   = str(l.tool_name);
    m.obj["tool_input"]  = str(l.tool_input);
    m.obj["tool_ms"]     = num(l.tool_ms);
    m.obj["file_changes"] = str(l.file_changes);
    // 工具失败原因（历史路径的唯一来源 = toolcalls.errormsg）
    m.obj["errormsg"]     = str(l.errormsg);
    m.obj["seq"]      = num(l.seq);
    // 父子关联键：调度工具调用 → 它派生的子 Agent（前端按它把子 Agent 挂回这张卡）。
    m.obj["toolcall_id"] = num(l.toolcall_id);
    // 🔴 去重标签：与实时事件里同一个标签 ⇒ 前端按标签去重（一次工具调用只出一张卡）。
    m.obj["tag"] = str(l.tag);
    // 卡头摘要 / 悬浮正文：按工具自己声明的字段路径从入参取（与实时路径同一口径）。
    m.obj["target"] = str(toolTargetValue(defs, l.tool_name, l.tool_input));
    m.obj["note"] = str(toolNoteValue(defs, l.tool_name, l.tool_input));
    // 本工具会不会派生子 Agent（工具自己声明）⇒ 前端据此决定要不要画子 Agent 区、要不要藏入参。
    m.obj["is_scheduler"] = boolean(toolSpawnsSubagent(defs, l.tool_name));
    return m;
}

// load_session_logs { project_id, conversation_id, types?: ["tool","mcp"], max? }
// content 的格式真源在 storage/tool_log_format.h，前端解析在 webui/src/lib/toolLogRows.js。
std::string cmdLoadSessionLogs(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("load_session_logs: 缺 project_id / conversation_id", reqId);
    std::vector<std::string> types = getStrArr(a, "types");
    if (types.empty()) types = { "tool", "mcp" };
    const int max = static_cast<int>(getLL(a, "max"));
    std::vector<registry_store::LogEntry> logs;
    std::string e;
    if (!registry_store::loadSessionLogs(pid, cid, types, max, &logs, &e))
        return errRes(e.empty() ? "load_session_logs 失败" : e, reqId, "not_found");
    const ToolDefMap defs = builtinToolDefs();
    std::vector<Value> rows;
    rows.reserve(logs.size());
    for (const auto& l : logs) rows.push_back(logEntryValue(l, defs));
    Value o = obj();
    o.obj["project_id"]      = num(pid);
    o.obj["conversation_id"] = str(cid);
    o.obj["logs"]            = arrOf(rows);
    return okRes(std::move(o), reqId);
}

// 会话树 → 回包数组：消息（messagelist 行）。
// 🔴 performtk = 输出速度（token/秒），**不是耗时**（见 agent/product/round/round.cpp）。
static std::vector<Value> treeMessageValues(const std::vector<midware::SessionTreeMessage>& rows) {
    std::vector<Value> out;
    out.reserve(rows.size());
    for (const auto& m : rows) {
        Value v = obj();
        v.obj["id"]             = num(m.message_id);
        v.obj["model_id"]       = str(m.model_id);
        v.obj["message"]        = str(m.message);
        v.obj["summary"]        = str(m.summary);
        v.obj["tasksteps"]      = str(m.tasksteps);
        v.obj["result_summary"] = str(m.result_summary);
        v.obj["result"]         = str(m.result);
        v.obj["file_changes"]   = str(m.file_changes);
        v.obj["createtime"]     = num(m.createtime);
        v.obj["lastupdate"]     = num(m.lastupdate);
        v.obj["runstatus"]      = num(m.runstatus);
        v.obj["usage_tokens"]   = num(m.usage_tokens);
        v.obj["performtk"]      = Value::makeNumber(m.performtk);
        v.obj["sub_tokens"]     = num(m.sub_tokens);
        v.obj["failed_tokens"]  = num(m.failed_tokens);
        out.push_back(std::move(v));
    }
    return out;
}

// 会话树 → 回包数组：轮次（roundlist 行）；performtk 同上 = tok/s。
// rtype 随行带上：0 = 普通轮；1 = 压缩标签行（前端据此把压缩行画成精简分隔行）。
static std::vector<Value> treeRoundValues(const std::vector<midware::SessionTreeRound>& rows) {
    std::vector<Value> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        Value v = obj();
        v.obj["message_id"]  = num(r.message_id);
        v.obj["round_id"]    = num(r.round_id);
        v.obj["sub_id"]      = num(r.sub_id);
        v.obj["rtype"]       = num(r.rtype);
        v.obj["ts_ms"]       = num(r.ts_ms);
        v.obj["model_id"]    = str(r.model_id);
        v.obj["systemmsg"]   = str(r.systemmsg);
        v.obj["usermsg"]     = str(r.usermsg);
        v.obj["compressed_ctx"] = str(r.compressed_ctx);
        v.obj["error"]        = str(r.error);
        v.obj["think"]       = str(r.think);
        v.obj["content"]     = str(r.content);
        v.obj["toolcalls"]   = str(r.toolcalls);
        v.obj["section"]     = str(r.section);
        v.obj["usage"]       = str(r.usage);
        v.obj["usage_tokens"] = num(r.usage_tokens);
        v.obj["performtk"]   = Value::makeNumber(r.performtk);
        out.push_back(std::move(v));
    }
    return out;
}

// 会话树 → 回包数组：工具调用（toolcalls 行）；errormsg 是失败原因（常常 output 为空）。
static std::vector<Value> treeToolValues(const std::vector<midware::SessionTreeTool>& rows,
                                         const ToolDefMap& defs) {
    std::vector<Value> out;
    out.reserve(rows.size());
    for (const auto& t : rows) {
        Value v = obj();
        v.obj["message_id"]  = num(t.message_id);
        v.obj["round_id"]    = num(t.round_id);
        v.obj["ts_ms"]       = num(t.ts_ms);
        v.obj["durations_ms"] = num(t.durations_ms);
        v.obj["tool_name"]   = str(t.tool_name);
        v.obj["input"]       = str(t.input);
        v.obj["output"]      = str(t.output);
        v.obj["errormsg"]    = str(t.errormsg);
        v.obj["status"]      = str(t.status);
        // 本工具会不会派生子 Agent（工具自己声明）⇒ 日志页据此把子 Agent 挂到这一轮下。
        v.obj["is_scheduler"] = boolean(toolSpawnsSubagent(defs, t.tool_name));
        out.push_back(std::move(v));
    }
    return out;
}

// 会话树 → 回包数组：运行事件（oplogs 行）。
static std::vector<Value> treeEventValues(const std::vector<midware::SessionTreeEvent>& rows) {
    std::vector<Value> out;
    out.reserve(rows.size());
    for (const auto& ev : rows) {
        Value v = obj();
        v.obj["message_id"] = num(ev.message_id);
        v.obj["round_id"]   = num(ev.round_id);
        v.obj["ts_ms"]      = num(ev.ts_ms);
        v.obj["logtype"]    = str(ev.logtype);
        v.obj["content"]    = str(ev.content);
        out.push_back(std::move(v));
    }
    return out;
}

// 模型库 context_window（前端占用百分比的**第三级兜底**）：取最后一条消息的模型去查模型库。
// 🔴 历史消息行里存的是**模型名字符串**（messagelist.model_id）⇒ 这里只能按字符串反查
//    （findMidByModelName → resolveChatModelByMid）；这是「读历史数据」的兼容路径，不是新的主链路。
static long long treeModelContextWindow(const midware::SessionTree& tree) {
    std::string model_name;
    for (const auto& m : tree.messages) {
        if (!m.model_id.empty()) model_name = m.model_id;
    }
    if (model_name.empty()) return 0;
    const long long mid = provider_store::findMidByModelName(model_name, nullptr);
    if (mid <= 0) return 0;
    provider_store::ChatModelParams mp;
    std::string me;
    if (provider_store::resolveChatModelByMid(mid, &mp, &me) != provider_store::OpStatus::Ok) return 0;
    return mp.context_window;
}

std::string cmdLoadSessionTree(const Value& a, int reqId) {
    // load_session_tree { project_id, conversation_id }
    // → { project_id, conversation_id, messages[], rounds[], tools[], events[], context_window }
    //
    // Z2「日志」页层级视图的数据源：保留父子关系（消息 → 轮次 → 工具 + 运行事件）。
    // 与 load_session_logs 的区别：那条把四张表拍平成统一流（父子已丢）⇒ 页面看不出
    // 「哪条消息的哪一轮的哪个工具」；这条按 messagelist.id / roundId 归位。
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("load_session_tree: 缺 project_id / conversation_id", reqId);
    midware::SessionTree tree;
    std::string e;
    if (!registry_store::loadSessionTree(pid, cid, &tree, &e))
        return errRes(e.empty() ? "load_session_tree 失败" : e, reqId, "not_found");
    Value o = obj();
    o.obj["project_id"]      = num(pid);
    o.obj["conversation_id"] = str(cid);
    o.obj["messages"]        = arrOf(treeMessageValues(tree.messages));
    o.obj["rounds"]          = arrOf(treeRoundValues(tree.rounds));
    o.obj["tools"]           = arrOf(treeToolValues(tree.tools, builtinToolDefs()));
    o.obj["events"]          = arrOf(treeEventValues(tree.events));
    o.obj["context_window"]  = num(treeModelContextWindow(tree));
    return okRes(std::move(o), reqId);
}

// ===================== 会话编辑态（Composer 草稿 / 会话模型）=====================// 三条命令读写 conversationlist.config 的两个 JSON 子键（**不新增列**）：
//   $.composer = {"text","images":[],"attachments":[{"name","path","size"}]}
//                —— Composer 里**还没发送**的输入（含附件与图片）。
//   $.model_id = 本会话选中的模型**行主键**（registry.db models.mid；缺省 0 = 模型库全局默认）。
//                🔴 键名沿用 model_id（历史数据兼容），但值是 mid 整数，不是模型名字符串。
// 语义要点：
//   · **不刷 lastupdate**（库层已保证）：在输入框打字不该把会话顶到 Rail 列表最前。
//   · 空草稿 = 删除 $.composer 键（发送成功时清），不是往里写一个空对象 ——
//     否则每个会话都留一份 `{"text":""}`，config 越攒越大且语义含混。
//   · 草稿是**尽力而为**的便利数据：读失败 / JSON 坏掉一律回空草稿，绝不阻断会话打开。
//   · 附件只有 name/path/size 三个字段能跨进程存活。拖进输入框的 File 在原版 CEF 下
//     没有 .path（见 Composer.jsx 文件头），这类条目恢复后**没有内容**，前端按 path 是否
//     为空标成「需重新选择」；走 attach_pick 原生对话框选的附件有真路径，可自动重读。

// 粘贴 tab 数组 → JSON 数组（kind/name/path/size/text 五个字段能跨进程存活）。
std::vector<Value> pasteVals(const Value& src) {
    std::vector<Value> out;
    const Value* pv = src.get("pastes");
    if (!pv || !pv->isArray()) return out;
    for (const auto& it : pv->arr) {
        if (!it.isObject()) continue;
        Value m = obj();
        m.obj["kind"] = str(it.get("kind") ? it.get("kind")->str : std::string());
        m.obj["name"] = str(it.get("name") ? it.get("name")->str : std::string());
        m.obj["path"] = str(it.get("path") ? it.get("path")->str : std::string());
        m.obj["size"] = num(static_cast<long long>(it.get("size") ? it.get("size")->num : 0));
        m.obj["text"] = str(it.get("text") ? it.get("text")->str : std::string());
        out.push_back(std::move(m));
    }
    return out;
}

// save_session_draft { project_id, conversation_id, text, images[], attachments[], pastes[] }
// —— 覆盖写 $.composer。三项全空 ⇒ 删键。
std::string cmdSaveSessionDraft(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("save_session_draft: 缺 project_id / conversation_id", reqId);

    const std::string text = getStr(a, "text");
    std::vector<std::string> images = getStrArr(a, "images");
    std::vector<Value> atts;
    if (const Value* av = a.get("attachments"); av && av->isArray()) {
        for (const auto& it : av->arr) {
            if (!it.isObject()) continue;
            Value m = obj();
            m.obj["name"] = str(it.get("name") ? it.get("name")->str : std::string());
            m.obj["path"] = str(it.get("path") ? it.get("path")->str : std::string());
            m.obj["size"] = num(it.get("size") ? it.get("size")->num : 0);
            atts.push_back(std::move(m));
        }
    }

    std::string payload;
    std::vector<Value> pastes = pasteVals(a);
    if (!text.empty() || !images.empty() || !atts.empty() || !pastes.empty()) {
        Value c = obj();
        c.obj["text"] = str(text);
        std::vector<Value> imgs;
        imgs.reserve(images.size());
        for (const auto& p : images) imgs.push_back(str(p));
        c.obj["images"] = arrOf(std::move(imgs));
        c.obj["attachments"] = arrOf(std::move(atts));
        c.obj["pastes"] = arrOf(std::move(pastes));
        payload = json_mini::dump(c);
    }

    std::string e;
    if (!registry_store::setSessionComposer(pid, cid, payload, &e))
        return errRes(e.empty() ? "save_session_draft 失败" : e, reqId, "not_found");
    Value o = obj();
    o.obj["conversation_id"] = str(cid);
    o.obj["saved"] = boolean(!payload.empty());
    return okRes(std::move(o), reqId);
}

// load_session_draft { project_id, conversation_id }
// → { conversation_id, text, images[], attachments[], model_id }
// 草稿缺失 / JSON 坏掉 ⇒ 空草稿 + ok:true（这不是错误，是新会话的常态）。
std::string cmdLoadSessionDraft(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("load_session_draft: 缺 project_id / conversation_id", reqId);

    std::string composer, e;
    long long model_mid = 0;
    if (!registry_store::sessionEditState(pid, cid, &composer, &model_mid, &e))
        return errRes(e.empty() ? "load_session_draft 失败" : e, reqId, "not_found");

    std::string text;
    std::vector<Value> images, atts, pastes;
    try {
        const Value c = json_mini::parse(composer);
        if (const Value* t = c.get("text"); t && t->type == Value::String) text = t->str;
        if (const Value* iv = c.get("images"); iv && iv->isArray())
            for (const auto& p : iv->arr)
                if (p.type == Value::String) images.push_back(str(p.str));
        if (const Value* av = c.get("attachments"); av && av->isArray())
            for (const auto& it : av->arr) {
                if (!it.isObject()) continue;
                Value m = obj();
                m.obj["name"] = str(it.get("name") ? it.get("name")->str : std::string());
                m.obj["path"] = str(it.get("path") ? it.get("path")->str : std::string());
                m.obj["size"] = num(it.get("size") ? it.get("size")->num : 0);
                atts.push_back(std::move(m));
            }
        pastes = pasteVals(c);
    } catch (const std::exception&) {
        memoc::util::logWarn("load_session_draft: $.composer 不是合法 JSON，按空草稿处理 cid=" + cid);
        text.clear(); images.clear(); atts.clear(); pastes.clear();
    }

    Value o = obj();
    o.obj["conversation_id"] = str(cid);
    o.obj["text"]            = str(text);
    o.obj["images"]          = arrOf(std::move(images));
    o.obj["attachments"]     = arrOf(std::move(atts));
    o.obj["pastes"]          = arrOf(std::move(pastes));
    o.obj["model_id"]        = num(model_mid);
    return okRes(std::move(o), reqId);
}

// set_session_model { project_id, conversation_id, model_ref }
// —— 本会话选中的模型落库（**模型行主键 mid**；0 = 清除，回落模型库全局默认）。
std::string cmdSetSessionModel(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("set_session_model: 缺 project_id / conversation_id", reqId);
    const long long mid = getLL(a, "model_ref");
    std::string e;
    if (!registry_store::setSessionModelId(pid, cid, mid, &e))
        return errRes(e.empty() ? "set_session_model 失败" : e, reqId, "not_found");
    Value o = obj();
    o.obj["conversation_id"] = str(cid);
    o.obj["model_id"] = num(mid);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
