// internal/internal_task.cpp —— 通用内部 LLM 对话实现
#include "internal/internal_task.h"

#include "infra/infra.h"
#include "internal/internal_loader.h"

#include <chrono>
#include <string>

namespace agent::internal {

namespace {

// 组装内部调用的请求：system（可空）+ user（模板渲染后）。
infra::Request buildRequest(const InternalDef& def,
                            const std::map<std::string, std::string>& vars,
                            const infra::LLMConfig& llm) {
    infra::Request req;
    req.stream = false;
    req.temperature = def.temperature;
    // 🔴 这里**不下发 max_tokens**：输出长度由 compress.yaml 的 prompt 约束（30%-50%），
    //    机制不再另设输出上限（旧的 max_output_tokens 与模型的 max_output 夹紧机制已删除）。
    // 🔴 **继承模型的 jinja 模板变量**：内部调用（上下文压缩等）走的是同一个模型，
    //    同一个模型的思考开关就该一致。不继承 ⇒ reasoning 模型（Qwen3 等）在这里
    //    照样按模板默认的 `reasoning_effort=xhigh` 烧几千 token 思考
    //    （实测一次压缩烧 4920 completion token、耗时 253 秒，而摘要有 4.8KB），
    //    而且这段思考**不进摘要** ⇒ 纯浪费，还把整轮拖到超时。
    req.chat_template_kwargs = llm.chat_template_kwargs;
    if (!def.system.empty()) {
        infra::Message sys;
        sys.role = infra::MessageRole::System;
        sys.content = renderTemplate(def.system, vars);
        req.messages.push_back(std::move(sys));
    }
    infra::Message user;
    user.role = infra::MessageRole::User;
    user.content = renderTemplate(def.prompt, vars);
    req.messages.push_back(std::move(user));
    return req;
}

// 请求里第一条 system 消息的正文（def.system 为空则空串）——「发给 LLM 的 system 原文」。
std::string systemOf(const infra::Request& req) {
    for (const auto& m : req.messages) {
        if (m.role == infra::MessageRole::System) return m.content;
    }
    return std::string();
}

// 请求里最后一条 user 消息的正文——「发给 LLM 的 user 原文」。
std::string userOf(const infra::Request& req) {
    std::string out;
    for (const auto& m : req.messages) {
        if (m.role == infra::MessageRole::User) out = m.content;
    }
    return out;
}

// 「正文为空」的原因（给人看的一句话）——**不许静默**。
// 🔴 2026-10-26 现场：压缩测试跑完只剩「模型的思考」、摘要是空的，而调用方只看到空串
//    ⇒ 用户既不知道发生了什么，也不知道该不该改配置。
std::string describeEmptyBody(const InternalTaskResult& res) {
    // 截断的判据：服务端明说 length（机制已不下发 max_tokens ⇒ 只能看服务端给的结束原因）。
    const bool truncated = (res.finish_reason == "length");

    std::string s;
    if (!res.think.empty()) {
        s = "模型只返回了思考内容、没有正文（思考 " + std::to_string(res.think.size()) + " 字符）";
    } else {
        s = "模型没有返回任何内容";
    }
    if (truncated) {
        s += "：输出被截断（finish_reason=" +
             (res.finish_reason.empty() ? std::string("length") : res.finish_reason) + "）";
        if (!res.think.empty()) s += " —— 推理型模型会先把输出预算花在思考上";
    } else if (!res.finish_reason.empty()) {
        s += "（finish_reason=" + res.finish_reason + "）";
    }
    return s;
}

// 一次内部调用的流式累积（正文 / 思考 / 用量 / 结束原因 / 计时）。
struct StreamAcc {
    std::string text;              // 正文（= 内部机制的产出）
    std::string think;             // 思考
    infra::LlmUsage usage;         // token 用量
    std::string finish_reason;     // 结束原因（stop / length / …）
    long long first_ms = 0;        // 首个正文 delta 到达时刻（相对 t0）
    long long last_ms = 0;         // 末个正文 delta 到达时刻（相对 t0）
    std::chrono::steady_clock::time_point t0;  // 起始时刻
};

// 相对起始时刻的毫秒数。
long long elapsedMs(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - t0).count();
}

// 吃一个 chunk：正文 / 思考 / 用量 / 结束原因都往 acc 里累。
void feedChunk(const infra::LlmChunk& c, StreamAcc* acc) {
    switch (c.kind) {
        case infra::LlmChunk::Kind::TextDelta: {
            acc->text += c.text;
            const long long now = elapsedMs(acc->t0);
            if (acc->first_ms == 0) acc->first_ms = now;
            acc->last_ms = now;
            break;
        }
        case infra::LlmChunk::Kind::ReasoningDelta: acc->think += c.text; break;
        case infra::LlmChunk::Kind::Usage: acc->usage = c.usage; break;
        case infra::LlmChunk::Kind::Done:
            // 结束原因（stop / length / …）——判断「输出是不是被截断了」的唯一依据。
            if (!c.finish_reason.empty()) acc->finish_reason = c.finish_reason;
            break;
        default: break;
    }
}

}  // namespace

bool runInternalTaskEx(const infra::AgentContext& ctx,
                       const InternalDef& def,
                       const std::map<std::string, std::string>& vars,
                       InternalTaskResult* out,
                       std::string* err) {
    if (!ctx.llm.valid()) {
        if (err) *err = "内部调用缺少 LLM 配置";
        return false;
    }
    // 独立 ctx 副本：清空日志路径 ⇒ 内部调用不往会话的 llm_request/llm_msg 追加 exchange
    // （否则会话日志里会多出一条 request，复盘「这一轮发了什么」会读到内部调用）。
    infra::AgentContext ictx = ctx;
    ictx.log_paths = infra::AgentLogPaths();
    std::string e;
    const infra::Request req = buildRequest(def, vars, ctx.llm);
    StreamAcc acc;
    acc.t0 = std::chrono::steady_clock::now();
    infra::Infra::instance().llm().streamChat(ictx, req, [&](const infra::LlmChunk& c) {
        feedChunk(c, &acc);
    }, &e);
    InternalTaskResult res;
    res.system = systemOf(req);
    res.user = userOf(req);
    res.text = acc.text;
    res.think = acc.think;
    res.usage = acc.usage;
    res.finish_reason = acc.finish_reason;
    res.latency_ms = elapsedMs(acc.t0);
    res.ttft_ms = acc.first_ms;
    res.decode_ms = (acc.first_ms > 0 && acc.last_ms > acc.first_ms)
                        ? (acc.last_ms - acc.first_ms) : 0;
    if (!e.empty()) {
        if (err) *err = e;
        return false;
    }
    // 正文为空 ⇒ 把原因写进人话诊断（调用方负责透给用户，不许静默）。
    if (res.text.empty()) res.empty_reason = describeEmptyBody(res);
    if (out) *out = std::move(res);
    return true;
}

std::string runInternalTask(const infra::AgentContext& ctx,
                            const InternalDef& def,
                            const std::map<std::string, std::string>& vars,
                            std::string* err) {
    InternalTaskResult res;
    if (!runInternalTaskEx(ctx, def, vars, &res, err)) return "";
    return res.text;
}

}  // namespace agent::internal
