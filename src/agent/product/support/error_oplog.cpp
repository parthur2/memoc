// agent/product/support/error_oplog.cpp —— agent 异常错误统一落 oplogs（logtype=error）。
#include "product/support/error_oplog.h"

#include "infra/infra.h"
#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"

namespace agent::product::support {

namespace {

// 构造一条 LogReported 事件并交给 sink 落库（oplogs.logtype = level）。
// 参数：ctx = 会话上下文；level = 日志级别；msg = 日志正文。
void reportLog(const agent::infra::AgentContext& ctx, const std::string& level,
               const std::string& msg) {
    using agent::storage::product::bridge::StorageEvent;
    using agent::storage::product::bridge::StorageEventKind;
    using agent::storage::product::bridge::StorageEventSink;
    StorageEvent ev;
    ev.kind = StorageEventKind::LogReported;
    ev.ctx = ctx;
    ev.log_level = level;
    ev.log_msg = msg;
    std::string e;
    StorageEventSink::instance().consume(ev, &e);
}

// 拼错误行：[模块] 原因=<分类> 中断=<是|否> :: <原文>
std::string buildLine(const std::string& module, const std::string& err_text, bool interrupted) {
    std::string out = "[";
    out.append(module);
    out.append("] 原因=");
    out.append(agent::infra::LlmManager::classifyErrorCause(err_text));
    out.append(interrupted ? " 中断=是" : " 中断=否");
    out.append(" :: ");
    out.append(err_text);
    return out;
}

}  // namespace

void logError(const agent::infra::AgentContext& ctx, const std::string& module,
              const std::string& err_text, bool interrupted) {
    if (err_text.empty()) return;
    reportLog(ctx, "error", buildLine(module, err_text, interrupted));
}

void logErrorById(long long pid, long long cid, long long msg_id, int round_id,
                  const std::string& module, const std::string& err_text, bool interrupted) {
    if (err_text.empty()) return;
    agent::infra::AgentContext ctx;
    ctx.project_id = pid;
    ctx.conversation_id = cid;
    ctx.message_id = msg_id;
    ctx.round_id = round_id;
    reportLog(ctx, "error", buildLine(module, err_text, interrupted));
}

}  // namespace agent::product::support
