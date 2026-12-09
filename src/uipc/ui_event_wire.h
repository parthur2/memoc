// ui_event_wire.h —— 事件协议的线格式：事件名 / 字段名 / 线格式结构（header-only，零依赖）
// 事件名与字段名只有这一份定义，两侧都 include 它 —— 各写一份、改一边漏一边 = 静默丢字段。
// 未知事件 / 未知字段一律容忍；解析失败返回 t 为空的对象，调用方跳过即可，绝不 throw。
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "support/json_mini.h"

namespace agent::uipc {

// ---------- 事件名（21 种）----------
inline constexpr const char* kEvContent   = "content";    // 流式正文（t 值，与 reasoning 同形）
inline constexpr const char* kEvReasoning = "reasoning";  // 流式思考（t 值）
inline constexpr const char* kEvReq       = "req";        // 一次 LLM 请求
inline constexpr const char* kEvTool      = "tool";       // 一次工具调用结束
inline constexpr const char* kEvLog       = "log";        // 循环日志行
inline constexpr const char* kEvFinish    = "finish";     // 一轮结束
inline constexpr const char* kEvUser      = "user";       // 回显用户消息（否则第一条永不上屏）
inline constexpr const char* kEvRound     = "round";      // 轮开始 / 轮结束
inline constexpr const char* kEvIdle      = "idle";       // 本轮结束、子进程待命
inline constexpr const char* kEvPaths     = "paths";      // 回报真实日志目录 / DB 路径
inline constexpr const char* kEvError     = "error";      // 子进程级错误（异常退出前最后一条）
// ---- tasksteps：`<section tp=tasksteps>` 即时识别（独立模块 llm/section_parse）----
inline constexpr const char* kEvTaskSteps = "tasksteps";  // 最新一份 tasksteps 原文（步骤 title/status）
inline constexpr const char* kEvPermReq   = "perm_req";   // 子 → 父：请求授权（见 §3.3 弹窗）
inline constexpr const char* kEvPermResp  = "perm_resp";  // 父 → 子：授权应答（走 ui_cmd.h 的命令通道）
inline constexpr const char* kEvDiff      = "diff";       // 一次工具调用产生的**逐行**变更
// ---- progress / mode / session_meta / attention / schema ----
inline constexpr const char* kEvProgress    = "progress";     // 长任务进度（编译 / 下载 / 批处理）
inline constexpr const char* kEvMode        = "mode";         // 当前模式变更（build|plan|debug|refactor|test）
inline constexpr const char* kEvSessionMeta = "session_meta"; // 会话元信息（/sessions 列表的列）
inline constexpr const char* kEvAttention   = "attention";    // 需要提醒用户（完成 / 提问 / 出错）
inline constexpr const char* kEvSchema      = "schema";       // 协议版本（据此启用 / 降级新字段）
inline constexpr const char* kEvResultSummary = "result_summary"; // 一轮 run 的最终结果摘要（P1 done 收口用）
// compress：内部机制（上下文压缩）的进行中状态。state = start | end；label = 界面文案。
inline constexpr const char* kEvCompress    = "compress";     // 压缩开始 / 结束
inline constexpr const char* kEvSubAgent   = "subagent";     // 子 Agent 的实时事件（走**父会话**通道）

// 协议版本。接收方用它判断「对面是不是比我会说」：proto > kProtoVersion ⇒ 可能有我不认识的字段
// （按向后兼容规则忽略即可），proto < ⇒ 对面不认识我在用的新字段（降级渲染）。
inline constexpr int kProtoVersion = 1;


// ---------- 字段名（唯一一份）----------
inline constexpr const char* kFT        = "t";             // 事件名
inline constexpr const char* kFSid      = "sid";           // 会话 id（全部事件都带；多会话路由的唯一依据）
inline constexpr const char* kFRound    = "r";             // 轮次（1-based）
inline constexpr const char* kFIndex    = "i";             // 序号（流式分片序号 / 步骤 id）
inline constexpr const char* kFMax      = "max";           // 最大轮数
inline constexpr const char* kFText     = "text";          // 正文 / 日志行
inline constexpr const char* kFUrl      = "url";
inline constexpr const char* kFModel    = "model";
inline constexpr const char* kFAction   = "a";             // 工具名
inline constexpr const char* kFOk       = "ok";            // 成功与否
inline constexpr const char* kFOut      = "out";           // 工具输出（成功时的产物；失败时可能为空）
// 🔴 工具失败原因（errormsg）**独立于 out**：失败的工具常常「没有输出但有原因」
//   （例：file_edit 的 "old_string not found"）—— 复用 out 装错误会让
//   「失败但有 stdout 的工具」（runShell 非零退出仍保留输出）说不清哪段是产物、哪段是错误。
inline constexpr const char* kFToolErr = "err";           // 工具失败原因（成功时为空串）
inline constexpr const char* kFParams   = "p";             // 工具参数（数组）
inline constexpr const char* kFSummary  = "summary";
inline constexpr const char* kFResultSummary = "resultsummary";
inline constexpr const char* kFExit     = "exit";          // 退出码
inline constexpr const char* kFDesc     = "desc";          // 工具名（协议现状：发射端恒填 action；摘要真源是 target）
inline constexpr const char* kFTarget   = "target";        // 主目标：文件路径 / 命令（卡头摘要的真源）
inline constexpr const char* kFMs       = "ms";            // 工具耗时（Step::duration_ms）
inline constexpr const char* kFDl       = "dl";            // 行数净增量（lines_after - lines_before，可为负）
inline constexpr const char* kFDb       = "db";            // 字节增量（bytes_after - bytes_before）
// 🔴 新增 / 删除行数**各自独立**（dl 只是净值：加 3 删 1 ⇒ dl=+2，看不出删了几行）。
//   工具卡的 ± chip 与「变更」页的逐项汇总要的是**两个独立真值**，故单开两个字段。
inline constexpr const char* kFAl       = "al";            // 新增行数（本次改动加了几行）
inline constexpr const char* kFRm       = "rm";            // 删除行数（本次改动删了几行）
inline constexpr const char* kFRun      = "run";           // tool 事件：本次调用**正在进行**（结果事件到达后为 0）
inline constexpr const char* kFLogDir   = "log_dir";       // 真实日志目录（paths 事件）
inline constexpr const char* kFSessionDb= "session_db";    // project.db 绝对路径（paths 事件）
inline constexpr const char* kFPhase    = "phase";         // round 事件：begin | end
inline constexpr const char* kFUsage    = "usage";         // round 事件（phase=end）：本轮 token 用量明细 JSON 原文
                                                          //（落 roundlist.usage 的同一份；口径见 round_usage.md）
inline constexpr const char* kFLevel    = "level";         // log 事件：info | warn | error（空 = 未分级）
inline constexpr const char* kFTps      = "tps";           // content 事件：LLM 流式速率（token/s；0 = 未知，不发该字段）
inline constexpr const char* kFTaskSteps= "tasksteps";     // tasksteps 事件：<section tp=tasksteps> 原文
inline constexpr const char* kFPermId   = "pid";           // 请求 id（单会话内自增；应答按它配对）
inline constexpr const char* kFTool     = "tool";          // perm_req：待授权的工具名
inline constexpr const char* kFPreview  = "preview";       // perm_req：将要发生什么（单行、已截断）
inline constexpr const char* kFDef      = "def";           // perm_req：无人应答时的回落（1=允许；本实现恒 0）
inline constexpr const char* kFChoice   = "choice";        // perm_resp：allow | always | deny
inline constexpr const char* kFFile     = "file";          // diff 事件：目标文件（绝对路径）
inline constexpr const char* kFTrunc    = "trunc";         // diff 事件：行数/行长被截断
inline constexpr const char* kFHunks    = "hunks";         // diff 事件：变更块数组
inline constexpr const char* kFHunkOs   = "os";            // 块内首行的旧文件行号（1-based；0 = 新增）
inline constexpr const char* kFHunkNs   = "ns";            // 块内首行的新文件行号（1-based；0 = 删除）
inline constexpr const char* kFHunkL    = "l";             // 块内行数组
inline constexpr const char* kFDlKind   = "k";             // 行种类：' ' 上下文 / '-' 删除 / '+' 新增
inline constexpr const char* kFDlOld    = "o";             // 该行在旧文件的行号（0 = 无）
inline constexpr const char* kFDlNew    = "n";             // 该行在新文件的行号（0 = 无）
inline constexpr const char* kFDlText   = "t";             // 行文本（无行尾换行；已按列宽上限截断）
// ---- progress / mode / session_meta / attention / schema ----
inline constexpr const char* kFLabel    = "label";         // progress：正在做什么（单行、已截断）
inline constexpr const char* kFCur      = "cur";           // progress：已完成量
inline constexpr const char* kFTotal    = "total";         // progress：总量（0 = 不确定进度 / 不知道分母）
inline constexpr const char* kFModeName = "mode";          // mode：build | plan | debug | refactor | test
inline constexpr const char* kFTitle    = "title";         // session_meta：会话标题
inline constexpr const char* kFMsgs     = "msgs";          // session_meta：消息条数
inline constexpr const char* kFUpd      = "upd";           // session_meta：最后更新时刻（epoch 秒）
inline constexpr const char* kFKind     = "kind";          // attention：done | question | error
inline constexpr const char* kFSound    = "sound";         // attention：1 = 同时响铃 / 发系统通知
inline constexpr const char* kFProto    = "proto";         // schema：协议版本号
inline constexpr const char* kFState    = "state";         // compress：start | end
inline constexpr const char* kFSubId    = "sub";          // subagent 事件：子 Agent 标识
inline constexpr const char* kFSubRound = "sr";           // subagent 事件：子 Agent 自己的轮号
inline constexpr const char* kFSubKind  = "skind";        // subagent 事件：begin|round_begin|content|reasoning|tool|round_end|done
inline constexpr const char* kFNote     = "note";         // tool 事件：悬浮框正文（调度工具的任务书）
inline constexpr const char* kFSubRounds= "subr";         // tool 事件：关联子 Agent 的轮次数
inline constexpr const char* kFSched    = "sched";        // tool 事件：本工具会不会派生子 Agent（true = 会）
inline constexpr const char* kFSubTokens= "stk";          // subagent 事件：该轮 token 消耗（输入+输出；0 = 未知）
inline constexpr const char* kFSubTps   = "stp";          // subagent 事件：该轮输出速度（token/秒；0 = 未知）
// 🔴 tool 事件：本次调用的短唯一标签（去重键）。与 toolcalls.tag 落库值**同一个**标签
//    ⇒ 前端按标签去重（实时行 + 历史行合并时只出一张卡）。
inline constexpr const char* kFTag      = "tag";

// 与 agent 侧 `agent::DiffLine/DiffHunk` 同形但独立的线格式副本（协议层不依赖 agent core，两侧在发射点显式转换）。
struct DiffLineWire {
    char        k = ' ';   // ' ' 上下文 / '-' 删除 / '+' 新增
    int         o = 0;     // 旧文件行号（1-based；0 = 该行旧侧不存在）
    int         n = 0;     // 新文件行号（1-based；0 = 该行新侧不存在）
    std::string t;         // 行文本（不含行尾换行）
};

struct DiffHunkWire {
    int                      os = 0;   // 块内首行的旧行号（1-based；0 = 纯新增）
    int                      ns = 0;   // 块内首行的新行号（1-based；0 = 纯删除）
    std::vector<DiffLineWire> l;
};

// ---------- 解析结果（扁平结构，字段全给默认值）----------
struct ParsedEvent {
    std::string t;                    // 事件名；空 = 解析失败或不是对象，调用方直接跳过
    std::string sid;                  // 会话 id（缺失 → 空串）
    std::string text, action, output, model, url, summary, resultsummary;
    std::string desc, target;         // tool 事件
    std::string tool_err;             // tool 事件：失败原因（成功时为空串）
    std::string tasksteps;            // tasksteps 事件：<section tp=tasksteps> 原文（v1.15.0）
    std::string log_dir, session_db;  // paths 事件
    std::string phase;                // round 事件：begin | end
    std::string level;                // log 事件：info | warn | error
    std::string perm_id, perm_tool, perm_preview, perm_choice;  // 权限闸（D34）
    std::string file;                 // diff 事件：目标文件（D35）
    // ---- progress / mode / session_meta / attention / schema 的字段 ----
    std::string progress_label;       // progress：正在做什么
    std::string mode;                 // mode：当前模式名
    std::string meta_title;           // session_meta：会话标题
    std::string att_kind;             // attention：done | question | error
    bool        perm_default = false; // perm_req：默认选择
    bool        truncated    = false; // diff 事件：被截断
    bool        running      = false; // tool 事件：本次调用还在跑
    bool        att_sound    = false; // attention：是否响铃
    int         r = 0, i = 0, max = 0;
    long long   ms = 0, db = 0;
    int         dl = 0;
    int         al = 0, rm = 0;       // tool 事件：新增 / 删除行数（各自独立）
    int         progress_cur = 0, progress_total = 0;   // progress
    int         meta_msgs = 0;                          // session_meta
    long long   meta_upd  = 0;                          // session_meta（epoch 秒）
    int         proto     = 0;                          // schema
    bool        ok = true;
    int         exit_code = 0;
    double      tps = 0;              // content 事件：LLM 流式速率（token/s）
    std::vector<std::string> params;  // 工具参数（原样字符串）
    std::vector<DiffHunkWire> hunks;  // diff 事件：变更块（D35）
    std::vector<std::string> keys;    // 本行实际出现过的字段名（让「缺省」与「空串」可区分）

    bool has(const char* k) const {
        for (const auto& s : keys) if (s == k) return true;
        return false;
    }
};

namespace detail {

inline std::string sOf(const json_mini::Value& v, const char* k) {
    const json_mini::Value* p = v.get(k);
    return p ? p->asString() : std::string();
}
inline double nOf(const json_mini::Value& v, const char* k, double d = 0) {
    const json_mini::Value* p = v.get(k);
    return p ? p->asNumber(d) : d;
}
inline bool bOf(const json_mini::Value& v, const char* k, bool d = false) {
    const json_mini::Value* p = v.get(k);
    if (!p) return d;
    if (p->type == json_mini::Value::Bool) return p->b;
    if (p->type == json_mini::Value::Number) return p->num != 0;
    return d;
}

// 把一行编码成紧凑 JSON 并补 '\n'（发射侧统一走这里，避免 '\n' 漏写）。
inline std::string line(json_mini::Value v) { return json_mini::dump(v) + "\n"; }

inline json_mini::Value obj() { return json_mini::Value::makeObject(); }
inline json_mini::Value str(std::string_view s) {
    return json_mini::Value::makeString(std::string(s));
}
inline json_mini::Value num(double d) { return json_mini::Value::makeNumber(d); }
}  // namespace detail

// ---------- tool 事件的线格式（与 IRecordSink::ToolRecord 一一对应）----------
struct ToolWire {
    std::string sid;
    int         round = 0, step_id = 0;
    std::string action, desc, target, output;
    // 🔴 本次调用的短唯一标签（去重键）：实时事件与 toolcalls 落库用同一个值。
    std::string tag;
    std::string err;          // 失败原因（成功时为空）
    std::string note;         // 悬浮框正文（调度工具的任务书；空 = 不显示悬浮框）
    int         sub_rounds = 0;  // 关联子 Agent 的轮次数（0 = 不是调度工具）
    bool        is_scheduler = false;  // 本工具会不会派生子 Agent（工具自己声明；前端据此画子 Agent 区）
    bool        ok = true;
    bool        running = false;   // tool 事件：本次调用还在跑（结果未出）
    long long   ms = 0;
    int         dl = 0;
    long long   db = 0;
    int         al = 0, rm = 0;       // 新增 / 删除行数（各自独立；dl 只是净值）
    std::vector<std::string> params;
};

// ---------- subagent 事件的线格式（子 Agent 的实时流，走父会话通道）----------
struct SubAgentWire {
    std::string sid;          // 父会话 sid（路由依据）
    long long   subid = 0;    // 子 Agent 标识
    int         sub_round = 0;// 子 Agent 自己的轮号
    std::string kind;         // begin|round_begin|content|reasoning|tool|round_end|done
    int         parent_round = 0;  // 父会话的轮号（工具卡所在轮）
    int         step_id = 0;       // 父会话的步号（工具卡定位）
    std::string text;         // 正文 / 思考 / 标题
    std::string action;       // 工具名
    std::string target;       // 工具目标
    std::string output;       // 工具输出
    std::string err;          // 工具失败原因
    std::string status;       // done 事件的状态文本
    bool        ok = true;
    long long   ms = 0;
    long long   tokens = 0;   // 该轮 token 消耗（输入+输出；0 = 未知）
    double      tps = 0.0;    // 该轮输出速度（token/秒；0 = 未知）
};

}  // namespace agent::uipc
