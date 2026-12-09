// midware/ui_config.h —— 桌面端专属配置（base_config 表 ui.* 键段）
// storage.root 为自举键不入库（env MEMOC_STORAGE_ROOT 优先）。
// Worker-7:CfgDiag 类型从旧 storage 改到 midware::CfgDiag。
#pragma once

#include "midware/_util/midware_storage.h"   // midware::CfgDiag

#include <string>
#include <utility>
#include <vector>

namespace midware {

// 桌面端运行期配置。字段名与默认值即契约（默认值与 config_defaults.h 的 ui.* 段一致）。
struct UiConfig {
    // ---- version（保留字段：库表无此键，恒为 1；仅 settingsJson 回包兼容旧前端）----
    int version = 1;

    // ---- 界面 / 布局（keypath=ui；改完即生效，无需重启）----
    std::string ui_layout = "studio";   // studio | focus | compact（非法回落 studio）
    int         ui_z3_split = 60;       // Z3 左右分栏：左 Conv 占百分比；钳 [30,80]
    int         ui_rail_width = 260;    // Z0 Rail 宽度（px）；钳 [160,640]
    std::string ui_theme = "dark";      // dark | light（非法回落 dark）
    // 窗口圆角（Win11 DWM 裁剪）：round（系统 8px）| square（直角）；非法回落 round。
    //   · 落 base_config 的 ui 段（本机 UI 偏好），与 ui.theme 同类。
    //   · 改完即生效：写入时窗口层立即重设（DWM 属性，改一下就变，不用重启）。
    //   · Win10 无此属性 ⇒ 自动退化为直角（不是配置问题，是系统不支持）。
    std::string ui_window_corner = "round";
    // 界面语言：zh（中文）| en（English）（非法回落 zh）。
    // 🔴 不只是界面文案：中文 ⇒ 版本/下载源优先走国内镜像，英文 ⇒ 走 GitHub 原址。
    std::string ui_language = "zh";
    // 切换会话默认加载的最近消息条数（load_session_history 的 max_msgs），翻页每页同此数。
    int         ui_history_page_size = 5;
    // 文档/代码查看区（项目浏览预览）的**统一字号**（px，字符串存，允许 0.5 步进）。
    //   · 下限 13.5（用户口径：最小 13.5px）；上限 32。
    //   · 存字符串而非整数 —— 13.5 / 14.5 这类半档位用 int 存不下。
    //   · 落 base_config 的 ui 段（与 ui.rail_width 同类：本机 UI 偏好）。
    std::string ui_viewer_font_px = "13.5";
    // 左栏「项目组」的展开/收缩记忆（JSON 字符串，如 {"0":false,"12":true}）：
    //   · key = 组 id（project_id；0 = 未指定项目组 inbox）
    //   · val = 该组是否展开（true/false）
    //   · **只记用户显式操作过的组**；没记过的组走默认规则（单项目 ⇒ 展开，多项目 ⇒ 折叠，
    //     inbox ⇒ 折叠）⇒ 新加的项目不受历史影响。
    // 🔴 放 base_config 的 ui 段（与 ui.rail_width 同类：本机 UI 偏好），**不放 projectlist** ——
    //   projectlist 是业务表（项目在哪/几个会话/路径还在吗），且未指定项目组在 projectlist 里
    //   **没有行**（契约：未指定项目不注册 projectlist 行）⇒ 放那儿天生覆盖不全。
    std::string ui_rail_expanded;

    // ---- 日志开关（keypath=ui.logs；对新会话生效）----
    bool logs_trace = false;            // → llm_trace.jsonl
    bool logs_tool = false;             // → llm_tool.jsonl
    bool logs_request = false;          // → llm_request.jsonl
    bool logs_response = false;         // → llm_response.jsonl
    bool logs_content = true;           // → llm_content.log
    bool logs_msg = false;              // → llm_msg.log
    bool logs_loop = true;              // → llm.loop.log（AlertLog 数据源之一）
    bool logs_warn = true;              // → warn.log（AlertLog 数据源之一）

    // ---- 保留期（keypath=ui.retention；下次 sweep() 生效）----
    int retention_session_days = 0;     // 0 = 永久；钳 [0,3650]
    int retention_log_days = 30;        // 钳 [0,3650]
    int retention_orphan_log_days = 7;  // 钳 [0,3650]
    // oplogs 每项目最多保留条数（0 = 不限），打开项目会话时裁剪；钳 [0,1000000]。
    int retention_oplogs_max_rows = 3000;

    // ---- 并发（keypath=ui.session；热应用）----
    int session_max_running = 4;        // 同时运行的会话上限；钳 [1,16]

    // ---- 事件通道（keypath=ui.events；热应用）----
    std::string events_prefer = "auto"; // auto | bridge | sse（非法回落 auto）
    int events_fallback_ms = 3000;      // SSE 兜底阈值；钳 [100,60000]

    // ---- 诊断（--check-config 风格；运行期不读，仅供 RPC 回包说明来源）----
    // Worker-7 迁移:类型从旧 CfgDiag 改到 midware::CfgDiag;
    // 字段 source/present/fallback_used 与旧 CfgDiag 的 source/present/...
    // 语义对齐(clamped/invalid 在 midware 这层未单独追踪,但 diag 仍可用于 settingsJson 标识来源)。
    midware::CfgDiag diag;

    // 只读加载（keypath 前缀 ui.*；内部短连接开 registry.db，幂等播种）。
    static UiConfig loadOrDefault();
};

// 把 cfg 序列化成 JSON 对象（**带类型**：枚举/路径 → string，数值 → number，开关 → bool）。
// 用途：RPC `read_ui_config` 的回包体 `values` 字段（前端 webui/src/lib/uiconfig.js 读 res.values）。
// values 的键是**扁平 dotted-key**（前端契约不变）。
std::string settingsJson(const UiConfig& cfg);

// 把扁平 dotted-key 的新值写进 base_config 表（只认已知键）。
// kv 为 (dotted_key, new_value_text)；applied 收写入成功的键，not_found 收不认识的键。
// 返回 false 时 *err 已填；表中未知行不受影响。
bool applySettingsToStore(const std::vector<std::pair<std::string, std::string>>& kv,
                          std::vector<std::string>* applied,
                          std::vector<std::string>* not_found,
                          std::string* err);

} // namespace midware
