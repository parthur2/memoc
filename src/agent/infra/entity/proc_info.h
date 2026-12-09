// infra/entity/proc_info.h —— 运行中子程序的信息（纯数据层，product 可直接 include）
// 形态来源 = utils/process 的 Proc，经 infra/tool/proc_tools 归一后喂给 prompt 渲染。
#pragma once

#include <string>

namespace agent::infra {

struct ProcInfo {
    long long pid       = 0;      // 进程 id（可直接用于 kill / 等待）
    std::string proc_id;          // 程序 id（可执行文件名，如 cmd.exe）
    std::string start_time;       // 启动时间（YYYY-MM-DD HH:MM:SS）
    std::string exe_path;         // 程序位置（可执行文件完整路径）
    std::string cwd;              // 工作目录
    std::string state;            // 运行中 / 已退出(正常) / 已退出(异常)
    long long exit_code  = 0;     // 退出码（未退出时为 0）
    bool running         = false; // 是否仍在运行
    std::string label;            // 信息（实际执行的命令 / 用途描述）
    std::string output;           // 已收集到的输出（仅工具查询时填充）
};

}  // namespace agent::infra
