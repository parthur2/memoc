// midware/ui_config.cpp —— 桌面端配置（base_config 表 ui.* 段）加载器 + 写入（D25）
// Worker-7 迁移:ConfigStore + 底层 registry DB 入口改到 midware 适配层
// （内部走新 Storage facade）。
#include "ui_config.h"

#include "support/json_mini.h"        // json_mini（settingsJson 用）
#include "midware/_util/midware_storage.h"   // midware::ConfigStore / midware::paths

#include <string>
#include <utility>
#include <vector>

namespace midware {

namespace {

// dotted-key（前端契约）→ base_config (keypath, keyname)。
// 已知键集合：加载器认的就在这批；写回也只认这批，避免把未知键瞎改。
struct UiKeyMap {
    const char* dotted;    // 前端/回包显示形态
    const char* keypath;   // base_config.keypath
    const char* keyname;   // base_config.keyname
};

constexpr UiKeyMap kKnownKeys[] = {
    {"ui.layout",                 "ui",           "layout"},
    {"ui.z3_split",               "ui",           "z3_split"},
    {"ui.rail_width",             "ui",           "rail_width"},
    {"ui.theme",                  "ui",           "theme"},
    // 窗口圆角（Win11 DWM）：round=系统 8px / square=直角。
    {"ui.window_corner",          "ui",           "window_corner"},
    {"ui.language",               "ui",           "language"},
    {"ui.history_page_size",      "ui",           "history_page_size"},
    // 文档/代码查看区的统一字号（px，字符串存以支持 13.5 这类半档位）。
    {"ui.viewer_font_px",         "ui",           "viewer_font_px"},
    // 左栏项目组的展开/收缩记忆（JSON 字符串）。与 ui.rail_width 同类：本机 UI 偏好。
    {"ui.rail_expanded",          "ui",           "rail_expanded"},
    {"logs.trace",                "ui.logs",      "trace"},
    {"logs.tool",                 "ui.logs",      "tool"},
    {"logs.request",              "ui.logs",      "request"},
    {"logs.response",             "ui.logs",      "response"},
    {"logs.content",              "ui.logs",      "content"},
    {"logs.msg",                  "ui.logs",      "msg"},
    {"logs.loop",                 "ui.logs",      "loop"},
    {"logs.warn",                 "ui.logs",      "warn"},
    {"retention.session_days",    "ui.retention", "session_days"},
    {"retention.log_days",        "ui.retention", "log_days"},
    {"retention.orphan_log_days", "ui.retention", "orphan_log_days"},
    {"retention.oplogs_max_rows", "ui.retention", "oplogs_max_rows"},
    {"session.max_running",       "ui.session",   "max_running"},
    {"events.prefer",             "ui.events",    "prefer"},
    {"events.fallback_ms",        "ui.events",    "fallback_ms"},
};

const UiKeyMap* findKnownKey(const std::string& k) {
    for (const auto& m : kKnownKeys)
        if (k == m.dotted) return &m;
    return nullptr;
}

// ui.* 段：布局/分栏/主题/字号/左栏记忆（本机界面偏好）。
void loadUiSection(const ConfigStore& cs, UiConfig& cfg, CfgDiag* d) {
    cfg.ui_layout     = cs.getEnum("ui", "layout", cfg.ui_layout,
                                   {"studio", "focus", "compact"}, d, "ui.layout");
    cfg.ui_z3_split   = cs.getIntClamped("ui", "z3_split", cfg.ui_z3_split,
                                         30, 80, d, "ui.z3_split");
    cfg.ui_rail_width = cs.getIntClamped("ui", "rail_width", cfg.ui_rail_width,
                                         160, 640, d, "ui.rail_width");
    cfg.ui_theme      = cs.getEnum("ui", "theme", cfg.ui_theme,
                                   {"dark", "light"}, d, "ui.theme");
    // 窗口圆角：round=系统 8px（DWM 圆角偏好）/ square=直角。
    cfg.ui_window_corner = cs.getEnum("ui", "window_corner", cfg.ui_window_corner,
                                      {"round", "square"}, d, "ui.window_corner");
    // 界面语言（zh / en）：中文 ⇒ 版本与下载源优先国内镜像；英文 ⇒ GitHub 原址。
    cfg.ui_language   = cs.getEnum("ui", "language", cfg.ui_language,
                                   {"zh", "en"}, d, "ui.language");
    cfg.ui_history_page_size = cs.getIntClamped("ui", "history_page_size",
                                                cfg.ui_history_page_size, 1, 200, d,
                                                "ui.history_page_size");
    // 查看区统一字号（px）：字符串存（支持 13.5 半档位）⇒ 这里只做「能解析成数」的钳位。
    cfg.ui_viewer_font_px = cs.getStr("ui", "viewer_font_px", cfg.ui_viewer_font_px, d,
                                      "ui.viewer_font_px");
    // 左栏项目组展开/收缩记忆：JSON 字符串（{"0":false,"12":true}）。
    // 空串 = 没有记忆（首次使用）⇒ 前端走默认规则，不当成"全部折叠"。
    cfg.ui_rail_expanded = cs.getStr("ui", "rail_expanded", cfg.ui_rail_expanded, d,
                                     "ui.rail_expanded");
}

// ui.logs.* 段：各路日志开关（对新会话生效）。
void loadLogsSection(const ConfigStore& cs, UiConfig& cfg, CfgDiag* d) {
    cfg.logs_trace    = cs.getBool("ui.logs", "trace", cfg.logs_trace, d, "logs.trace");
    cfg.logs_tool     = cs.getBool("ui.logs", "tool", cfg.logs_tool, d, "logs.tool");
    cfg.logs_request  = cs.getBool("ui.logs", "request", cfg.logs_request, d, "logs.request");
    cfg.logs_response = cs.getBool("ui.logs", "response", cfg.logs_response, d, "logs.response");
    cfg.logs_content  = cs.getBool("ui.logs", "content", cfg.logs_content, d, "logs.content");
    cfg.logs_msg      = cs.getBool("ui.logs", "msg", cfg.logs_msg, d, "logs.msg");
    cfg.logs_loop     = cs.getBool("ui.logs", "loop", cfg.logs_loop, d, "logs.loop");
    cfg.logs_warn     = cs.getBool("ui.logs", "warn", cfg.logs_warn, d, "logs.warn");
}

// ui.retention.* 段：会话/日志/孤儿日志保留天数与 oplogs 行数上限。
void loadRetentionSection(const ConfigStore& cs, UiConfig& cfg, CfgDiag* d) {
    cfg.retention_session_days   = cs.getIntClamped("ui.retention", "session_days",
                                                    cfg.retention_session_days, 0, 3650, d, "retention.session_days");
    cfg.retention_log_days       = cs.getIntClamped("ui.retention", "log_days",
                                                    cfg.retention_log_days, 0, 3650, d, "retention.log_days");
    cfg.retention_orphan_log_days = cs.getIntClamped("ui.retention", "orphan_log_days",
                                                     cfg.retention_orphan_log_days, 0, 3650, d, "retention.orphan_log_days");
    cfg.retention_oplogs_max_rows = cs.getIntClamped("ui.retention", "oplogs_max_rows",
                                                     cfg.retention_oplogs_max_rows, 0, 1000000, d,
                                                     "retention.oplogs_max_rows");
}

// ui.session / ui.events 段：并发上限与事件通道偏好（热应用）。
void loadRuntimeSection(const ConfigStore& cs, UiConfig& cfg, CfgDiag* d) {
    cfg.session_max_running = cs.getIntClamped("ui.session", "max_running",
                                               cfg.session_max_running, 1, 16, d, "session.max_running");
    cfg.events_prefer       = cs.getEnum("ui.events", "prefer", cfg.events_prefer,
                                         {"auto", "bridge", "sse"}, d, "events.prefer");
    cfg.events_fallback_ms  = cs.getIntClamped("ui.events", "fallback_ms",
                                               cfg.events_fallback_ms, 100, 60000, d, "events.fallback_ms");
}

}  // namespace

UiConfig UiConfig::loadOrDefault() {
    UiConfig cfg;

    // Worker-7:从 agent::db::registry() 拿 Db& + 构造 ConfigStore 改成
    // midware::ConfigStore —— 它内部固定表(Base)+ 走新 Storage facade。
    const auto& st_ref = midware::Store::instance();
    if (!st_ref.ok()) {
        cfg.diag.source = "default(库打不开)";
        return cfg;
    }
    midware::ConfigStore cs(midware::CfgTable::Base);
    std::string se;
    cs.ensureSchema(&se);

    cfg.diag.source = "db: " + midware::paths::registryDb(midware::paths::storageRoot());
    CfgDiag* d = &cfg.diag;

    loadUiSection(cs, cfg, d);
    loadLogsSection(cs, cfg, d);
    loadRetentionSection(cs, cfg, d);
    loadRuntimeSection(cs, cfg, d);

    return cfg;
}

std::string settingsJson(const UiConfig& cfg) {
    using json_mini::Value;
    Value o = Value::makeObject();
    o.obj["version"] = Value::makeNumber(cfg.version);
    o.obj["ui.layout"] = Value::makeString(cfg.ui_layout);
    o.obj["ui.z3_split"] = Value::makeNumber(cfg.ui_z3_split);
    o.obj["ui.rail_width"] = Value::makeNumber(cfg.ui_rail_width);
    o.obj["ui.theme"] = Value::makeString(cfg.ui_theme);
    o.obj["ui.window_corner"] = Value::makeString(cfg.ui_window_corner);
    o.obj["ui.language"] = Value::makeString(cfg.ui_language);
    o.obj["ui.history_page_size"] = Value::makeNumber(cfg.ui_history_page_size);
    o.obj["ui.viewer_font_px"] = Value::makeString(cfg.ui_viewer_font_px);
    o.obj["ui.rail_expanded"] = Value::makeString(cfg.ui_rail_expanded);
    o.obj["logs.trace"] = Value::makeBool(cfg.logs_trace);
    o.obj["logs.tool"] = Value::makeBool(cfg.logs_tool);
    o.obj["logs.request"] = Value::makeBool(cfg.logs_request);
    o.obj["logs.response"] = Value::makeBool(cfg.logs_response);
    o.obj["logs.content"] = Value::makeBool(cfg.logs_content);
    o.obj["logs.msg"] = Value::makeBool(cfg.logs_msg);
    o.obj["logs.loop"] = Value::makeBool(cfg.logs_loop);
    o.obj["logs.warn"] = Value::makeBool(cfg.logs_warn);
    o.obj["retention.session_days"] = Value::makeNumber(cfg.retention_session_days);
    o.obj["retention.log_days"] = Value::makeNumber(cfg.retention_log_days);
    o.obj["retention.orphan_log_days"] = Value::makeNumber(cfg.retention_orphan_log_days);
    o.obj["retention.oplogs_max_rows"] = Value::makeNumber(cfg.retention_oplogs_max_rows);
    o.obj["session.max_running"] = Value::makeNumber(cfg.session_max_running);
    o.obj["events.prefer"] = Value::makeString(cfg.events_prefer);
    o.obj["events.fallback_ms"] = Value::makeNumber(cfg.events_fallback_ms);
    o.obj["_source"] = Value::makeString(cfg.diag.source);
    return json_mini::dump(o);
}

bool applySettingsToStore(const std::vector<std::pair<std::string, std::string>>& kv,
                          std::vector<std::string>* applied,
                          std::vector<std::string>* not_found,
                          std::string* err) {
    const auto& st_ref = midware::Store::instance();
    if (!st_ref.ok()) {
        if (err) *err = "配置表打不开";
        return false;
    }
    midware::ConfigStore cs(midware::CfgTable::Base);
    std::string se;
    cs.ensureSchema(&se);

    bool okAll = true;
    for (const auto& item : kv) {
        const UiKeyMap* m = findKnownKey(item.first);
        if (!m) {
            if (not_found) not_found->push_back(item.first);
            continue;
        }
        std::string werr;
        if (cs.setRaw(m->keypath, m->keyname, item.second, "", &werr)) {
            if (applied) applied->push_back(item.first);
        } else {
            if (not_found) not_found->push_back(item.first);
            if (err && err->empty()) *err = werr;
            okAll = false;
        }
    }
    return okAll;
}

} // namespace midware
