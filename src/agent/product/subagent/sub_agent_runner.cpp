// product/subagent/sub_agent_runner.cpp —— 起 / 跑 子 Agent
// 子 Agent 复用父会话的 conversation_id(不新建会话行),轮次与工具调用按 subid 落库。
#include "product/subagent/sub_agent_runner.h"

#include "infra/entity/log_paths.h"
#include "infra/infra.h"
#include "product/agent.h"
#include "product/dialog/dialog.h"
#include "product/event/agent_event.h"
#include "product/session/session.h"
#include "product/subagent/sub_agent_registry.h"
#include "product/subagent/sub_agent_stream.h"
#include "product/subagent/sub_agent_tracker.h"
#include "product/subagent/sub_agent_forward.h"
#include "product/support/error_oplog.h"

#include "storage/model/entity/round.h"
#include "storage/product/bridge/facade/storage.h"
#include "support/error_detail.h"
#include "support/fail_cost.h"
#include "support/model_extra.h"
#include "support/section_text.h"
#include "support/text_util.h"
#include "support/thread_guard.h"
#include "support/warn_log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

namespace agent::product::subagent {

namespace {

// 子 Agent 跑完一轮后的累计结果(从 RoundEnd 事件里攒)。
struct RunOutcome {
    std::string content;        // 最后一轮正文
    std::string error;          // 最后一轮的错误文本
    long long   rounds = 0;     // 轮数
    long long   tool_calls = 0; // 工具调用次数
    bool        failed = false; // 最后一轮是否异常收尾

    void absorb(const agent::product::AgentEvent& e) {
        ++rounds;
        tool_calls += (long long)e.round.tool_calls.size();
        content = e.round.assistant.content;
        error = e.round.error;
        failed = e.round.failed;
    }
};

// 从正文里抠出 <resultsummary>…</resultsummary>；没有 ⇒ 空串。

// 给日志文件路径加后缀(子 Agent 与父会话共用目录,但文件名不撞)。
std::string withSuffix(const std::string& path, const std::string& tag) {
    if (path.empty()) return path;
    const size_t dot = path.find_last_of('.');
    const size_t sep = path.find_last_of("/\\");
    if (dot == std::string::npos || (sep != std::string::npos && dot < sep)) return path + tag;
    return path.substr(0, dot) + tag + path.substr(dot);
}

// 子 Agent 的日志路径:沿用父会话的目录,文件名加 .sub<subid> 后缀。
agent::infra::AgentLogPaths childLogPaths(const agent::infra::AgentLogPaths& p, long long subid) {
    const std::string tag = ".sub" + std::to_string(subid);
    agent::infra::AgentLogPaths out = p;
    out.llm_trace = withSuffix(p.llm_trace, tag);
    out.llm_request = withSuffix(p.llm_request, tag);
    out.llm_response = withSuffix(p.llm_response, tag);
    out.llm_tool = withSuffix(p.llm_tool, tag);
    out.llm_mcp = withSuffix(p.llm_mcp, tag);
    out.llm_content = withSuffix(p.llm_content, tag);
    out.llm_msg = withSuffix(p.llm_msg, tag);
    out.guard_log = withSuffix(p.guard_log, tag);
    out.warn_log = withSuffix(p.warn_log, tag);
    return out;
}

// 按 mid 解析模型配置(模型名 + 供应商的端点/密钥)。
bool resolveModelByMid(long long mid, agent::infra::LLMConfig* out, std::string* err) {
    auto& prov = agent::storage::Storage::instance().providers();
    std::string e;
    const auto models = prov.listAllAcrossProviders(&e);
    const agent::storage::model::entity::ModelRow* found = nullptr;
    for (const auto& m : models) {
        if (m.mid != mid) continue;
        found = &m;
        break;
    }
    if (!found) {
        if (err) *err = "模型不存在: mid=" + std::to_string(mid);
        return false;
    }
    out->model = found->model_id;
    out->max_output = found->max_output;
    out->context_window = found->context_window;
    // 🔴 从 models.extra 解析模型级参数（采样温度 / jinja 模板变量）。
    //    漏掉 ⇒ 子 Agent 换模型或 agent_resume 恢复时丢掉思考控制
    //    ⇒ reasoning 模型（Qwen3 等）按模板默认 `reasoning_effort=xhigh` 烧思考
    //    ⇒ 思考吃光 max_tokens，工具调用被截断在思考中途
    //    ⇒ 表现为「模型什么都没干」（真 LLM 实测：resume 出来的子 Agent 连调 2 轮工具都调不出来）。
    out->temperature = agent::model_extra::temperature(found->extra);
    out->chat_template_kwargs = agent::model_extra::chatTemplateKwargs(found->extra);
    for (const auto& p : prov.listProviders()) {
        if (p.id != found->provider_id) continue;
        out->base_url = p.base_url;
        out->api_key = p.api_key;
        out->api_type = p.api_type;
        break;
    }
    for (const auto& ep : prov.listEndpoints(found->provider_id)) {
        if (!ep.is_default) continue;
        out->endpoint_path = ep.path;
        break;
    }
    return true;
}

// 按模型名反查 mid(兜底:ctx 上没有 mid 时用它把父会话的模型记进 subagentlist.modelid)。
long long modelMidByName(const std::string& model_name) {
    if (model_name.empty()) return 0;
    std::string e;
    const auto models = agent::storage::Storage::instance().providers().listAllAcrossProviders(&e);
    for (const auto& m : models) {
        if (m.model_id == model_name) return m.mid;
    }
    return 0;
}

// 子 Agent 的工具集:worker 白名单 ∩ builtin 基线;深度到顶时剥掉调度工具(防递归)。
std::vector<agent::infra::ToolDef> workerToolSet(int depth) {
    const SubAgentConfig cfg = subAgentConfig();
    const int limit = cfg.depth_limit > 0 ? cfg.depth_limit : 1;
    const bool allow_dispatch = depth < limit;
    std::vector<agent::infra::ToolDef> out = agent::infra::ToolsManager::filterByAllowed(
        agent::infra::builtinToolBaseline(), cfg.worker_allowed_tools);
    if (!allow_dispatch) {
        out.erase(std::remove_if(out.begin(), out.end(),
                    [&](const agent::infra::ToolDef& t) { return isSchedulerTool(t.name); }),
                  out.end());
    }
    return out;
}

// 组装子 Agent 的上下文:继承父会话,但换 subid / depth / 模型 / 日志路径。
agent::infra::AgentContext buildChildContext(const agent::infra::AgentContext& parent,
                                              const SubAgentSpec& spec, long long subid) {
    agent::infra::AgentContext c = parent;
    c.message_id = 0;
    c.sub_id = subid;
    c.is_sub_agent = true;
    c.depth = parent.depth + 1;
    c.turn_row_persisted = true;
    c.round_id = 0;
    c.continue_hint.clear();
    c.prompt_overrides.clear();
    c.title_prompt_override.clear();
    // 🔴 中断标志必须**独立**：stream_abort 是 shared_ptr，父子共享同一个原子变量
    //    ⇒ 子 Agent 判「思考超长」会顺带掐掉父会话正在读的那条流。
    c.stream_abort = std::make_shared<std::atomic<bool>>(false);
    // 🔴 子 Agent 的轮次上限 = **与主 Agent 同一个 max_rounds**（口径见 childMaxRounds）。
    //    给 LLM 足够的空余轮次把长任务做完；子 Agent 空转是代码逻辑问题，不靠压轮次掩盖。
    c.max_rounds = childMaxRounds(parent.max_rounds);
    c.log_paths = childLogPaths(parent.log_paths, subid);
    // shell 语义取 **worker 角色**的(父会话是 scheduler,没有 shell 段 ⇒ 继承父会话会让子 Agent 丢语义)。
    const SubAgentConfig cfg = subAgentConfig();
    c.shell_no_result_commands = cfg.worker_shell_no_result_commands;
    if (spec.model_mid > 0) {
        std::string e;
        agent::infra::LLMConfig llm;
        if (resolveModelByMid(spec.model_mid, &llm, &e)) c.llm = llm;
    }
    return c;
}

// 超时看门狗:到点后请求取消子 Agent(子会话随即在轮/分片检查点退出)。
class CancelWatchdog {
public:
    void start(long long subid, int timeout_sec) {
        if (timeout_sec <= 0) return;
        stop_ = std::make_shared<std::atomic<bool>>(false);
        auto flag = stop_;
        worker_ = std::thread([flag, subid, timeout_sec]() {
            // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
            memoc::util::thread_guard::Context gctx;
            gctx.module = "subagent.watchdog";
            gctx.detail = "subid=" + std::to_string(subid);
            memoc::util::thread_guard::run(gctx, [flag, subid, timeout_sec]() {
                const auto deadline = std::chrono::steady_clock::now() +
                                      std::chrono::seconds(timeout_sec);
                while (!flag->load()) {
                    if (std::chrono::steady_clock::now() >= deadline) {
                        // 🔴 原因标成「超时」：收口时写的 errormsg 要能区分「超时」与「父会话中断」。
                        SubAgentRegistry::instance().requestCancel(subid, kCancelByTimeout);
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }, [](const std::string& module, const std::string& what) {
                memoc::util::logWarn("子 Agent 看门狗线程异常已兜住（进程未崩）: module=" +
                                     module + " : " + what);
            });
        });
    }

    void stopAndJoin() {
        if (stop_) stop_->store(true);
        if (worker_.joinable()) worker_.join();
    }

private:
    std::shared_ptr<std::atomic<bool>> stop_;
    std::thread worker_;
};

// 子 Agent 的用量口径（从它自己的轮次行汇总；失败/中断也算已烧掉的成本）。
struct SubUsage {
    long long   usage_tokens = 0;   // 各轮 token 合计
    double      performtk = 0.0;    // 各轮 performtk 的平均值
    long long   rounds = 0;         // 轮次行数
    long long   failed_rounds = 0;  // 失败轮数（roundlist.error 非空）
    std::string tasksteps;          // 最新一份任务步骤清单
};

// 子 Agent 的轮次行 → 用量口径（token 合计 / performtk 平均 / 失败轮数 / 最新任务步骤）。
// 参数：rows = 该子 Agent 的普通轮行（已落库）。返回：用量口径。
SubUsage subUsageOf(const std::vector<agent::storage::model::entity::RoundRow>& rows) {
    SubUsage u;
    double tps_sum = 0.0;
    long long tps_cnt = 0;
    for (const auto& r : rows) {
        u.usage_tokens += r.usage_tokens;
        ++u.rounds;
        if (!r.error.empty()) ++u.failed_rounds;
        if (r.performtk > 0) {
            tps_sum += r.performtk;
            ++tps_cnt;
        }
        const auto blk = memoc::util::section::parseTaskSteps(r.section);
        if (!blk.raw.empty()) u.tasksteps = blk.raw;
    }
    if (tps_cnt > 0) u.performtk = std::round((tps_sum / (double)tps_cnt) * 100.0) / 100.0;
    return u;
}

// 子 Agent 已落库的轮次行 → 收口结果的用量口径（累计口径：含恢复前的轮次）。
// 参数：pid = 项目 id；conv_id = 会话行号；subid = 子 Agent 行号；res = 收口结果（就地填用量）。
void applySubUsage(long long pid, long long conv_id, long long subid, SubAgentResult* res) {
    if (!res) return;
    std::string e;
    const auto rows = agent::storage::Storage::instance().rounds(pid).listBySub(pid, conv_id, subid, &e);
    const SubUsage u = subUsageOf(rows);
    res->usage_tokens = u.usage_tokens;
    res->performtk = u.performtk;
    res->failed_rounds = u.failed_rounds;
    res->tasksteps = u.tasksteps;
    if (u.rounds > 0) res->rounds = u.rounds;
}

// 子 Agent 的失败原因 → 落库的 errormsg（失败/中断时带上结构化成本：token / 耗时 / 失败轮次）。
// 参数：res = 收口结果。返回：errormsg 文本。
std::string subAgentErrormsg(const SubAgentResult& res) {
    if (res.status != kSubAgentFailed && res.status != kSubAgentInterrupted) return res.error;
    memoc::util::failcost::Cost cost;
    cost.usage_tokens = res.usage_tokens;
    cost.performtk = res.performtk;
    cost.duration_ms = res.duration_ms;
    cost.rounds = res.rounds;
    cost.failed_rounds = res.failed_rounds;
    return memoc::util::failcost::encode(res.error, cost);
}

// 把结果写回 subagentlist(result / result_summary / runstatus / file_changes / 用量 / 失败成本)。
// 参数：pid = 项目 id；conv_id = 父会话行号；msg_id = 父消息行号（0 = 无归属）；subid = 子 Agent 行号；res = 收口结果。
void writeSubAgentRow(long long pid, long long conv_id, long long msg_id, long long subid,
                      const SubAgentResult& res) {
    std::string e;
    auto& store = agent::storage::Storage::instance().subagents(pid);
    store.setResult(pid, subid, "", res.result, res.result_summary, &e);
    store.setUsage(pid, subid, res.usage_tokens, res.performtk, res.tasksteps, &e);
    store.setFileChanges(pid, subid, res.file_changes_xml, &e);
    store.setState(pid, subid, res.status, subAgentErrormsg(res), &e);
    // 🔴 失败/中断 ⇒ 写**错误明细**（用户 2026-11-01 要求）：原因 + 所属模块 + 定位 ID。
    if (res.status == kSubAgentFailed || res.status == kSubAgentInterrupted) {
        memoc::util::errdetail::ErrorDetail d;
        d.reason = res.error.empty() ? "子 Agent 执行失败" : res.error;
        d.module = "subagent.run";
        d.project_id = pid;
        d.conversation_id = std::to_string(conv_id);
        d.msg_id = msg_id;
        d.subid = subid;
        store.setErrorData(pid, subid, memoc::util::errdetail::encode(d), &e);
        // 🔴 子 Agent 失败**原先只写 errordata，不写 oplogs** ⇒ 「错误」页签里查不到。
        //    中断=是 —— 子 Agent 没跑完，父轮次拿不到它的产出。
        agent::product::support::logErrorById(pid, conv_id, msg_id, 0, "subagent.run",
                                               d.reason, true);
    }
    if (conv_id > 0 && msg_id > 0) {
        agent::storage::Storage::instance().messages(pid).recalcUsage(pid, conv_id, msg_id, nullptr, &e);
    }
}

// 建子 Agent 行(拿到自增 subid)。
// 🔴 msg_id = 派生出它的父消息（parent_ctx.message_id）⇒ 日志页「点消息 → 列该消息的子 Agent」直接可查。
long long createSubAgentRow(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                            long long model_mid, std::string* err) {
    return agent::storage::Storage::instance().subagents(parent_ctx.project_id).create(
        parent_ctx.project_id, parent_ctx.conversation_id, parent_ctx.message_id, spec.agent_id,
        model_mid, spec.launch_kind, spec.resumed_from, spec.title, spec.message, err);
}

// 子 Agent 线程里逃出来的异常 ⇒ 落库（errordata 明细 + runstatus=失败）⇒ 错误可查、进程活着。
// 参数：ctx = 父上下文（带 project/conversation/msg 定位）；subid = 子 Agent 行号；what = 异常描述。
void recordSubAgentCrash(const agent::infra::AgentContext& ctx, long long subid,
                          const std::string& what) {
    memoc::util::errdetail::ErrorDetail d;
    d.reason = "子 Agent 线程异常终止：" + what;
    d.module = "subagent.spawn";
    d.project_id = ctx.project_id;
    d.conversation_id = ctx.session_id;
    d.msg_id = ctx.message_id;
    d.subid = subid;
    std::string e;
    auto& store = agent::storage::Storage::instance().subagents(ctx.project_id);
    store.setErrorData(ctx.project_id, subid, memoc::util::errdetail::encode(d), &e);
    store.setState(ctx.project_id, subid, kSubAgentFailed, d.reason, &e);
    // 🔴 线程崩溃**原先只写 errordata，不写 oplogs** ⇒ 错误页签里看不到。
    //    中断=是 —— 子 Agent 线程死了，任务没跑完。
    agent::product::support::logError(ctx, "subagent.spawn", d.reason, true);
    memoc::util::logWarn("子 Agent 线程异常终止（已落库，进程未崩）: subid=" + std::to_string(subid) +
                         " pid=" + std::to_string(ctx.project_id) + " : " + what);
}

// 取消原因 → 收口文案。
// 🔴 超时 / 父会话中断 / 调度侧显式取消是**三回事**，混写会让模型得出「父会话出了问题」的错误结论
//    （2026-10-28 真 LLM 实测：agent_resume 跑满 timeout_sec 被看门狗掐断，errormsg 却写「父会话中断」）。
std::string cancelText(int reason) {
    if (reason == kCancelByTimeout) return "超时中断（timeout_sec 到点，已被看门狗掐断）";
    if (reason == kCancelByRequest) return "已被显式取消（调度侧调用 agent_cancel）";
    return "父会话中断";
}

// 收口:把运行结果折成 SubAgentResult(状态:完成 / 失败 / 已中断)。
SubAgentResult collectResult(long long subid, long long agent_id, const RunOutcome& outcome,
                              bool cancelled, int cancel_reason, long long duration_ms,
                              const std::string& xml) {
    SubAgentResult res;
    res.subid = subid;
    res.agent_id = agent_id;
    res.result = outcome.content;
    res.result_summary = clipByChars(extractResultSummary(outcome.content), 300);
    res.rounds = outcome.rounds;
    res.tool_calls = outcome.tool_calls;
    res.duration_ms = duration_ms;
    res.file_changes_xml = xml;
    res.files_changed = changedFilePaths(xml);
    if (cancelled) {
        res.status = kSubAgentInterrupted;
        res.error = cancelText(cancel_reason);
    } else if (outcome.failed) {
        res.status = kSubAgentFailed;
        res.error = outcome.error.empty() ? "子 Agent 执行失败" : outcome.error;
    } else {
        res.status = kSubAgentDone;
    }
    return res;
}

}  // namespace

std::string childSessionId(const std::string& parent_sid, long long subid) {
    return parent_sid + "#sub" + std::to_string(subid);
}

bool loadSubAgentRow(long long pid, long long subid,
                     agent::storage::model::entity::SubAgentRow* row, std::string* err) {
    return agent::storage::Storage::instance().subagents(pid).get(pid, subid, row, err);
}

namespace {

// 建子会话：绑上下文 + 灌 worker 角色的 prompt/工具基线。
// 参数：parent_ctx = 父会话上下文；spec = 任务书；subid = 子 Agent 标识；child_sid = 子会话 sid。
// 返回子会话句柄（调用方负责销毁）。
Session& prepareChildSession(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                             long long subid, const std::string& child_sid) {
    const agent::infra::AgentContext child_ctx = buildChildContext(parent_ctx, spec, subid);
    Session& child = Agent::instance().createSession(child_sid);
    child.bindContext(child_ctx);
    const SubAgentConfig cfg = subAgentConfig();
    child.setAgentPrompts(cfg.worker_prompt_segments);
    child.setResultSummaryRequired(cfg.worker_result_summary_required);
    agent::infra::Infra::instance().tools().setBaseline(
        child_sid, workerToolSet(child_ctx.depth), cfg.worker_allowed_tools);
    return child;
}

// 把子 Agent 注册进注册表（占位 + 状态落库 = running）。
// 参数：parent_ctx / spec / subid / child_sid / child = 子会话与任务书。
void registerChild(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                   long long subid, const std::string& child_sid, Session& child) {
    SubAgentEntry entry;
    entry.subid = subid;
    entry.parent_sid = parent_ctx.session_id;
    entry.child_sid = child_sid;
    entry.title = spec.title;
    entry.status = "running";
    entry.cancel_hook = [&child]() { child.requestCancel(); };
    SubAgentRegistry::instance().registerAgent(entry);
    std::string e;
    agent::storage::Storage::instance().subagents(parent_ctx.project_id)
        .setState(parent_ctx.project_id, subid, kSubAgentRunning, "", &e);
}

// 跑一个已建行的子 Agent:建 Session → 灌初始消息 → 跑 → 收口 → 销毁 Session。
bool runChildSession(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                     long long subid, std::vector<agent::infra::Message> initial,
                     const std::string& user_input, SubAgentResult* out, std::string* err) {
    const long long pid = parent_ctx.project_id;
    const std::string child_sid = childSessionId(parent_ctx.session_id, subid);
    const std::string saved_active = Agent::instance().activeSessionId();
    Session& child = prepareChildSession(parent_ctx, spec, subid, child_sid);
    registerChild(parent_ctx, spec, subid, child_sid, child);

    RunOutcome outcome;
    const auto token = child.events().subscribe(
        agent::product::AgentEventKind::RoundEnd,
        [&outcome](const agent::product::AgentEvent& e) { outcome.absorb(e); });
    SubAgentForwarder forwarder(parent_ctx.session_id, spec.parent_tool_call_id, subid, spec.title);
    forwarder.attach(child.events());

    const auto t0 = std::chrono::steady_clock::now();
    child.dialog().session().set(initial);
    CancelWatchdog watchdog;
    watchdog.start(subid, spec.timeout_sec);
    child.runTask(user_input);
    watchdog.stopAndJoin();
    child.events().unsubscribe(token);
    forwarder.detach(child.events());
    const long long duration_ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();

    const bool cancelled = SubAgentRegistry::instance().isCancelRequested(subid);
    // 🔴 取消原因必须在注销之前取（注销后注册表里就没这行了）。
    const int cancel_reason = SubAgentRegistry::instance().cancelReason(subid);
    SubAgentResult res = collectResult(subid, spec.agent_id, outcome, cancelled, cancel_reason,
                                       duration_ms, takeChangelist(child_sid));
    applySubUsage(pid, parent_ctx.conversation_id, subid, &res);
    forwarder.emitDone(runStatusText(res.status));
    writeSubAgentRow(pid, parent_ctx.conversation_id, parent_ctx.message_id, subid, res);
    SubAgentRegistry::instance().unregisterAgent(subid);
    Agent::instance().destroySession(child_sid);
    if (!saved_active.empty()) Agent::instance().activateSession(saved_active);
    if (out) *out = res;
    return true;
}

}  // namespace

bool runSubAgent(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                  SubAgentResult* out, std::string* err) {
    const int limit = parent_ctx.max_concurrent_subagents > 0
                          ? parent_ctx.max_concurrent_subagents
                          : subAgentConfig().max_concurrent;
    const long long model_mid = spec.model_mid > 0 ? spec.model_mid
                                                    : modelMidByName(parent_ctx.llm.model);
    std::string e;
    const long long subid = createSubAgentRow(parent_ctx, spec, model_mid, &e);
    if (subid <= 0) {
        if (err) *err = e.empty() ? "建子 Agent 行失败" : e;
        // 🔴 建行失败原先**一条日志都没有** ⇒ 错误页签里查不到。
        agent::product::support::logError(parent_ctx, "subagent.create", *err, true);
        return false;
    }
    // 名额占位与上限判定在注册表锁内一步完成(消除 TOCTOU)。
    if (!SubAgentRegistry::instance().reserveSlot(subid, parent_ctx.session_id, limit)) {
        const std::string msg = "已达并发上限(" + std::to_string(limit) + "),稍后再试";
        agent::storage::Storage::instance().subagents(parent_ctx.project_id).setState(
            parent_ctx.project_id, subid, kSubAgentFailed, msg, &e);
        if (err) *err = msg;
        // 🔴 并发上限失败 ⇒ 子 Agent 没起来 ⇒ 中断=是。
        agent::product::support::logError(parent_ctx, "subagent.limit", msg, true);
        return false;
    }
    return runChildSession(parent_ctx, spec, subid, {}, spec.message, out, err);
}

// 子 Agent 后台线程体（被 thread_guard 包裹；异常一律不逃出线程）。
// 🔴 线程体里逃出去的异常 ⇒ std::terminate ⇒ **整个 memoc 进程崩**（不是子 Agent 失败，是整个程序没了）。
//   捕获后：落库（subagentlist.errordata + runstatus=失败）⇒ 错误可查、进程活着。
static void runSubAgentWorker(const agent::infra::AgentContext& parent_copy,
                              const SubAgentSpec& spec_copy, long long id,
                              const std::shared_ptr<std::atomic<bool>>& flag) {
    memoc::util::thread_guard::Context gctx;
    gctx.module = "subagent.spawn";
    gctx.conversation = parent_copy.session_id;
    gctx.detail = "subid=" + std::to_string(id);
    memoc::util::thread_guard::run(gctx, [&]() {
        std::string ignored;
        SubAgentResult res;
        runChildSession(parent_copy, spec_copy, id, {}, spec_copy.message, &res, &ignored);
    }, [&parent_copy, id](const std::string&, const std::string& what) {
        recordSubAgentCrash(parent_copy, id, what);
    });
    flag->store(true);
}

bool spawnSubAgent(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                   long long* subid, std::string* err) {
    const int limit = parent_ctx.max_concurrent_subagents > 0
                          ? parent_ctx.max_concurrent_subagents
                          : subAgentConfig().max_concurrent;
    const long long model_mid = spec.model_mid > 0 ? spec.model_mid
                                                    : modelMidByName(parent_ctx.llm.model);
    std::string e;
    const long long id = createSubAgentRow(parent_ctx, spec, model_mid, &e);
    if (id <= 0) {
        if (err) *err = e.empty() ? "建子 Agent 行失败" : e;
        agent::product::support::logError(parent_ctx, "subagent.create", *err, true);
        return false;
    }
    // 🔴 上限判定与占位**同一把锁内**完成 ⇒ 两次并发 spawn 不会同时放行。
    //    起线程**之前**先占名额：否则线程还没跑到 registerAgent 时 runningCount 仍是 0
    //    ⇒ 连续 spawn 多个会全部通过上限检查 ⇒ 并发上限形同虚设。
    if (!SubAgentRegistry::instance().reserveSlot(id, parent_ctx.session_id, limit)) {
        const std::string msg = "已达并发上限(" + std::to_string(limit) + ")";
        agent::storage::Storage::instance().subagents(parent_ctx.project_id).setState(
            parent_ctx.project_id, id, kSubAgentFailed, msg, &e);
        if (err) *err = msg;
        agent::product::support::logError(parent_ctx, "subagent.limit", msg, true);
        return false;
    }
    auto done = std::make_shared<std::atomic<bool>>(false);
    auto flag = done;
    const agent::infra::AgentContext parent_copy = parent_ctx;
    const SubAgentSpec spec_copy = spec;
    std::thread worker([parent_copy, spec_copy, id, flag]() {
        runSubAgentWorker(parent_copy, spec_copy, id, flag);
    });
    SubAgentRegistry::instance().addSpawnTask(id, done, std::move(worker));
    if (subid) *subid = id;
    return true;
}

}  // namespace agent::product::subagent
