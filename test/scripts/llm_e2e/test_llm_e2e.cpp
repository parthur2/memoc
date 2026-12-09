// test_llm_e2e.cpp —— 真实 LLM 端到端:多轮对话 + 对话数据入库(四表)。
// 场景:复制真实 registry.db → 建项目 → 走 agent 新架构跑两轮真实对话 → 断言四表落库。
// 断言点 E1..E5:真实响应 / 工具真执行 / 四表落库 / assistant 正文非空 / 多轮历史被载入;缺 registry.db 时 SKIP 并以 0 退出。
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/infra.h"
#include "infra/prompt/agent.h"
#include "midware/_util/midware_storage.h"
#include "product/agent.h"
#include "product/event/agent_event.h"
#include "product/session/session.h"
#include "storage/product/bridge/facade/storage.h"

namespace fs = std::filesystem;

#ifndef MEMOC_REAL_REGISTRY
#define MEMOC_REAL_REGISTRY ""
#endif

static int g_fail = 0;
static int g_total = 0;

struct Checker {
    const char* name = nullptr;
    bool ok = true;
    std::string why;
    void req(bool cond, const std::string& exp, const std::string& act) {
        if (cond) return;
        ok = false;
        if (!why.empty()) why += "; ";
        why += "expected[" + exp + "] actual[" + act + "]";
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

static std::string exeDirOf(const char* argv0) {
    fs::path p = fs::absolute(fs::path(argv0));
    return p.parent_path().string();
}

static long long countRows(long long pid, const std::string& table) {
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    auto rows = db.project(pid).query("SELECT COUNT(*) AS cnt FROM " + table, {}, &e);
    if (!e.empty() || rows.empty()) return -1;
    return std::atoll(rows.front().get("cnt").c_str());
}

static std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static std::vector<std::string> readLines(const std::string& path) {
    std::vector<std::string> out;
    std::ifstream f(path, std::ios::binary);
    if (!f) return out;
    std::string line;
    while (std::getline(f, line)) out.push_back(line);
    return out;
}

// 从正文里挑一段"JSON 安全"的子串(不含引号/反斜杠/控制字符),用于跨请求体比对
static std::string safeMarker(const std::string& text) {
    std::string cur;
    for (char c : text) {
        if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20) {
            if (cur.size() >= 8) return cur.substr(0, 8);
            cur.clear();
            continue;
        }
        cur += c;
    }
    return cur.size() >= 8 ? cur.substr(0, 8) : std::string();
}
// 准备阶段的返回码：0 = 继续；1 = 真失败；2 = 环境不具备（SKIP，退出码 0）。
enum PrepareResult { K_OK = 0, K_FAIL = 1, K_SKIP = 2 };

// 端到端跑一轮要共享的状态（临时根 / 项目 / 模型 / 会话 / 助手正文）。
struct E2eEnv {
    std::string exe_dir;
    fs::path tmp;
    std::string root;
    std::string work_dir;
    std::string req_log;
    long long pid = 0;
    agent::infra::LLMConfig llm;
    agent::product::Session* sess = nullptr;
    std::string assistant_text;
    std::vector<std::string> reqs;
};

// 一轮对话结束后的统计快照（消息/轮/工具/日志行数 + 请求数 + 助手正文）。
struct TurnStats {
    long long msgs = 0;
    long long rounds = 0;
    long long tools = 0;
    long long logs = 0;
    size_t reqs = 0;
    std::string reply;
};

// 准备临时存储根:复制真实 registry.db(带 provider / api_key / 默认模型)并开库。
static int prepareStore(E2eEnv& env, const std::string& real_registry) {
    env.tmp = fs::temp_directory_path() / "memoc_llm_e2e_test";
    fs::remove_all(env.tmp);
    fs::create_directories(env.tmp);
    env.root = env.tmp.string();
    env.work_dir = (env.tmp / "work").string();
    fs::create_directories(env.work_dir);
    env.req_log = (env.tmp / "llm_request.log").string();

    std::error_code ec;
    fs::copy_file(fs::path(real_registry), fs::path(env.root) / "registry.db",
                  fs::copy_options::overwrite_existing, ec);
    if (ec) {
        std::printf("FAIL 复制 registry.db: %s\n", ec.message().c_str());
        return K_FAIL;
    }

    auto& store = midware::Store::instance();
    std::string err;
    if (!store.open(env.root, &err)) {
        std::printf("FAIL store open: %s\n", err.c_str());
        return K_FAIL;
    }
    return K_OK;
}

// 取默认模型(provider + model 都来自真实 registry.db)。
static int resolveModel(E2eEnv& env) {
    auto& store = midware::Store::instance();
    for (const auto& p : store.listProviders()) {
        if (p.status == 0) continue;
        for (const auto& m : store.listModels(p.id)) {
            if (m.status == 0) continue;
            if (!m.is_default) continue;
            env.llm.model = m.model_id;
            env.llm.base_url = p.base_url;
            env.llm.api_key = p.api_key;
            env.llm.api_type = p.api_type;
            env.llm.support_vision = (m.model_type == "multimodal");
        }
    }
    if (!env.llm.valid()) {
        std::printf("SKIP llm_e2e: registry.db 里没有可用 provider/model\n");
        return K_SKIP;
    }
    std::printf("[llm_e2e] model=%s base=%s key_len=%zu\n", env.llm.model.c_str(),
                env.llm.base_url.c_str(), env.llm.api_key.size());
    return K_OK;
}

// 建项目(新 project.db 由 storage 自动建表) + agent 装配(会话 / 上下文 / 日志路径)。
static int setupAgent(E2eEnv& env) {
    auto& store = midware::Store::instance();
    std::string err;
    env.pid = store.ensureProject(1, env.work_dir.c_str(), "llm-e2e", &err);
    if (env.pid <= 0) {
        std::printf("FAIL ensureProject: %s\n", err.c_str());
        return K_FAIL;
    }

    std::string aerr;
    if (!agent::product::Agent::instance().init(&aerr)) {
        std::printf("FAIL Agent::init: %s\n", aerr.c_str());
        return K_FAIL;
    }
    env.sess = &agent::product::Agent::instance().createSession("e2e-sid");

    // agent 定义(yaml)—— 与生产同源。
    // 🔴 用 worker.yaml（执行者角色）：本用例验证的是「Agent 调工具写文件」这条链路，
    //    那是 worker 的职责；scheduler 是纯调度角色（只有 10 个调度/查询工具，本就没有 file_write）。
    const agent::AgentDef def = agent::AgentDef::loadFromYaml(env.exe_dir + "/worker.yaml");
    if (!def.prompt.empty()) env.sess->setAgentPrompts(def.prompt);

    agent::infra::AgentContext ctx;
    ctx.session_id = "e2e-sid";
    ctx.project_id = env.pid;
    // 占位:Core 会用 SessionLifecycle 换成真实 rowid
    ctx.conversation_id = 0;
    ctx.message_id = 1;
    ctx.llm = env.llm;
    ctx.project_dir = env.work_dir;
    ctx.max_rounds = 4;
    ctx.max_steps = 4;
    ctx.log_paths.llm_request = env.req_log;
    ctx.log_paths.llm_content = (env.tmp / "llm_content.log").string();
    env.sess->bindContext(ctx);
    return K_OK;
}

// 第 1 轮:要求写文件(强制工具调用)。模型偶尔只答不调工具 ⇒ 最多重试 3 次。
static TurnStats runTurn1(E2eEnv& env) {
    const std::string turn1_asks[] = {
        "请用 file_write 工具把文本 hello-e2e-ok 写入文件 e2e_out.txt(相对当前工作目录),"
        "写完后用一句话说明结果。",
        "必须调用 file_write 工具:把文本 hello-e2e-ok 写入 e2e_out.txt(相对路径)。"
        "不要用文字描述步骤,直接调用工具。",
        "调用 file_write 工具,参数 path=e2e_out.txt、content=hello-e2e-ok。现在就调用。",
    };
    TurnStats s;
    int attempts = 0;
    for (; attempts < 3; ++attempts) {
        env.assistant_text.clear();
        env.sess->runTask(turn1_asks[attempts]);
        s.reply = env.assistant_text;
        s.msgs   = countRows(env.pid, "messagelist");
        s.rounds = countRows(env.pid, "roundlist");
        s.tools  = countRows(env.pid, "toolcalls");
        s.logs   = countRows(env.pid, "oplogs");
        s.reqs   = readLines(env.req_log).size();
        if (s.tools > 0) break;
    }
    std::printf("[llm_e2e] turn1 attempts=%d tools=%lld\n", attempts + 1, s.tools);
    return s;
}

// 第 2 轮:验证多轮(历史应被带进请求)。
static TurnStats runTurn2(E2eEnv& env) {
    const std::string turn2 = "上一轮你写了哪个文件?只回答文件名。";
    env.sess->runTask(turn2);
    TurnStats s;
    s.reply = env.assistant_text;

    s.msgs = countRows(env.pid, "messagelist");
    s.rounds = countRows(env.pid, "roundlist");
    s.tools = countRows(env.pid, "toolcalls");
    s.logs = countRows(env.pid, "oplogs");
    return s;
}

static void checkE1(const TurnStats& s1, const TurnStats& s2) {
    Checker c{"E1 real LLM replied", true, {}};
    c.req(!s1.reply.empty(), "第 1 轮正文非空", "len=" + std::to_string(s1.reply.size()));
    c.req(!s2.reply.empty(), "第 2 轮正文非空", "len=" + std::to_string(s2.reply.size()));
    c.report();
}

static void checkE2(const std::string& work_dir) {
    Checker c{"E2 file_write executed", true, {}};
    const fs::path out = fs::path(work_dir) / "e2e_out.txt";
    c.req(fs::exists(out), "e2e_out.txt 存在", out.string());
    if (fs::exists(out)) {
        const std::string body = readFile(out.string());
        c.req(body.find("hello-e2e-ok") != std::string::npos,
              "文件含 hello-e2e-ok", body.substr(0, 80));
    }
    c.report();
}

static void checkE3(const TurnStats& s2) {
    Checker c{"E3 four tables persisted", true, {}};
    c.req(s2.msgs > 0, "messagelist>0", std::to_string(s2.msgs));
    c.req(s2.rounds > 0, "roundlist>0", std::to_string(s2.rounds));
    c.req(s2.tools > 0, "toolcalls>0", std::to_string(s2.tools));
    c.req(s2.logs > 0, "oplogs>0", std::to_string(s2.logs));
    c.report();
}

static void checkE4(long long pid) {
    std::string err;
    Checker c{"E4 assistant message body non-empty", true, {}};
    auto rows = agent::storage::Storage::instance().db().project(pid).query(
        "SELECT result FROM messagelist WHERE result!='' LIMIT 1", {}, &err);
    c.req(!rows.empty(), "存在 assistant 消息行(result 非空)", "0 行");
    if (!rows.empty()) {
        const std::string content = rows.front().get("result");
        c.req(!content.empty(), "assistant 正文非空", "len=0");
    }
    c.report();
}

// 从日志行里取**最后一条请求体**（phase=request 的那行）。
// 🔴 日志里 request 与 result 两条记录**交错**写入 ⇒ 直接取最后一行会拿到 result 记录
//    （它没有请求体）⇒ 断言永远失败。参数：lines = 日志行；out = 请求体原文（可空）。
static std::string lastRequestBody(const std::vector<std::string>& lines) {
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        if (it->find("\"phase\":\"request\"") == std::string::npos) continue;
        const size_t k = it->find("\"request_body\":");
        if (k == std::string::npos) continue;
        return *it;
    }
    return {};
}

static void checkE5(const TurnStats& s1, const TurnStats& s2, const std::vector<std::string>& reqs) {
    Checker c{"E5 multi-turn history carried", true, {}};
    c.req(reqs.size() > s1.reqs, "第 2 轮有新请求", std::to_string(reqs.size()));
    c.req(s2.msgs > s1.msgs, "第 2 轮新增消息", std::to_string(s2.msgs - s1.msgs));
    c.req(s2.rounds > s1.rounds, "第 2 轮新增 round", std::to_string(s2.rounds - s1.rounds));
    c.req(s2.logs > s1.logs, "第 2 轮新增日志", std::to_string(s2.logs - s1.logs));
    const std::string marker = safeMarker(s1.reply);
    if (!marker.empty() && reqs.size() > s1.reqs) {
        const std::string last = lastRequestBody(reqs);
        c.req(last.find(marker) != std::string::npos,
              "最后请求体含第 1 轮正文片段[" + marker + "]",
              "未找到(日志行数=" + std::to_string(reqs.size()) + ")");
    }
    c.report();
}

// 打印两轮的统计快照（消息/轮/工具/日志行数 + 请求数 + 助手正文长度）。
static void printSummary(const TurnStats& s1, const TurnStats& s2, const E2eEnv& env) {
    std::printf("[llm_e2e] msgs %lld→%lld | rounds %lld→%lld | tools %lld→%lld | "
                "oplogs %lld→%lld | requests %zu→%zu\n",
                s1.msgs, s2.msgs, s1.rounds, s2.rounds, s1.tools, s2.tools,
                s1.logs, s2.logs, s1.reqs, env.reqs.size());
    std::printf("[llm_e2e] reply1 len=%zu | reply2 len=%zu\n", s1.reply.size(), s2.reply.size());
}

int main(int argc, char** argv) {
    (void)argc;
    const std::string exe_dir = exeDirOf(argv[0]);
    const std::string real_registry = MEMOC_REAL_REGISTRY;

    if (real_registry.empty() || !fs::exists(fs::path(real_registry))) {
        std::printf("SKIP llm_e2e: 未找到真实 registry.db(%s)\n", real_registry.c_str());
        return 0;
    }

    E2eEnv env;
    env.exe_dir = exe_dir;
    int rc = prepareStore(env, real_registry);
    if (rc != K_OK) return rc == K_SKIP ? 0 : 1;
    rc = resolveModel(env);
    if (rc != K_OK) return rc == K_SKIP ? 0 : 1;
    rc = setupAgent(env);
    if (rc != K_OK) return 1;

    // 事件流:收集助手正文
    auto token = env.sess->events().subscribe(agent::product::AgentEventKind::TextDelta,
                                         [&](const agent::product::AgentEvent& e) {
                                             env.assistant_text += e.text_delta;
                                         });
    (void)token;

    const TurnStats s1 = runTurn1(env);
    const TurnStats s2 = runTurn2(env);
    env.reqs = readLines(env.req_log);

    checkE1(s1, s2);
    checkE2(env.work_dir);
    checkE3(s2);
    checkE4(env.pid);
    checkE5(s1, s2, env.reqs);

    printSummary(s1, s2, env);

    // 显式收口(与 apps/agent_cli.cpp 同序):先收 agent(停 Infra),再关 storage
    agent::product::Agent::instance().shutdown();
    midware::Store::instance().close();
    std::printf("== llm_e2e: %d/%d PASS ==\n", g_total - g_fail, g_total);
    std::fflush(stdout);
    return g_fail;
}