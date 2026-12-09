// project_bridge_ui.cpp —— 桌面壳域：ui.* 配置读写、保留期清扫、软删会话硬清、窗口标题更新。
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"
#include "../config/registry_store.h"
#include "../config/agent_config.h"
#include "../_util/text_truncate.h"
#include "../config/ui_config.h"
#include "../exec/desktop_shell.h"  // M9：窗口标题更新（与窗口层解耦的 sink）
#include "../config/session_store.h"  // M11：sweep_now 保留期清扫
#include "../config/provider_store.h" // 模型供应商 / 端点 / 模型库门面（存 registry.db）
#include "../uipc/model_cmd.h"         // 模型管理 12 条命令的**唯一词表**（命令名 / 字段名 / reason）
#include "model_url.h"                 // modelsEndpointOf：聊天端点 → models 端点（纯函数）
#include "support/http_client.h"       // llm_fetch_models 的 GET
#include "support/text_util.h"

#include "support/json_mini.h"   // 真源路径（不走 build/shim 副本，避免同 TU 双份定义）

#include <cmath>
#include <chrono>    // llm_test_chat 的耗时（elapsed_ms）
#include <cstdint>   // intptr_t（ShellExecuteW 的返回值判据）
#include <cstdio>    // snprintf（renderScalar 的数字格式化，保留小数）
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

std::string renderScalar(const Value& v) {
    // 把 JSON 标量渲染成 base_config 里可写回的文本：
    //   Number → 数字文本；Bool → true/false；String → 原样（空串写成 ""）；Null → ""。
    // 只用于 ui.* 段**已知键**（取值都是 studio/dark/auto/数字/布尔/路径），不含 '#'，故裸写安全。
    // 🔴 数字**不能**按 long long 输出（13.5 会被截成 13）⇒ 用 %.15g 保留小数
    //    （查看区字号 ui.viewer_font_px 支持 13.5 这种半档位）。
    switch (v.type) {
        case Value::Number: {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.15g", v.num);
            return std::string(buf);
        }
        case Value::Bool:   return v.b ? "true" : "false";
        case Value::String: return v.str.empty() ? std::string("\"\"") : v.str;
        default:            return "\"\"";
    }
}

// read_ui_config —— SettingsModal 读后端（base_config 表 ui.* 键段）。回 { ok, values:{...} }。
std::string cmdReadUiConfig(int reqId) {
    midware::UiConfig cfg = midware::UiConfig::loadOrDefault();
    Value o = obj();
    o.obj["values"] = json_mini::parse(midware::settingsJson(cfg));
    return okRes(std::move(o), reqId);
}

// write_ui_config { values: { "<段.键>": <值>, ... } } —— 逐键 UPSERT 进 base_config 表。
// 🔴 请求字段名 `values` 与前端的 `writeUiConfig(patch)` 一致（uiconfig.js 已按此拼包）。
// 🔴 写入 = ConfigStore::setRaw（只动 val + lastupdate；desc/createtime 保留）——
std::string cmdWriteUiConfig(const Value& a, int reqId) {
    const Value* s = a.get("values");
    if (!s || !s->isObject()) return errRes("write_ui_config: 缺 values 对象", reqId);
    std::vector<std::pair<std::string, std::string>> kv;
    kv.reserve(s->obj.size());
    for (const auto& it : s->obj) kv.emplace_back(it.first, renderScalar(it.second));

    std::vector<std::string> applied, notFound;
    std::string e;
    if (!midware::applySettingsToStore(kv, &applied, &notFound, &e))
        return errRes(e.empty() ? "write_ui_config 写库失败" : e, reqId);

    // 窗口圆角是「窗体级」设置（前端改不动）⇒ 写库后立刻通知窗口层重设 DWM 圆角。
    for (const auto& k : applied) {
        if (k == "ui.window_corner") {
            midware::UiConfig cur = midware::UiConfig::loadOrDefault();
            midware::NotifyWindowCorner(cur.ui_window_corner);
            break;
        }
    }

    midware::UiConfig cfg = midware::UiConfig::loadOrDefault();
    Value o = obj();
    o.obj["applied"]    = arrOf(strs(applied));
    o.obj["not_found"]  = arrOf(strs(notFound));
    o.obj["values"]     = json_mini::parse(midware::settingsJson(cfg));
    return okRes(std::move(o), reqId);
}

// sweep_now { log_days?, session_days?, orphan_log_days? } —— SettingsModal 的「立即清扫」按钮。
// 四个参数缺省时用配置表 ui.retention.* 的当前值。回 { ok, log_rows_deleted, sessions_deleted,
// log_dirs_trashed, orphan_rows_deleted, vacuumed }。库打不开 → ok:false（如实回失败，不是"扫了 0 条"）。
std::string cmdSweepNow(const Value& a, int reqId) {
    midware::UiConfig cfg = midware::UiConfig::loadOrDefault();
    const int log_days     = static_cast<int>(getLL(a, "log_days", cfg.retention_log_days));
    const int session_days = static_cast<int>(getLL(a, "session_days", cfg.retention_session_days));
    const int orphan_days  = static_cast<int>(getLL(a, "orphan_log_days", cfg.retention_orphan_log_days));
    std::string e;
    midware::session_store::SweepResult r =
        midware::session_store::sweepNow(log_days, session_days, orphan_days, &e);
    if (!e.empty()) return errRes("sweep_now 失败: " + e, reqId);
    Value o = obj();
    o.obj["log_rows_deleted"]   = num(r.log_rows_deleted);
    o.obj["sessions_deleted"]   = num(r.sessions_deleted);
    o.obj["log_dirs_trashed"]   = num(r.log_dirs_trashed);
    o.obj["orphan_rows_deleted"] = num(r.orphan_rows_deleted);
    o.obj["vacuumed"]           = boolean(r.vacuumed);
    return okRes(std::move(o), reqId);
}

// purge_deleted_sessions { project_id } —— 项目详情对话框「清理残留数据」按钮（一键执行，不确认）。
std::string cmdPurgeDeletedSessions(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    if (pid < 0) return errRes("purge_deleted_sessions: 缺 project_id", reqId);
    midware::session_store::PurgeStat st;
    std::string e;
    if (!midware::session_store::purgeDeletedSessions(pid,                        true, &st, &e))
        return errRes("purge_deleted_sessions 失败: " + (e.empty() ? std::string("unknown") : e), reqId);
    Value o = obj();
    o.obj["messagelist"]   = num(st.messagelist);
    o.obj["roundlist"]     = num(st.roundlist);
    o.obj["toolcalls"]     = num(st.toolcalls);
    o.obj["oplogs"]        = num(st.oplogs);
    o.obj["subagentlist"]  = num(st.subagentlist);
    o.obj["conversationlist"] = num(st.conversationlist);
    o.obj["total"]         = num(st.total());
    return okRes(std::move(o), reqId);
}

// set_window_project_title { project_name } —— M9：把窗口标题改成「memoc — <项目名>」。
// project_name 为空 → 只显示 "memoc"。窗口层未注册 sink（非 Windows）时 no-op（仍回 ok）。
std::string cmdSetWindowProjectTitle(const Value& a, int reqId) {
    const std::string name = getStr(a, "project_name");
    midware::NotifyWindowProjectTitle(name);
    Value o = obj();
    o.obj["project_name"] = str(name);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
