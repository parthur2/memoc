// builtin/proc/proc_slot.h —— 进程运行槽位（slot）：状态登记 + 输出收集。
// 与 proc_tools 的工具语义解耦：这里只管「一个被启动的进程，它的输出存哪、留多少、状态如何」。
#pragma once

#include <cstddef>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>

#include "infra/entity/context.h"

namespace agent::infra::builtin::proc_slot {

// 一个被启动进程对应的槽位。proc_tools 的进程表按 pid 引用它。
struct Slot {
    std::mutex mu;
    std::string out;                       // 已收集到的输出（stdout+stderr 合并；已转 UTF-8；超限只保留最新）
    std::string pending;                   // 跨块残留的原始字节（半截多字节字符，等下一块拼上再解码）
    size_t out_limit = 0;                  // 保留上限(字节)，0 = 不限
    bool out_truncated = false;            // 是否发生过截断（更早的输出已被丢弃）
    std::ofstream log_ofs;                 // log_file 句柄（未指定 log_file 时不开）
    std::string log_path;                  // log_file 绝对路径（回报给模型，供 file_read 读）
    bool done = false;                     // 进程是否已退出
    bool abnormal = false;                 // 是否异常退出
    unsigned long exit_code = 0;           // 退出码
    unsigned long pid = 0;                 // 进程 id
    std::string exe;                       // 可执行文件路径
    std::string cwd;                       // 工作目录
    std::string start_time;                // 启动时间
    std::string label;                     // 业务描述（如实际执行的命令行）
};

// 取（或建）某 pid 的槽位；create=false 且查不到时返回 nullptr。
std::shared_ptr<Slot> of(unsigned long pid, bool create);

// 追加一段输出并按上限裁剪：超限时**丢弃最旧的、只保留最新**的一段。
// chunk 是子进程原始字节（cmd.exe 用 OEM 代码页）；本函数流式转成 UTF-8，跨块字符不切坏，
// 裁剪点对齐 UTF-8 字符边界。返回本块转换后的 UTF-8 文本（落盘复用同一份）。
// 调用方必须已持有 slot->mu。
std::string append(Slot* slot, const std::string& chunk);

// 预打开一个日志文件（进程启动**前**调用）：开不了就别启动进程，不留没日志的野进程。
// 成功返回 true，句柄交给调用方在启动成功后移进槽位。
bool prepareLog(const std::string& abs_path, std::ofstream* out);

// 关闭并 flush 日志句柄（进程退出时调，保证落盘完整）。
void closeLog(Slot* slot);

// 输出保留上限：ctx 优先（registry 的 agent.tool.proc.output_max_kb 可配），
// <=0 时用缺省 kProcOutputMaxBytes。
size_t limitOf(const AgentContext& ctx);

}  // namespace agent::infra::proc_slot
