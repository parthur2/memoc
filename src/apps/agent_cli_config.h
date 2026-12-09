// apps/agent_cli_config.h —— agent_cli 的配置读写子命令（registry.db 的配置表）
// 通用通道：agent_config / base_config 两张表，按 keypath + keyname 寻址。
// web_search 的引擎配置（agent.tool.web.engine.<id>.*）就是靠它写的，不用手改库。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace agent_cli {

/// 配置子命令的动作。
enum class CfgAction { None, Get, Set, SetJson, List, Del };

/// 配置子命令的参数（命令行解析后交给 runConfigCmd）。
struct CfgArgs {
    CfgAction action = CfgAction::None;
    bool base_table = false;   // false = agent_config，true = base_config
    std::string keypath;
    std::string keyname;
    std::string value;
    std::string json;          // SetJson 用：{"keyname":"value",...}
    std::string error;         // 解析失败时的原因
};

/// 判断 flag 是否是配置子命令（--cfg-get/--cfg-set/--cfg-set-json/--cfg-list/--cfg-del）。
/// 参数：flag = 命令行参数。
bool isConfigFlag(const std::string& flag);

/// 解析配置子命令的参数（flag 之后紧跟的若干个位置参数）。
/// 参数：flag = 子命令 flag；argv = 全部参数；i = 游标（指向 flag）；out = 出参。
/// 返回 false = 参数不足（原因写进 out->error）。
bool parseConfigCmd(const std::string& flag, const std::vector<std::string>& argv,
                    size_t* i, CfgArgs* out);

/// 执行配置子命令。返回 0 = 成功，非 0 = 失败（原因写进 err）。
/// 参数：args = 子命令参数；storage_path = 存储根（空 = 默认）；err = 错误原因。
int runConfigCmd(const CfgArgs& args, const std::string& storage_path, std::string* err);

/// 配置子命令的用法文本（打印到 stderr）。
std::string configUsage();

}  // namespace agent_cli
