// utils/support/warn_log.h —— warn.log 落盘：进程级默认路径 + 按会话路由到各自文件。
// 三个入口（setWarnLog / setWarnEnabled / logWarn）是全模块唯一的警告落盘通道，调用方在 catch 里直接调。
#pragma once

#include <string>

namespace memoc::util {

// 关闭后所有 logWarn 静默（对应 llmlog.warn 开关）。
void setWarnEnabled(bool on);

// 设置进程级 warn 文件路径；path 为空时回落 "warn.log"。线程安全。
void setWarnLog(const std::string& path);

// 登记「路由键 → 本会话 warn 文件」。route_key 或 path 为空表示注销该键。线程安全。
void setSessionWarnLog(const std::string& route_key, const std::string& path);

// 会话路由键：优先 conversation_id；为空时退化为 warn_log_path。仅作登记表键，不参与语义判定。
std::string warnRouteKey(const std::string& conversation_id, const std::string& warn_log_path);

// 写进程级 warn 文件（启动期 / 配置期 / 无会话语境的调用点）。
void logWarn(const std::string& message);

// route_key 已登记则写该会话文件；未登记则回落 logWarn(message)。
void logWarn(const std::string& route_key, const std::string& message);

}  // namespace memoc::util
