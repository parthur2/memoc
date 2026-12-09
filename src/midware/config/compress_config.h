// midware/config/compress_config.h —— compress.yaml（内部机制：上下文压缩）的读 / 写 / 恢复默认
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace midware::compress_config {

// 设置页「上下文」页看到的配置视图。
struct ConfigView {
    std::string path;                                        // yaml 的绝对路径
    std::string system;                                      // system 模板正文（可编辑）
    std::string prompt;                                      // prompt 模板正文（可编辑）
    bool        enabled = false;                             // 压缩总开关（真源 = base_config 的 compress.enabled；只读）
    int         threshold_ratio = 0;                         // 触发压缩的上下文占用比例（%；真源 = base_config 的 compress.threshold_ratio；只读）
    double      temperature = 0.0;                            // 内部调用温度（只读）
    std::vector<std::pair<std::string, std::string>> params; // 其它参数（只读展示）
};

// compress.yaml 的绝对路径：<exeDir>/.memoc/agent/compress.yaml
// （与装配期登记内部机制时用的是同一个路径 —— 见 midware/config/agent_config.cpp）。
std::string configPath();

// 读当前配置（读文件 + 解析）。文件缺失 / 解析失败 ⇒ false 且 err 非空。
bool readConfig(ConfigView* out, std::string* err);

// 写回 system / prompt 两段（**只改这两段**；文件里的注释、其它参数、键序原样保留）
// + 重载内部机制注册表 ⇒ **立即对真实对话的压缩生效**（压缩每次触发时读注册表当前值）。
// 首次写入前会留一份出厂快照（<同名>.bak），供 restoreDefault() 恢复。
bool writeConfig(const std::string& system, const std::string& prompt, std::string* err);

// 恢复出厂版本（= 首次写入前的快照 .bak）并重载注册表。没有快照 ⇒ false（err 说明）。
bool restoreDefault(std::string* err);

}  // namespace midware::compress_config
