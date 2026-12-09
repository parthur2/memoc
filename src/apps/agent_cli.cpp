// apps/agent_cli.cpp —— CLI 入口（新 Agent 架构）：one-shot / stdin-loop / 配置写入通道。
// 完整用法与已退役参数见 doc/product/official/app/agent_cli.md（此处只留 3 行文件头说明）。
// 🔴 旧架构静态库（agent_dialog/core/llm/mcp/guard）已随旧树删除，只依赖 agent_infra + agent_product。
#include "agent_cli_config.h"
#include "agent_cli_internal.h"
#include "agent_cli_toastlog.h"

#include "infra/prompt/agent.h"
#include "infra/infra.h"
#include "infra/tool/toolsmanager/tools_manager.h"
#include "internal/internal.h"     // 内部机制注册表(压缩等)
#include "product/agent.h"
#include "product/core/core.h"
#include "product/event/agent_event.h"
#include "product/event/agent_event_bus.h"
#include "product/session/session.h"
#include "product/agent_registry.h"
#include "product/subagent/sub_agent_types.h"
#include "storage/product/bridge/bootstrap/registry_bootstrap.h"
#include "storage/product/bridge/facade/storage.h"
#include "support/os_util.h"
#include "support/protocol_tag_filter.h"

#include <cstdio>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

// CLI 用的 session id(单进程单会话;stdin-loop 复用同一个)
constexpr const char* kCliSid = "agent-cli";

// 参数解析:只识别 --content / --stdin-loop / --storage 与配置子命令,其他都当 content。
struct CliArgs {
    bool        stdin_loop = false;
    std::string content;
    std::string storage_path;  // 空 = 走默认
    agent_cli::CfgArgs cfg;    // 配置子命令（action == None 表示没有）
    agent_cli::ToastLogArgs toast;  // 提示日志只读子命令（active == false 表示没有）
    std::string parse_error;   // 参数解析失败的原因（空 = 没失败）
};

CliArgs parseCli(const std::vector<std::string>& u8argv) {
    CliArgs a;
    for (size_t i = 1; i < u8argv.size(); ++i) {
        const std::string& s = u8argv[i];
        if (s == "--stdin-loop") {
            a.stdin_loop = true;
        } else if (s == "--content" && i + 1 < u8argv.size()) {
            a.content = u8argv[i + 1];
            ++i;
        } else if (s == "--storage" && i + 1 < u8argv.size()) {
            a.storage_path = u8argv[i + 1];
            ++i;
        } else if (s == "--cfg-table" && i + 1 < u8argv.size()) {
            a.cfg.base_table = (u8argv[i + 1] == "base");
            ++i;
        } else if (agent_cli::isConfigFlag(s)) {
            if (!agent_cli::parseConfigCmd(s, u8argv, &i, &a.cfg)) {
                a.parse_error = "配置子命令参数错误: " + a.cfg.error;
                return a;
            }
        } else if (agent_cli::isToastLogFlag(s)) {
            if (!agent_cli::parseToastLogCmd(s, u8argv, &i, &a.toast)) {
                a.parse_error = "提示日志子命令参数错误: " + a.toast.error;
                return a;
            }
        } else if (s.rfind("--cfg", 0) == 0) {
            // 🔴 未知/打错的 --cfg-* 一律报错，绝不能落进 one-shot 当聊天内容
            //   （旧 exe 不认识 --cfg-get 时会把它当普通参数 ⇒ 拿配置当 prompt 去跑对话，卡死）。
            a.parse_error = "未知配置子命令: " + s;
            return a;
        } else if (s.empty() || s[0] == '-') {
            // 忽略未知 flag(避免老 CLI 习惯)
        } else if (a.content.empty()) {
            a.content = s;
        }
    }
    return a;
}

// stdout 行协议订阅辅助:text 事件（流式正文，剥离协议标签）。
// 参数:bus = 事件总线；token = 出参订阅令牌；filter = 协议标签过滤器（可空 = 不剥离）。
void subscribeTextStream(agent::product::AgentEventBus& bus,
                         agent::product::AgentEventBus::Token& token,
                         std::shared_ptr<memoc::util::ProtocolTagFilter> filter) {
    using K = agent::product::AgentEventKind;
    token = bus.subscribe(K::TextDelta, [filter](const agent::product::AgentEvent& e) {
        const std::string s = filter ? filter->feed(e.text_delta) : e.text_delta;
        if (s.empty()) return;
        std::fwrite(s.data(), 1, s.size(), stdout);
        std::fflush(stdout);
    });
}

// stdout 行协议订阅辅助:error 事件（带 guard 详情）。
// 参数:bus = 事件总线；token = 出参订阅令牌。
void subscribeErrorStream(agent::product::AgentEventBus& bus,
                          agent::product::AgentEventBus::Token& token) {
    using K = agent::product::AgentEventKind;
    token = bus.subscribe(K::GuardAbort, [](const agent::product::AgentEvent& e) {
        if (e.guard_detail.empty()) {
            std::fprintf(stdout, "\n##error##%s\n", e.guard_category.c_str());
        } else {
            std::fprintf(stdout, "\n##error##%s: %s\n", e.guard_category.c_str(),
                         e.guard_detail.c_str());
        }
        std::fflush(stdout);
    });
}

// stdout 行协议订阅辅助:轮末收尾（flush 过滤残留 + 报轮次失败）。
// 参数:bus = 事件总线；token = 出参订阅令牌；filter = 协议标签过滤器；
//       task_failed = 出参（轮次失败时置位，可空）。
void subscribeFinishStream(agent::product::AgentEventBus& bus,
                           agent::product::AgentEventBus::Token& token,
                           std::shared_ptr<memoc::util::ProtocolTagFilter> filter,
                           bool* task_failed) {
    using K = agent::product::AgentEventKind;
    token = bus.subscribe(K::RoundEnd, [filter, task_failed](const agent::product::AgentEvent& e) {
        const std::string s = filter ? filter->flush() : std::string();
        if (!s.empty()) {
            std::fwrite(s.data(), 1, s.size(), stdout);
            std::fflush(stdout);
        }
        if (e.round.failed) {
            if (task_failed) *task_failed = true;
            if (!e.round.error.empty()) {
                std::fprintf(stdout, "\n##error##round_failed: %s\n", e.round.error.c_str());
                std::fflush(stdout);
            }
        }
    });
}

// stdout 行协议订阅辅助:内部机制（上下文压缩）开始/结束。
// 参数:bus = 事件总线；token = 出参订阅令牌。
void subscribeCompressStream(agent::product::AgentEventBus& bus,
                             agent::product::AgentEventBus::Token& token) {
    using K = agent::product::AgentEventKind;
    token = bus.subscribe(K::Compress, [](const agent::product::AgentEvent& e) {
        std::fprintf(stdout, "\n##compress##%s\n", e.compress.state.c_str());
        std::fflush(stdout);
    });
}

// 订阅 AgentEventBus 推 stdout:midware 之外的 console 用,简单行协议
//   text → ##content##<text>   error → ##error##<msg>   finish → ##finish##<ok|fail>
// 参数:bus = 事件总线；text/error/finish/compress_token = 出参订阅令牌；task_failed = 出参(可空)。
void subscribeStdoutEvents(agent::product::AgentEventBus& bus,
                            agent::product::AgentEventBus::Token& text_token,
                            agent::product::AgentEventBus::Token& error_token,
                            agent::product::AgentEventBus::Token& finish_token,
                            agent::product::AgentEventBus::Token& compress_token,
                            bool* task_failed = nullptr) {
    // 流式协议标签过滤:agent yaml 的 resultsummary 开关打开后,模型会用 <resultsummary>
    // 包裹最终总结 —— 标签不该出现在 stdout 里(内容保留)。
    auto filter = std::make_shared<memoc::util::ProtocolTagFilter>(
        std::vector<std::string>{"resultsummary"});
    subscribeTextStream(bus, text_token, filter);
    subscribeErrorStream(bus, error_token);
    subscribeFinishStream(bus, finish_token, filter, task_failed);
    subscribeCompressStream(bus, compress_token);
    // 总收尾:RoundEnd 之后 Core::runTask 自己清订阅;我们只负责实时输出
}

// 同步 Agent yaml 清单进 registry.db agentlist + 标记 worker 可作子 Agent。
// 没有这一步 worker 的 agent_id 查不到 ⇒ agent_invoke 的 is_subagent 校验必失败。
// 参数：err = 出错原因（可空）。
static void syncAgentCatalog(std::string* err) {
    const std::string agent_dir = agent_cli::exeDir() + "/.memoc/agent";
    std::string serr;
    const int n = agent::product::syncAgentListFromYamlDir(agent_dir, nullptr, &serr);
    if (n < 0 && err) *err = "agentlist 同步失败: " + serr;
    std::string merr;
    if (!agent::product::markSubAgentRole("worker", &merr) && err) {
        *err = "worker 标记失败: " + merr;
    }
}

// 灌子 Agent 角色档案(worker):CLI 也走 scheduler ⇒ 子 Agent 的提示段/白名单/agent_id 在这里灌。
// 参数：err = 出错原因（可空）。
static void applySubAgentRole(std::string* err) {
    const agent::AgentDef worker = agent::AgentDef::loadFromYaml(
        agent_cli::exeDir() + "/.memoc/agent/worker.yaml");
    agent::product::subagent::SubAgentConfig scfg;
    scfg.worker_agent_name = "worker";
    scfg.worker_prompt_segments = worker.prompt;
    scfg.worker_allowed_tools = worker.allowed_tools;
    scfg.worker_result_summary_required = worker.resultsummary;
    scfg.worker_shell_no_result_commands = worker.shell_no_result_commands;
    scfg.worker_agent_id = agent::storage::Storage::instance().agents().agentIdByName("worker");
    agent::product::subagent::setSubAgentConfig(scfg);
    if (scfg.worker_agent_id <= 0 && err) *err = "worker agent_id 查不到（agentlist 没同步？）";
}

// 灌 shell 语义(agent yaml):no_result 命令退出码 1 = 没匹配到。
// 参数：ctx = 会话上下文(出参)；def = 主角色 yaml 定义。
static void applyShellSemantics(agent::infra::AgentContext* ctx, const agent::AgentDef& def) {
    ctx->shell_no_result_commands = def.shell_no_result_commands;
}

// 灌本会话工具基线:按 yaml 的 allowed_tools 白名单过滤进程级 builtin 基线。
// 参数：def = 主角色 yaml 定义（CLI 的主角色是 scheduler：10 个调度/查询工具 + 12 个执行类工具）。
static void applyToolBaseline(const agent::AgentDef& def) {
    auto tools = agent::infra::ToolsManager::filterByAllowed(
        agent::infra::builtinToolBaseline(), def.allowed_tools);
    agent::infra::Infra::instance().tools().setBaseline(
        kCliSid, std::move(tools), def.allowed_tools);
}

// 装配 agent:Bootstrap 取真实项目 + 默认模型 + ConfigProvider,并载入 agent yaml 提示词。
// 返回 false 时 *err 非空(调用方负责收尾退出)。
bool setupAgent(agent::product::Session& sess, agent::infra::AgentContext& ctx,
                const std::string& storage_path, std::string* err) {
    using agent::storage::product::bridge::Bootstrap;
    using agent::storage::product::bridge::BootstrapOptions;
    std::string e;
    if (!agent::storage::Storage::instance().open(storage_path, &e)) {
        if (err) *err = "storage open failed: " + e;
        return false;
    }
    std::error_code ec;
    BootstrapOptions opt;
    opt.ws_id = 1;
    opt.cwd = std::filesystem::current_path(ec).string();
    if (opt.cwd.empty()) opt.cwd = ".";
    opt.display_name = "agent-cli";
    if (!Bootstrap(opt, &ctx, &e)) {
        if (err) *err = "bootstrap failed: " + e;
        return false;
    }
    ctx.session_id = kCliSid;
    // 占位:Core 用 SessionLifecycle::begin 换成真实 rowid
    ctx.conversation_id = 0;
    ctx.message_id = 1;
    ctx.project_dir = opt.cwd;
    ctx.max_rounds = opt.max_rounds;
    ctx.max_steps = opt.max_steps;

    const agent::AgentDef def = agent::AgentDef::loadFromYaml(
        agent_cli::exeDir() + "/.memoc/agent/scheduler.yaml");
    if (!def.prompt.empty()) sess.setAgentPrompts(def.prompt);
    sess.setResultSummaryRequired(def.resultsummary);
    syncAgentCatalog(err);
    applySubAgentRole(err);
    // 内部机制(独立于用户会话的功能性 LLM 对话):压缩等。登记进内部注册表,运行期按名字取。
    {
        std::string ierr;
        const std::string cpath = agent_cli::exeDir() + "/.memoc/agent/compress.yaml";
        if (!agent::internal::InternalRegistry::instance().loadFromYaml(cpath, &ierr)) {
            fprintf(stderr, "[agent_cli] compress.yaml 加载失败: %s\n", ierr.c_str());
        }
    }
    applyShellSemantics(&ctx, def);
    applyToolBaseline(def);
    sess.bindContext(ctx);
    return true;
}

}  // namespace

static int runOneShot(const std::string& content, const std::string& storage_path) {
    std::string err;
    if (!agent::product::Agent::instance().init(&err)) {
        std::fprintf(stderr, "agent init failed: %s\n", err.c_str());
        return 3;
    }
    auto& sess = agent::product::Agent::instance().createSession(kCliSid);
    agent::infra::AgentContext ctx;
    if (!setupAgent(sess, ctx, storage_path, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        agent::product::Agent::instance().shutdown();
        return 2;
    }

    // 订阅 stdout 流(给 console 用)
    auto& bus = sess.events();
    agent::product::AgentEventBus::Token t1, t2, t3, t4;
    // 🔴 task_failed：任一轮失败 ⇒ 任务**没做完**。
    //    以前不管成败都打「##finish##ok」且返回 0 ⇒ 调用方分不出
    //    「任务做完了」与「模型一个字节都没吐（服务端报错/空转）」。
    bool task_failed = false;
    subscribeStdoutEvents(bus, t1, t2, t3, t4, &task_failed);

    sess.runTask(content);

    // 🔴 收尾标记区分成败：ok = 任务做完；fail = 有轮次失败（任务没做完）。
    if (task_failed) {
        std::fprintf(stdout, "\n##finish##fail\n");
        std::fflush(stdout);
    } else {
        std::fprintf(stdout, "\n##finish##ok\n");
        std::fflush(stdout);
    }

    agent::product::Agent::instance().shutdown();
    agent::storage::Storage::instance().close();
    return task_failed ? 1 : 0;
}

static int runStdinLoop(const std::string& storage_path) {
    std::string err;
    if (!agent::product::Agent::instance().init(&err)) {
        std::fprintf(stderr, "agent init failed: %s\n", err.c_str());
        return 3;
    }
    auto& sess = agent::product::Agent::instance().createSession(kCliSid);
    agent::infra::AgentContext ctx;
    if (!setupAgent(sess, ctx, storage_path, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        agent::product::Agent::instance().shutdown();
        return 2;
    }

    auto& bus = sess.events();
    agent::product::AgentEventBus::Token t1, t2, t3, t4;
    bool task_failed = false;
    subscribeStdoutEvents(bus, t1, t2, t3, t4, &task_failed);

    std::string line;
    int rc = 0;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        task_failed = false;
        sess.runTask(line);
        if (task_failed) {
            std::fprintf(stdout, "\n##finish##fail\n");
            rc = 1;
        } else {
            std::fprintf(stdout, "\n##finish##ok\n");
        }
        std::fflush(stdout);
    }

    agent::product::Agent::instance().shutdown();
    agent::storage::Storage::instance().close();
    return rc;
}

int main(int argc, char** argv) {
    std::vector<std::string> u8argv;
    try {
        u8argv = agent_cli::utf8Args(argc, argv);
    } catch (...) {
        std::fprintf(stderr, "argv 解析失败\n");
        return 1;
    }
    if (u8argv.empty()) {
        std::fprintf(stderr, "用法: %s [--stdin-loop | <input>] [--storage <root>]\n", argv[0]);
        return 1;
    }
    CliArgs a = parseCli(u8argv);
    if (!a.parse_error.empty()) {
        std::fprintf(stderr, "%s\n", a.parse_error.c_str());
        std::fputs(agent_cli::configUsage().c_str(), stderr);
        return 1;
    }
    if (a.cfg.action != agent_cli::CfgAction::None) {
        std::string err;
        const int rc = agent_cli::runConfigCmd(a.cfg, a.storage_path, &err);
        if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
        return rc;
    }
    if (a.toast.active) {
        std::string err;
        const int rc = agent_cli::runToastLogCmd(a.toast, a.storage_path, &err);
        if (!err.empty()) std::fprintf(stderr, "%s\n", err.c_str());
        return rc;
    }
    if (!a.stdin_loop && a.content.empty()) {
        std::fprintf(stderr, "用法: %s [--stdin-loop | <input>] [--storage <root>]\n", argv[0]);
        std::fputs(agent_cli::configUsage().c_str(), stderr);
        return 1;
    }
    return a.stdin_loop ? runStdinLoop(a.storage_path)
                        : runOneShot(a.content, a.storage_path);
}
