// internal/compress/compress_lab.cpp —— 压缩测试台实现
#include "internal/compress/compress_lab.h"

#include "infra/entity/message.h"
#include "internal/compress/compress_policy.h"
#include "internal/compress/compress_run.h"
#include "internal/internal_def.h"
#include "internal/internal_registry.h"
#include "internal/internal_task.h"

#include <map>
#include <string>
#include <vector>

namespace agent::internal::compress {

namespace {

// 把「要压的上下文内容」装成**上下文文本** ⇒ 素材走**真实口径**。
// ① 输入已是 round 块 ⇒ 原样当素材；② 普通文本 ⇒ 装成 user 消息走真实素材构造(与压缩同形)。
// 🔴 **不截断**（与真实压缩一致）：截掉的素材永远进不了摘要 ⇒ 信息硬丢。
std::string buildMaterial(const std::string& ctx_content) {
    if (ctx_content.find("<round id=") != std::string::npos ||
        ctx_content.find("<roundlist ") != std::string::npos) {
        return ctx_content;
    }
    std::vector<infra::Message> msgs(1);
    msgs[0].role = infra::MessageRole::User;
    msgs[0].content = ctx_content;
    const std::vector<infra::ContextBlock> blocks = infra::splitContextBlocks(msgs);
    return buildRoundMaterial(msgs, blocks);
}

// 前置校验：上下文非空 + compress 机制已登记 + 全局开关打开。返回机制定义（不合法 ⇒ nullptr）。
const InternalDef* checkLabPre(const std::string& ctx_content, std::string* err) {
    if (ctx_content.empty()) {
        if (err) *err = "要压缩的上下文内容为空";
        return nullptr;
    }
    const InternalDef* def = InternalRegistry::instance().find("compress");
    if (!def) {
        if (err) *err = "内部机制 compress 未登记（compress.yaml 没加载成功）";
        return nullptr;
    }
    if (!readCompressPolicy().enabled) {
        if (err) *err = "压缩机制已关闭（base_config 的 compress.enabled=0）";
        return nullptr;
    }
    return def;
}

// 内部调用的回包 → 测试台的结果字段（统计口径：摘要占**被压素材**的百分比）。
LabResult toLabResult(const InternalTaskResult& ir, size_t material_bytes) {
    LabResult r;
    r.system = ir.system;
    r.user = ir.user;
    r.summary = ir.text;
    r.think = ir.think;
    r.input_bytes = static_cast<long long>(material_bytes);
    r.summary_bytes = static_cast<long long>(ir.text.size());
    r.summary_pct = (r.input_bytes > 0)
                        ? (100.0 * static_cast<double>(r.summary_bytes) / static_cast<double>(r.input_bytes))
                        : 0.0;
    r.usage = ir.usage;
    r.latency_ms = ir.latency_ms;
    r.ttft_ms = ir.ttft_ms;
    r.decode_ms = ir.decode_ms;
    r.finish_reason = ir.finish_reason;
    return r;
}

}  // namespace

bool runLabTest(const infra::LLMConfig& llm, const std::string& ctx_content,
                const std::string& demand, LabResult* out, std::string* err) {
    const InternalDef* def = checkLabPre(ctx_content, err);
    if (!def) return false;

    const std::string material = buildMaterial(ctx_content);
    const std::map<std::string, std::string> vars = {
        {"user_demand", demand},
        {"tool_results", material},
    };

    // 最小 ctx：只带 LLM 配置。log_paths 留空 ⇒ 内部调用不往会话日志追加任何东西。
    infra::AgentContext ctx;
    ctx.llm = llm;
    if (!ctx.llm.valid()) {
        if (err) *err = "没有可用的模型配置（先在「模型管理」里配一个默认模型）";
        return false;
    }

    InternalTaskResult ir;
    std::string e;
    if (!runInternalTaskEx(ctx, *def, vars, &ir, &e)) {
        if (err) *err = e.empty() ? "内部 LLM 调用失败" : e;
        return false;
    }

    LabResult r = toLabResult(ir, material.size());
    if (out) *out = std::move(r);
    // 🔴 摘要为空 ≠ 测试失败：调用是成功的，只是模型没给出正文。
    //    原因写进 err（界面红色横幅显示，**不许静默**），
    //    同时 out 里仍带着 think / system / user —— 用户要能据此判断是模型的问题还是模板的问题。
    if (ir.text.empty() && !ir.empty_reason.empty()) {
        if (err) *err = ir.empty_reason;
    }
    return true;
}

}  // namespace agent::internal::compress
