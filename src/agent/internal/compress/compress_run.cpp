// internal/compress/compress_run.cpp —— 压缩流程实现
#include "internal/compress/compress_run.h"

#include "infra/entity/defaults.h"
#include "infra/infra.h"
#include "infra/prompt/message_text.h"
#include "internal/compress/compress_policy.h"
#include "internal/internal_registry.h"
#include "internal/internal_task.h"

#include "storage/model/entity/config.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/paths/paths.h"
#include "utils/support/path_util.h"

#include <cstdlib>
#include <map>
#include <string>

namespace agent::internal::compress {

namespace {

// 从 yaml 参数表取字符串（缺省用 fallback）。
std::string paramStr(const InternalDef& def, const char* key, const std::string& fallback) {
    auto it = def.params.find(key);
    if (it == def.params.end() || it->second.empty()) return fallback;
    return it->second;
}

// 被压素材的原始字节数（被替代掉的那些块里的消息正文总长）。
long long materialBytes(const std::vector<infra::Message>& msgs,
                        const std::vector<infra::ContextBlock>& blocks) {
    long long n = 0;
    for (const auto& b : blocks) {
        for (size_t i = b.begin; i < b.end && i < msgs.size(); ++i) {
            n += static_cast<long long>(msgs[i].content.size());
        }
    }
    return n;
}

// 本次压掉了几轮（压缩块本身不算轮）。
int compressRoundCount(const std::vector<infra::ContextBlock>& blocks) {
    int n = 0;
    for (const auto& b : blocks) {
        if (b.kind == infra::ContextBlock::KindRound) ++n;
    }
    return n;
}

// 压缩日志路径：<日志目录>/<project_id>_<round_id>_compress.log。
// 日志目录：ctx.log_paths.llmlog_dir（桌面端在 chat_start 灌入）；
//            为空 ⇒ 回落程序日志目录 paths::logsRoot()（= <exeDir>/logs，CLI 路径没灌 log_paths）。
std::string compressLogPath(const infra::AgentContext& ctx) {
    std::string dir = ctx.log_paths.llmlog_dir;
    if (dir.empty()) dir = agent::storage::product::paths::logsRoot();
    while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\')) dir.pop_back();
    if (dir.empty()) return std::string();
    return dir + "/" + std::to_string(ctx.project_id) + "_" +
           std::to_string(ctx.round_id) + "_compress.log";
}

// 压缩收发原文落盘（失败也留痕）：发给 LLM 的 system/user + 收到的 content/think + 统计。
void writeCompressLog(const infra::AgentContext& ctx, const Result& r, const std::string& err) {
    const std::string path = compressLogPath(ctx);
    if (path.empty()) return;
    memoc::util::ensureParentDir(path);
    std::string text;
    text += "=== 上下文压缩 === project=" + std::to_string(ctx.project_id) +
            " round=" + std::to_string(ctx.round_id) +
            " result=" + (r.compressed ? "ok" : "failed") + "\n";
    text += "--- 统计 ---\n";
    text += "压缩前上下文(字节)=" + std::to_string(r.ctx_bytes) + "\n";
    text += "被压素材(字节)=" + std::to_string(r.material_bytes) +
            " 轮数=" + std::to_string(r.targets) + "\n";
    text += "摘要(字节)=" + std::to_string(r.summary_bytes) + "\n";
    text += "内部调用耗时(ms)=" + std::to_string(r.llm_latency_ms) + "\n";
    if (!r.llm_finish_reason.empty()) {
        text += "内部调用结束原因=" + r.llm_finish_reason + "\n";
    }
    if (r.llm_usage.valid) {
        text += "内部调用 token: prompt=" + std::to_string(r.llm_usage.prompt_tokens) +
                " completion=" + std::to_string(r.llm_usage.completion_tokens) +
                " total=" + std::to_string(r.llm_usage.total_tokens) + "\n";
    } else {
        text += "内部调用 token: 服务端未报 usage\n";
    }
    if (!err.empty()) text += "错误: " + err + "\n";
    text += "\n--- 发送:system ---\n" + r.llm_system + "\n";
    text += "\n--- 发送:user ---\n" + r.llm_user + "\n";
    text += "\n--- 接收:think ---\n" + r.llm_think + "\n";
    text += "\n--- 接收:content ---\n" + r.summary + "\n";
    memoc::util::appendFile(path, text);
}

// 压缩统计（字节口径）：压缩前的完整上下文 + 被替代掉的素材。
void fillCompressStats(const std::vector<infra::Message>& msgs,
                       const std::vector<infra::ContextBlock>& blocks, Result* out) {
    out->ctx_bytes = static_cast<long long>(
        agent::infra::buildContextText(msgs).size());
    out->material_bytes = materialBytes(msgs, blocks);
    out->targets = compressRoundCount(blocks);
}

// 调内部 LLM 拿摘要：填 out 的收发原文 / usage / 耗时，返回摘要原文（失败 ⇒ 空串）。
std::string callInternalLlm(const infra::AgentContext& ctx, const InternalDef& def,
                             const std::map<std::string, std::string>& vars, Result* out,
                             bool* ok, std::string* err) {
    internal::InternalTaskResult ir;
    *ok = internal::runInternalTaskEx(ctx, def, vars, &ir, err);
    out->llm_system = ir.system;
    out->llm_user = ir.user;
    out->llm_think = ir.think;
    out->llm_finish_reason = ir.finish_reason;
    out->llm_usage = ir.usage;
    out->llm_latency_ms = ir.latency_ms;
    out->llm_ttft_ms = ir.ttft_ms;
    out->llm_decode_ms = ir.decode_ms;
    // 🔴 调用成功但**正文为空**（模型只吐思考 / 输出被截断）⇒ 把「为什么空」写进 err。
    //    以前这里只有一句「模型没回内容」⇒ 压缩静默不生效，用户查不到原因。
    if (*ok && ir.text.empty() && !ir.empty_reason.empty()) {
        if (err) *err = ir.empty_reason;
    }
    return *ok ? ir.text : std::string();
}

// 压缩成功收口：应用摘要 + 落收发原文 + 通知界面结束。
void finishCompress(const infra::AgentContext& ctx, const std::vector<infra::Message>& msgs,
                    const std::vector<infra::ContextBlock>& blocks, const std::string& summary,
                    const Notify& notify, Result* out) {
    out->messages = applyRoundSummary(msgs, blocks, summary);
    out->compressed = true;
    out->summary = summary;
    out->summary_bytes = static_cast<long long>(summary.size());
    out->compressed_ctx = agent::infra::buildContextText(out->messages);
    writeCompressLog(ctx, *out, std::string());
    if (notify) notify(false);
}

}  // namespace

// 压缩的全局策略：真源 = registry.db 的 base_config「compress」段（本机全局配置，不是 agent 行为配置）。
// 每次压缩判定时读一次（不是启动期）⇒ 用户改完立即生效。
// 🔴 threshold_ratio **只有一个用途**：判断「要不要压缩」；别处一律不许拿它当别的比例用。
CompressPolicy readCompressPolicy() {
    using agent::storage::model::entity::CfgTable;
    CompressPolicy p;
    auto& cs = agent::storage::Storage::instance().configs();
    p.enabled = cs.getBool(CfgTable::Base, "compress", "enabled", true, nullptr,
                           "compress.enabled");
    const int pct = cs.getInt(CfgTable::Base, "compress", "threshold_ratio", 50, nullptr,
                              "compress.threshold_ratio");
    if (pct > 0 && pct < 100) p.threshold_ratio = pct / 100.0;
    return p;
}

Result run(const infra::AgentContext& ctx, const infra::Request& req, long long est_context,
           const Notify& notify) {
    Result out;
    const InternalDef* def = InternalRegistry::instance().find("compress");
    if (!def) return out;
    const CompressPolicy policy = readCompressPolicy();
    if (!policy.enabled) return out;

    const std::string marker = paramStr(*def, "summary_marker", "【上下文摘要】");

    const std::vector<infra::Message>& msgs = req.messages;
    const Plan plan = planCompression(msgs, est_context, ctx.llm.context_window,
                                      policy.threshold_ratio);
    if (!plan.need_compress) return out;
    out.est_context = est_context;

    // 本次要压的块：已有压缩块（一起重压）+ 除最后 1 轮外的所有轮。
    const std::vector<infra::ContextBlock> blocks = selectCompressBlocks(msgs);
    if (blocks.empty()) return out;

    // 真的要压了 ⇒ 通知界面「正在压缩上下文」（内部机制层不认事件总线，由调用方注入回调）。
    if (notify) notify(true);
    const std::string material = buildRoundMaterial(msgs, blocks);
    const std::string demand = lastUserDemand(msgs);
    const std::map<std::string, std::string> vars = {
        {"user_demand", demand},
        {"tool_results", material},
    };
    fillCompressStats(msgs, blocks, &out);

    bool ok = false;
    std::string err;
    std::string summary = callInternalLlm(ctx, *def, vars, &out, &ok, &err);
    // 摘要缺标记就补上（压缩块靠它认出「这段已经压过了」）。
    if (!summary.empty() && !marker.empty() && summary.find(marker) == std::string::npos) {
        summary = marker + "\n" + summary;
    }
    // 失败或空摘要 ⇒ 不压：原文照发，不阻断本轮。
    if (summary.empty()) {
        out.error = err.empty() ? std::string("模型没回内容") : err;
        writeCompressLog(ctx, out, out.error);
        if (notify) notify(false);
        return out;
    }

    finishCompress(ctx, msgs, blocks, summary, notify, &out);
    return out;
}

}  // namespace agent::internal::compress
