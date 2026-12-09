// apps/agent_cli_toastlog.h —— agent_cli 的提示日志只读查询子命令（registry.db.toast_log）
// 用法：agent_cli --toast-log [条数] [--category <分类>]
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace agent_cli {

/// 提示日志子命令的参数（命令行解析后交给 runToastLogCmd）。
struct ToastLogArgs {
    bool        active = false;   ///< 是否走本子命令
    int         limit = 50;        ///< 取最近多少条
    std::string category;          ///< 分类过滤（空 = 不过滤）
    std::string error;             ///< 解析失败时的原因
};

/// 判断 flag 是否是提示日志子命令（--toast-log）。
/// 参数：flag = 命令行参数。
bool isToastLogFlag(const std::string& flag);

/// 解析提示日志子命令的参数（flag 之后可选 [条数] 与 --category <分类>）。
/// 参数：flag = 子命令 flag；argv = 全部参数；i = 游标（指向 flag）；out = 出参。
/// 返回 false = 参数非法（原因写进 out->error）。
bool parseToastLogCmd(const std::string& flag, const std::vector<std::string>& argv,
                      size_t* i, ToastLogArgs* out);

/// 执行提示日志查询。返回 0 = 成功，非 0 = 失败（原因写进 err）。
/// 参数：args = 子命令参数；storage_path = 存储根（空 = 默认）；err = 错误原因。
int runToastLogCmd(const ToastLogArgs& args, const std::string& storage_path, std::string* err);

/// 提示日志子命令的用法文本（打印到 stderr）。
std::string toastLogUsage();

}  // namespace agent_cli
