// model/read_model/tree_read_model.h —— 会话树（Z2「日志」页层级视图）读模型
// 库里本来就是三级结构：messagelist（消息）→ roundlist（轮次）→ toolcalls（该轮的工具调用），
// 外加 oplogs（运行事件）⇒ 跨表读 ⇒ 属 model 层读模型。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"

namespace agent::storage::model {

// 一条 messagelist 行（消息 = 一次提问 / 一次运行）。
struct SessionTreeMessage {
    long long   message_id = 0;
    std::string model_id;
    std::string message;        // 用户提问原文
    std::string summary;
    std::string tasksteps;      // <section tp=tasksteps> 原文
    std::string result_summary; // 最终回复摘要
    std::string result;         // 最终回复正文
    std::string file_changes;   // <changelist> 原文
    long long   createtime = 0;
    long long   lastupdate = 0;
    int         runstatus = 0;  // 0 排队 / 1 运行中 / 2 完成
    long long   usage_tokens = 0;
    double      performtk = 0;  // 输出速度（token/秒）—— 🔴 不是耗时
    long long   sub_tokens = 0;     // 该消息派生的子 Agent token 合计
    long long   failed_tokens = 0;  // 其中失败/中断的子 Agent 烧掉的 token
};

// 一条 roundlist 行（轮次 = 一轮 LLM 调用；rtype=1 时是**压缩标签行**）。
struct SessionTreeRound {
    long long   message_id = 0;  // → messagelist.id
    long long   round_id = 0;    // 有效轮号（会话累计轮号；老行回落会话内行序）
    long long   sub_id = 0;
    long long   rtype = 0;       // 行类型：0 = 普通轮；1 = 压缩标签行（与所属轮同号）
    long long   ts_ms = 0;
    std::string model_id;
    std::string systemmsg;      // 系统提示
    std::string usermsg;        // 该轮送进模型的完整输入上下文（不含 system）
    std::string compressed_ctx; // 压缩后实际发给模型的上下文（没压 = 空串）
    std::string error;          // 本轮错误信息（LLM 调用失败 / 连续无完成信号等；空串 = 本轮正常）
    std::string think;          // 思考
    std::string content;        // 正文
    std::string toolcalls;      // 该轮全部工具调用的 JSON 快照（兜底用）
    std::string section;        // 结构化片段（tasksteps / settitle …）
    std::string usage;          // 本轮 token 用量明细 JSON 原文
    long long   usage_tokens = 0;
    double      performtk = 0;  // 输出速度（token/秒）—— 🔴 不是耗时
};

// 一条 toolcalls 行（该轮的一次工具调用）。
struct SessionTreeTool {
    long long   message_id = 0;
    long long   round_id = 0;    // 会话累计轮号（= toolcalls.roundid）
    long long   ts_ms = 0;
    long long   durations_ms = 0;
    std::string tool_name;
    std::string input;          // 入参 JSON
    std::string output;         // 输出
    std::string errormsg;       // 失败原因（失败的工具常常 output 为空、原因只在这里）
    std::string status;         // done | error | …
};

// 一条 oplogs 行（运行事件）。
struct SessionTreeEvent {
    long long   message_id = 0;
    long long   round_id = 0;
    long long   ts_ms = 0;
    std::string logtype;         // info | warn | error
    std::string content;
};

// 会话树的完整内容（四个集合，前端按 messageId / roundId 归位）。
struct SessionTree {
    std::vector<SessionTreeMessage> messages;
    std::vector<SessionTreeRound> rounds;
    std::vector<SessionTreeTool> tools;
    std::vector<SessionTreeEvent> events;
};

class TreeReadModel {
private:
    friend class ProjectModels;
    explicit TreeReadModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    // 取会话树的四组行（消息 / 轮次 / 工具 / 事件）。父子关系由前端按 messageId / roundId 归位。
    bool listSessionTree(long long pid, const std::string& conv_id, SessionTree* out,
                         std::string* err);
    // 取**一条** messagelist 行（日志页方框区的主方框数据源：按 msg_id 精确取）。
    // 参数：pid = 项目 id；conv_id = 会话业务 id；message_id = messagelist.msg_id；
    //       out = 出参；err = 出错原因（可空）。消息不存在 ⇒ false。
    bool listMessage(long long pid, const std::string& conv_id, long long message_id,
                     SessionTreeMessage* out, std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
};

}  // namespace agent::storage::model
