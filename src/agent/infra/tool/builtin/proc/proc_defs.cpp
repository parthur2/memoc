// builtin/proc/proc_defs.cpp —— proc_* 四个工具的定义（ToolDef 常量块）。
// 单独成 TU 的原因：ToolDef 里的大段描述文案让 proc.cpp 逼近 30KB 上限；
//   本 TU 无业务逻辑、只有常量 ⇒ 拆出是纯文本搬迁、零语义变化。
#include "infra/tool/builtin/proc/proc.h"

namespace agent::infra::builtin::proc {

// 4 个子程序工具的 ToolDef（进程级基线，所有 session 共享）。
std::vector<ToolDef> defs() {
    return {
        {"proc_run",
         "启动子程序：启动一个子程序并按需等待其结束。exe=可执行文件路径（不含路径分隔符时按 PATH 查找）；"
         "args=命令行参数串；cwd=工作目录（默认项目目录）；wait=true 等待结束、false 立即返回 pid；"
         "timeout_ms=最多等多少毫秒——**不传就是无限等**（适合确定会结束的命令）；"
         "等待超时会把该进程及其子进程一并终止。"
         "后台长跑请显式传 wait=false。"
         "log_file=可选，把输出同时写到这个文件（相对路径按工作目录解析）；"
         "长跑程序建议传，否则输出只留在内存里（超上限后只保留最新一段）。"
         "返回 {pid, exit_code, timed_out, output, exe, cwd, start_time, log_file}；"
         "pid 可直接用于 proc_kill / proc_status。",
         R"({"type":"object","properties":{)"
         R"("exe":{"type":"string"},)"
         R"("args":{"type":"string"},)"
         R"("cwd":{"type":"string"},)"
         R"("wait":{"type":"boolean"},)"
         R"("timeout_ms":{"type":"number"},)"
         R"("log_file":{"type":"string"})"
         R"(},"required":["exe"]})"},
        {"proc_kill",
         "终止指定 pid 的子程序（只允许终止当前会话启动的程序）。pid 来自 processlist 块或 proc_run 返回值。"
         "tree 默认 true —— 连同它启动的子进程一起杀；传 false 只杀该进程本身。",
         R"({"type":"object","properties":{"pid":{"type":"number"},"tree":{"type":"boolean"}},"required":["pid"]})"},
        {"proc_status",
         "查询指定 pid 子程序的状态与已产生的输出。pid 来自 processlist 块或 proc_run 返回值。"
         "timeout_ms=等待该进程退出的毫秒数（<=0 立即返回当前状态）。"
         "返回里的 log_file 是该进程的日志落盘路径（proc_run 传过 log_file 才有），"
         "完整日志用 file_read 读那个文件；内存里的 output 只保留最新一段。",
         R"({"type":"object","properties":{"pid":{"type":"number"},"timeout_ms":{"type":"number"}},"required":["pid"]})"},
        {"proc_list",
         "列出当前会话正在运行的子程序（pid / 程序 id / 启动时间 / 程序位置）。",
         R"({"type":"object","properties":{}})"},
    };
}

}  // namespace agent::infra::builtin::proc
