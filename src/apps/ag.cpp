// ag.cpp —— 轻量壳：读 registry.db 模型库 → 拼 argv → 子进程执行 agent_cli（对话逻辑全在其内）。
// 日志 / yaml 一律锚定 exeDir。🔴 2026-10-19：TUI 已随 apps 精简删除，`--tui` 转发路径一并移除。
#include "../midware/_util/midware_storage.h"   // midware::Store / applyModelCatalogToSettings / paths::storageRoot
#include "../utils/platform/platform.h"
#include "../utils/process.h"
#include "../utils/support/args.h"
#include "../utils/support/settings.h"

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

// 平台差异只有两处：可执行文件名带不带 .exe、控制台代码页要不要切 UTF-8。
#ifdef _WIN32
constexpr const char* kAgentCliExe = "agent_cli.exe";
constexpr const char* kSelfExeName = "ag.exe";
#else
constexpr const char* kAgentCliExe = "agent_cli";
constexpr const char* kSelfExeName = "ag";
#endif

// 默认值（库里没有默认模型时的最终兜底，与 agent_cli 保持一致）
constexpr const char* kDefaultBaseUrl = "http://127.0.0.1:8091/v1";
constexpr const char* kDefaultModel   = "qwen27B";

// 启动 agent_cli 执行对话，返回其退出码；启动失败返回 -1。
// 必须用自身目录下的绝对路径：POSIX 的 execvp 不搜当前目录，只写裸命令名会以 127 退出。
int runAgentCli(const std::vector<std::string>& args) {
    std::string cmd;
    for (const auto& a : args) {
        if (!cmd.empty()) cmd += " ";
        cmd += "\"" + a + "\"";
    }
    proc::StartOptions opt;
    opt.join_job = false;
    opt.with_pipes = false;
    opt.tag = "ag";
    const std::string exe = (std::filesystem::path(plat::ExeDir()) / kAgentCliExe).string();
    proc::Proc p = proc::StartU8(exe, cmd, opt);
    if (p.pid <= 0) {
        std::cerr << "[ag] 启动 " << exe << " 失败\n";
        return -1;
    }
    unsigned long code = 1;
    if (!proc::WaitExit(p, 0xFFFFFFFFu, &code)) code = 1;
    proc::Close(p);
    return static_cast<int>(code);
}

} // namespace

// 业务函数（main 编排用）：每个函数对应 main 里的一段业务，参数/返回值明确，
// 不再嵌套在 main 里。改完顺序 = 改 main 函数体的调用顺序。

// 从 registry.db 的 providers ∪ models 读模型表（🔴 v1.14.0 settings.json 已删除）。
// 走 midware 适配层（Store::applyModelCatalogToSettings）→ 新 Storage facade。
static agent::AgentSettings loadModelCatalog() {
    agent::AgentSettings st;
    midware::Store::instance().open(midware::paths::storageRoot(), nullptr);
    midware::applyModelCatalogToSettings(st);
    return st;
}

// 选模型：--model-id > 库里的默认模型（is_default=1）> 内置默认；命令行/环境变量仍可覆盖字段。
// 任一输出 baseurl/modelid 为空 => useModel=false，调用方走最终兜底。
struct ModelFields { std::string baseurl, modelid, apikey; bool fromCatalog = false; };
static ModelFields resolveModel(const agent::Args& args, const agent::AgentSettings& st) {
    ModelFields m;
    std::string sel = args.get("model-id", "AGENT_MODEL", "");
    if (sel.empty()) sel = st.default_model_id;
    if (!sel.empty()) {
        auto it = st.models.find(sel);
        if (it != st.models.end()) {
            m.baseurl = it->second.baseurl;
            m.modelid = it->second.modelid;
            m.apikey  = it->second.apikey;
            m.fromCatalog = true;
        } else {
            std::cerr << "[ag] 未在模型库（registry.db providers/models）找到模型 \"" << sel
                      << "\"，回退内置默认\n";
        }
    }
    m.baseurl = args.get("baseurl", "AGENT_BASE_URL",
                         m.fromCatalog ? m.baseurl : kDefaultBaseUrl);
    m.modelid = args.get("modelid", "AGENT_MODEL_ID",
                         m.fromCatalog ? m.modelid : kDefaultModel);
    m.apikey  = args.get("apikey",  "AGENT_API_KEY",  m.apikey);
    return m;
}

// 项目路径：命令行 --project-path > 环境变量 AGENT_PROJECT_PATH > 当前工作目录。
// 取不到当前目录时返回空串，由调用方决定是否跳过。
static std::string resolveProjectPath(const agent::Args& args) {
    std::string p = args.get("project-path", "AGENT_PROJECT_PATH", "");
    if (!p.empty()) return p;
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    return ec ? "" : cwd.string();
}

// MCP server：--mcp-server（任意一个）> MCP_SERVER > 库里的 mcp_server > 同目录 mcp_server。
static std::string resolveMcpServer(const agent::Args& args,
                                    const agent::AgentSettings& st,
                                    const std::string& exedir) {
    auto v = args.getAll("mcp-server");
    if (!v.empty()) return v[0];
    std::string e = args.get("mcp-server", "MCP_SERVER", "");
    if (!e.empty()) return e;
    if (!st.mcp_server.empty()) return st.mcp_server;
    return (std::filesystem::path(exedir) / "mcp_server").string();
}

// 一次运行的全部输入：main 逐段解析后填这里，再交给 buildAgentCliArgs 拼 argv。
struct RunSpec {
    const agent::Args* args = nullptr;
    ModelFields model;
    std::string project;   // 工具操作锚点
    std::string mcp;       // mcp_server 路径
    std::string exedir;    // 本程序所在目录（日志/yaml 锚点）
    std::string content;   // 任务文本
    bool stopOnFail = false;
};

// 日志文件表：key = agent_cli 的 argv 名，env = 同名环境变量，fname = 默认落到 <exeDir>/logs/ 下的文件名。
struct LogFileSpec { const char* key; const char* env; const char* fname; };
constexpr LogFileSpec kLogFiles[] = {
    {"trace",          "AGENT_TRACE",          "llm_trace.jsonl"},
    {"request-trace",  "AGENT_REQUEST_TRACE",  "llm_request.jsonl"},
    {"response-trace", "AGENT_RESPONSE_TRACE", "llm_response.jsonl"},
    {"tool-trace",     "AGENT_TOOL_TRACE",     "llm_tool.jsonl"},
    {"mcp-trace",      "AGENT_MCP_TRACE",      "llm_mcp.jsonl"},
    {"content-trace",  "AGENT_CONTENT_TRACE",  "llm_content.log"},
    {"msg-trace",      "AGENT_MSG_TRACE",      "llm_msg.log"},
    {"warn-log",       "AGENT_WARN_LOG",       "warn.log"},
    {"guard-log",      "AGENT_GUARD_LOG",      "llm.loop.log"},
};

// 打印用法（content 为空时由 main 调用）
static void printUsage() {
    std::cout << "用法: " << kSelfExeName << " \"一句话任务\" [--model-id MODEL_ID] [--baseurl URL] [--modelid 模型]\n"
              << "     读 registry.db 的模型库（providers/models）取默认模型（is_default=1 那条），\n"
              << "     调用 " << kAgentCliExe << " 执行对话。\n"
              << "     --model-id 可指定用哪个模型（模型库里的 model_id）。\n"
              << "示例: " << kSelfExeName << " 帮我查看 AGENTS.md 里写了的代码规则\n"
              << "      " << kSelfExeName << " --model-id MiniMax-M3 帮我写一个 python 脚本\n";
}

// 用户显式指定（哨兵 -1 = 未指定）才转发，且钳到硬上限：用户传小值通常是想压低配置表的值，
// 故取 min 而非 max。硬上限与配置表现状对齐，配置表改了要同步这里。
static void appendBoundedInt(std::vector<std::string>& cli, const agent::Args& args,
                            const char* key, const char* env, int hardMax) {
    constexpr int kUnset = -1;
    int v = (int)args.getInt(key, env, kUnset);
    if (v == kUnset) return;
    if (v > hardMax) v = hardMax;
    cli.push_back(std::string("--") + key);
    cli.push_back(std::to_string(v));
}

static void appendModelArgs(std::vector<std::string>& cli, const ModelFields& m) {
    cli.push_back("--baseurl"); cli.push_back(m.baseurl);
    cli.push_back("--modelid"); cli.push_back(m.modelid);
    if (!m.apikey.empty()) { cli.push_back("--apikey"); cli.push_back(m.apikey); }
}

static void appendTargetArgs(std::vector<std::string>& cli, const RunSpec& s) {
    if (!s.project.empty()) { cli.push_back("--project-path"); cli.push_back(s.project); }
    cli.push_back("--mcp-server"); cli.push_back(s.mcp);
}

// 超时/轮次/步数：ag 不传就不放 argv，让 agent_cli 走自己的配置表。
static void appendRoundArgs(std::vector<std::string>& cli, const RunSpec& s) {
    appendBoundedInt(cli, *s.args, "timeout",         "AGENT_TIMEOUT",         600);
    appendBoundedInt(cli, *s.args, "max-rounds",      "AGENT_MAX_ROUNDS",      999);
    appendBoundedInt(cli, *s.args, "max-round-steps", "AGENT_MAX_ROUND_STEPS", 32);
}

// 日志默认落 <exeDir>/logs/；目录不存在时先建出来（建失败不致命，由 agent_cli 报错）。
static void appendLogArgs(std::vector<std::string>& cli, const RunSpec& s) {
    const std::filesystem::path logDir = std::filesystem::path(s.exedir) / "logs";
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    for (const LogFileSpec& f : kLogFiles) {
        std::string p = s.args->get(f.key, f.env, "");
        if (p.empty()) p = (logDir / f.fname).string();
        cli.push_back(std::string("--") + f.key);
        cli.push_back(p);
    }
}

// 把模型/路径/MCP/轮次/失败策略/日志/内容统一收敛到 agent_cli 的 argv。
// 单一职责：只拼参数，不做策略决策（策略都在上面的 resolve* / RunSpec 里）。
static std::vector<std::string> buildAgentCliArgs(const RunSpec& s) {
    std::vector<std::string> cli;
    appendModelArgs(cli, s.model);
    appendTargetArgs(cli, s);
    appendRoundArgs(cli, s);
    cli.push_back("--stop-on-fail"); cli.push_back(s.stopOnFail ? "1" : "0");
    appendLogArgs(cli, s);
    cli.push_back("--content"); cli.push_back(s.content);
    return cli;
}

// 任务文本：--content / AGENT_CONTENT 优先；否则把全部位置参数拼成一句话。
// 返回 true 表示拿到了内容；false 表示需要打印用法并退出（main 决定如何提示）。
static bool resolveContent(const agent::Args& args, std::string& content) {
    content = args.get("content", "AGENT_CONTENT", "");
    if (!content.empty()) return true;
    for (const auto& p : args.positional()) {
        if (!content.empty()) content += " ";
        content += p;
    }
    return !content.empty();
}

// db 模块初始化（registry 通道）：模型库从这里读。失败不致命 —— 通道按需自愈重试，
// 真读不到只回退内置默认模型，不阻塞本次运行。
static void initRegistryDb() {
    std::string dberr;
    if (!midware::Store::instance().open(midware::paths::storageRoot(), &dberr)) {
        std::cerr << "[ag] db 模块初始化失败（模型库可能读不到，回退内置默认）: " << dberr << "\n";
    }
}

// 逐段解析运行输入（模型 / 项目 / MCP / 失败策略）。content 由 resolveContent 另填。
static void fillRunSpec(RunSpec& s, const agent::Args& args, const agent::AgentSettings& st) {
    s.exedir = plat::ExeDir();
    s.model = resolveModel(args, st);
    s.project = resolveProjectPath(args);
    s.mcp = resolveMcpServer(args, st, s.exedir);
    s.stopOnFail = args.getInt("stop-on-fail", "AGENT_STOP_ON_FAIL", st.stop_on_fail ? 1 : 0) != 0;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    agent::Args args(agent::utf8Args(argc, argv));

    initRegistryDb();
    const agent::AgentSettings st = loadModelCatalog();
    RunSpec spec;
    spec.args = &args;
    fillRunSpec(spec, args, st);

    const bool hasContent = resolveContent(args, spec.content);
    if (!hasContent) { printUsage(); return 1; }

    if (spec.model.baseurl.empty() || spec.model.modelid.empty()) {
        std::cout << "错误：baseurl/modelid 未配置（请在模型库里配一个默认模型，或传 --baseurl/--modelid）\n";
        return 1;
    }

    std::vector<std::string> cli = buildAgentCliArgs(spec);
    return runAgentCli(cli);
}