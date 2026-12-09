// db_degrade_log.cpp —— 降级落盘实现：<logsRoot>/db/<dbname>.<pid>.<tablename>.log
#include "db_degrade_log.h"

#include <fstream>
#include <mutex>

#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/register/paths/paths.h"
#include "utils/support/text_util.h"
#include "utils/support/warn_log.h"

namespace agent::storage::product::bridge {

namespace {

std::mutex g_degradeMutex;

// 单字段的降级载荷上限（超了截断并标注）—— 降级文件不能无限长。
constexpr std::size_t kMaxField = 8000;

// 文件名片段：路径分隔符等非法字符一律换成 '_'。
std::string safePart(std::string_view s) {
    std::string out;
    for (char c : s) {
        const bool bad = (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
                          c == '"' || c == '<' || c == '>' || c == '|' || c < 32);
        out.push_back(bad ? '_' : c);
    }
    return out.empty() ? std::string("unknown") : out;
}

std::string clip(std::string_view s) {
    if (s.size() <= kMaxField) return std::string(s);
    return std::string(s.substr(0, kMaxField)) + "...(截断,原长=" + std::to_string(s.size()) + ")";
}

// 路由的 store 段 ⇒ 库表名（与 model/schema/project_schema.h 的表名一致）。
std::string tableOfStore(std::string_view store) {
    if (store == "round") return "roundlist";
    if (store == "message") return "messagelist";
    if (store == "toolcall") return "toolcalls";
    if (store == "oplog") return "oplogs";
    if (store == "session") return "conversationlist";
    if (store == "subagent") return "subagentlist";
    return std::string(store);
}

// 事件 ⇒ 降级载荷（只带非空字段；够人工/脚本回灌用）。
std::string payloadOf(const StorageEvent& ev) {
    std::string out;
    const auto add = [&out](const char* k, const std::string& v) {
        if (v.empty()) return;
        out += ' ';
        out += k;
        out += '=';
        out += clip(v);
    };
    out = "kind=" + std::to_string((int)ev.kind);
    out += " pid=" + std::to_string(ev.ctx.project_id);
    // 🔴 cid 是 long long ⇒ 必须 to_string（直接拼会走指针算术 ⇒ 输出内存垃圾）。
    out += " cid=" + std::to_string(ev.ctx.conversation_id);
    out += " mid=" + std::to_string(ev.ctx.message_id);
    out += " rid=" + std::to_string(ev.ctx.round_id);
    out += " subid=" + std::to_string(ev.subid);
    add("text", ev.text);
    add("tool_name", ev.tool_name);
    add("tool_input", ev.tool_input);
    add("tool_output", ev.tool_output);
    add("tool_error", ev.tool_error);
    add("log_level", ev.log_level);
    add("log_msg", ev.log_msg);
    add("round_content", ev.round_content);
    add("round_toolcalls", ev.round_toolcalls);
    add("round_section", ev.round_section);
    add("round_usage", ev.round_usage);
    add("round_error", ev.round_error);
    add("file_changes", ev.file_changes_xml);
    add("tasksteps", ev.tasksteps_xml);
    add("title", ev.title);
    add("sub_title", ev.sub_title);
    add("sub_message", ev.sub_message);
    add("sub_result", ev.sub_result);
    add("sub_errormsg", ev.sub_errormsg);
    return out;
}

}  // namespace

void appendDegradedRow(std::string_view db_name, long long project_id, std::string_view table,
                        std::string_view reason, std::string_view payload) {
    try {
        const std::string dir = paths::logsRoot() + "/db";
        paths::ensureDir(dir, nullptr);
        const std::string file = dir + "/" + safePart(db_name) + "." + std::to_string(project_id) +
                                 "." + safePart(table) + ".log";
        std::lock_guard<std::mutex> lk(g_degradeMutex);
        std::ofstream f(file, std::ios::app | std::ios::binary);
        if (!f) return;
        f << "[" << memoc::util::nowIso8601() << "] reason=" << reason << " payload=" << payload << "\n";
    } catch (...) {
    }
}

void degradeStoreWrite(const StorageEvent& ev, const std::string& route, const std::string& reason) {
    const std::size_t slash = route.find('/');
    const std::string store = slash == std::string::npos ? route : route.substr(0, slash);
    const std::string table = tableOfStore(store);
    const long long pid = ev.ctx.project_id;
    memoc::util::logWarn("写库失败（已降级落盘，不判对话失败）: route=" + route +
                         " reason=" + reason + " file=logs/db/project." + std::to_string(pid) +
                         "." + table + ".log");
    appendDegradedRow("project", pid, table, reason, payloadOf(ev));
}

}  // namespace agent::storage::product::bridge
