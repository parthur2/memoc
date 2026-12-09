// midware/_util/toast_log_sink.h —— 提示/事件落库的**统一公共入口**
#pragma once

#include <string>
#include <string_view>

namespace midware {

/// 落一条提示/事件到 registry.db.toast_log。
/// 参数：source = 来源（ui / render / cli）；category = 分类（toast / render_crash /
///       render_recover）；level = 级别（info / warn / error）；message = 正文（原样）；
///       extra = 附加信息 JSON 文本（可空）。
/// 🔴 落库失败**只记日志不抛**：提示写不进去不该影响主流程（前端 toast 已取消显示，
///    这条路径任何时候都不能把异常抛回 UI 线程）。
void logNotice(std::string_view source, std::string_view category, std::string_view level,
               std::string_view message, std::string_view extra = std::string_view());

}  // namespace midware
