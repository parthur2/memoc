// midware/project/project_bridge_compress.cpp —— 上下文压缩的配置读写与「压缩测试台」桥命令
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"
#include "../config/agent_config.h"
#include "../config/compress_config.h"
#include "../../agent/internal/compress/compress_lab.h"
#include "../../agent/infra/entity/chunk.h"

#include "support/json_mini.h"
#include "utils/support/thread_guard.h"

#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// 设计要点：
//   ① 四条命令：read_compress_config / write_compress_config / run_compress_test /
//      run_compress_test_result（命令名与前端 webui/src/lib/compresslab.js 逐字一致）。
//   ② run_compress_test 是「起任务 + 轮询结果」两段式：桥命令跑在 CEF 的 **UI 线程**上
//      （OnProcessMessageReceived），同步等一次 LLM（几十秒）会把整个界面冻住 ⇒ 必须挪到后台线程。
//      前端按 job_id 轮询 run_compress_test_result（与既有的 chat_status 兜底轮询同一套路）。
//   ③ 这一层**只做拼装**：配置读写在 midware/config/compress_config.cpp，
//      压缩测试在 agent/internal/compress/compress_lab.cpp（内部机制层）。
namespace midware {

namespace {

// ---- 压缩测试台的任务表（后台线程跑 LLM，前端按 job_id 轮询）----

// 一次压缩测试任务的结果槽。
struct LabJob {
    bool done = false;      // 后台线程是否已跑完
    bool ok = false;        // LLM 调用本身成功（失败时 err 有值）
    std::string err;        // 失败原因（ok=false）/ 「摘要不可用」的诊断（ok=true 时也可能非空）
    Value result;           // 成功时的结果字段（已组装好的 JSON 对象）
};

// 进程级任务表。
struct JobStore {
    std::mutex mu;
    std::map<long long, LabJob> jobs;
    long long seq = 0;
};

// 任务表单例：**故意 new 不释放** —— 静态析构顺序与后台 detached 线程不可控，
// 进程退出时释放一个几十字节的 map 可能正好撞上还在写它的线程 ⇒ 泄漏比崩溃安全。
JobStore& jobStore() {
    static JobStore* s = new JobStore();
    return *s;
}

// 任务表最多留几条（超了从头淘汰最老的）—— 防长期开着设置页把内存吃光。
constexpr size_t kMaxJobs = 16;

// 压缩测试台用的模型 = 全局默认模型（模型库里 is_default 的那条；与真实对话同一套解析口径）。
agent::infra::LLMConfig defaultLlmConfig() {
    AgentConfig& acfg = AgentConfig::instance();
    acfg.ensureLoaded();
    return acfg.llm;
}

// 按**模型行主键 mid** 取模型 → 灌成 LLMConfig（设置页「上下文」页的模型选择器用）。
// mid <= 0 ⇒ 回落全局默认模型（老调用方不传 mid 时的行为，保持不变）。
// 🔴 走 resolveChatModelByMid（mid 是模型行的唯一标识）；名字不是标识（可跨供应商重名）。
bool llmConfigForMid(long long mid, agent::infra::LLMConfig* out, std::string* err) {
    if (mid <= 0) {
        *out = defaultLlmConfig();
        return true;
    }
    provider_store::ChatModelParams mp;
    std::string e;
    if (provider_store::resolveChatModelByMid(mid, &mp, &e) != provider_store::OpStatus::Ok) {
        if (err) {
            *err = e.empty() ? ("模型不存在或已停用（mid=" + std::to_string(mid) + "）") : e;
        }
        return false;
    }
    agent::infra::LLMConfig c;
    c.model = mp.model_id;
    c.base_url = mp.base_url;
    c.endpoint_path = mp.endpoint_path;
    c.api_key = mp.api_key;
    c.api_type = mp.api_type.empty() ? std::string("openai_chat") : mp.api_type;
    c.support_vision = (mp.support_vision != 0);
    c.context_window = mp.context_window;
    c.max_output = mp.max_output;
    c.temperature = mp.temperature;
    // 🔴 jinja 模板变量（思考强度控制）：不继承 ⇒ reasoning 模型在压缩时
    //    照样按模板默认 xhigh 烧几千 token 思考（实测 4920 completion token / 253 秒）。
    c.chat_template_kwargs = mp.chat_template_kwargs;
    *out = std::move(c);
    return true;
}

// params（yaml 里的其它参数）→ JSON 对象。
Value paramsVal(const std::vector<std::pair<std::string, std::string>>& kv) {
    Value o = obj();
    for (const auto& p : kv) o.obj[p.first] = str(p.second);
    return o;
}

// token 用量 → JSON（服务端没报时 valid=false，如实标出来，不编数）。
Value usageVal(const agent::infra::LlmUsage& u) {
    Value o = obj();
    o.obj["valid"] = boolean(u.valid);
    o.obj["prompt_tokens"] = num(u.prompt_tokens);
    o.obj["completion_tokens"] = num(u.completion_tokens);
    o.obj["total_tokens"] = num(u.total_tokens);
    return o;
}

// 后台线程：跑一次压缩测试，把结果写回任务表。
// llm/context/demand: 已在 UI 线程取好的快照（后台线程不再碰 AgentConfig）。
void runLabJob(agent::infra::LLMConfig llm, std::string context, std::string demand,
               long long jobId) {
    agent::internal::compress::LabResult r;
    std::string e;
    Value o = obj();
    const bool okRun = agent::internal::compress::runLabTest(llm, context, demand, &r, &e);
    if (okRun) {
        o.obj["system"] = str(r.system);
        o.obj["user"] = str(r.user);
        o.obj["summary"] = str(r.summary);
        o.obj["think"] = str(r.think);
        o.obj["input_bytes"] = num(r.input_bytes);
        o.obj["summary_bytes"] = num(r.summary_bytes);
        o.obj["summary_pct"] = Value::makeNumber(r.summary_pct);
        o.obj["usage"] = usageVal(r.usage);
        o.obj["latency_ms"] = num(r.latency_ms);
        o.obj["ttft_ms"] = num(r.ttft_ms);
        o.obj["decode_ms"] = num(r.decode_ms);
        o.obj["finish_reason"] = str(r.finish_reason);
    }
    JobStore& st = jobStore();
    std::lock_guard<std::mutex> g(st.mu);
    auto it = st.jobs.find(jobId);
    if (it == st.jobs.end()) return;
    it->second.done = true;
    it->second.ok = okRun;
    it->second.err = e;
    it->second.result = std::move(o);
}

// 起一个压缩测试任务（后台线程跑），返回 job_id。
long long startLabJob(const agent::infra::LLMConfig& llm, std::string context, std::string demand) {
    JobStore& st = jobStore();
    long long id = 0;
    {
        std::lock_guard<std::mutex> g(st.mu);
        id = ++st.seq;
        st.jobs[id] = LabJob();
        while (st.jobs.size() > kMaxJobs) st.jobs.erase(st.jobs.begin());
    }
    std::thread([llm, context, demand, id] {
        // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
        memoc::util::thread_guard::Context gctx;
        gctx.module = "compress_lab";
        gctx.detail = "job=" + std::to_string(id);
        memoc::util::thread_guard::run(gctx, [llm, context, demand, id] {
            runLabJob(llm, context, demand, id);
        }, [](const std::string& module, const std::string& what) {
            WriteErrorLog("[%s] 压缩实验线程异常已兜住（进程未崩）: %s",
                          module.c_str(), what.c_str());
        });
    }).detach();
    return id;
}

}  // namespace

// read_compress_config —— 设置页「上下文」页读 compress.yaml（可编辑的两段 + 只读参数）。
std::string cmdReadCompressConfig(int reqId) {
    compress_config::ConfigView v;
    std::string e;
    if (!compress_config::readConfig(&v, &e)) return errRes(e, reqId);
    Value o = obj();
    o.obj["path"] = str(v.path);
    o.obj["system"] = str(v.system);
    o.obj["prompt"] = str(v.prompt);
    o.obj["enabled"] = boolean(v.enabled);
    o.obj["threshold_ratio"] = num(v.threshold_ratio);
    o.obj["temperature"] = Value::makeNumber(v.temperature);
    o.obj["params"] = paramsVal(v.params);
    o.obj["model"] = str(defaultLlmConfig().model);
    return okRes(std::move(o), reqId);
}

// write_compress_config { system, prompt } —— 改写 yaml 的这两段 + 重载注册表（立即生效）。
std::string cmdWriteCompressConfig(const Value& a, int reqId) {
    const std::string system = getStr(a, "system");
    const std::string prompt = getStr(a, "prompt");
    if (system.empty()) return errRes("write_compress_config: system 不能为空", reqId);
    if (prompt.empty()) return errRes("write_compress_config: prompt 不能为空", reqId);
    std::string e;
    if (!compress_config::writeConfig(system, prompt, &e)) return errRes(e, reqId);
    compress_config::ConfigView v;
    if (!compress_config::readConfig(&v, &e)) return errRes(e, reqId);
    Value o = obj();
    o.obj["path"] = str(v.path);
    o.obj["system"] = str(v.system);
    o.obj["prompt"] = str(v.prompt);
    return okRes(std::move(o), reqId);
}

// restore_compress_config —— 恢复出厂版本（首次写入前的 .bak 快照）+ 重载注册表。
std::string cmdRestoreCompressConfig(int reqId) {
    std::string e;
    if (!compress_config::restoreDefault(&e)) return errRes(e, reqId);
    compress_config::ConfigView v;
    if (!compress_config::readConfig(&v, &e)) return errRes(e, reqId);
    Value o = obj();
    o.obj["path"] = str(v.path);
    o.obj["system"] = str(v.system);
    o.obj["prompt"] = str(v.prompt);
    return okRes(std::move(o), reqId);
}

// run_compress_test { context, demand, mid } —— 起一个压缩测试任务（**立即回** job_id，不等 LLM）。
// mid: 模型行主键（models.mid）；<= 0 / 不传 ⇒ 用全局默认模型。
std::string cmdRunCompressTest(const Value& a, int reqId) {
    const std::string context = getStr(a, "context");
    const std::string demand = getStr(a, "demand");
    const long long mid = getLL(a, "mid", 0);
    if (context.empty()) return errRes("run_compress_test: context 不能为空", reqId);
    agent::infra::LLMConfig llm;
    std::string e;
    if (!llmConfigForMid(mid, &llm, &e)) {
        return errRes("run_compress_test: " + e, reqId);
    }
    if (!llm.valid()) {
        return errRes("没有可用的模型配置（先在「模型管理」里配一个默认模型）", reqId);
    }
    Value o = obj();
    o.obj["started"] = boolean(true);
    o.obj["model"] = str(llm.model);
    o.obj["job_id"] = num(startLabJob(llm, context, demand));
    return okRes(std::move(o), reqId);
}

// run_compress_test_result { job_id } —— 取任务结果；done=false 表示还在跑。
std::string cmdRunCompressTestResult(const Value& a, int reqId) {
    const long long jobId = getLL(a, "job_id", 0);
    if (jobId <= 0) return errRes("run_compress_test_result: 缺 job_id", reqId);
    JobStore& st = jobStore();
    std::lock_guard<std::mutex> g(st.mu);
    auto it = st.jobs.find(jobId);
    if (it == st.jobs.end()) return errRes("run_compress_test_result: 任务不存在或已过期", reqId);
    Value o = obj();
    o.obj["done"] = boolean(it->second.done);
    if (!it->second.done) return okRes(std::move(o), reqId);
    // 硬失败（LLM 调用没成功）⇒ 走错误回包（前端弹红条）。
    if (!it->second.ok) return errRes(it->second.err.empty() ? "压缩测试失败" : it->second.err, reqId);
    for (const auto& kv : it->second.result.obj) o.obj[kv.first] = kv.second;
    // 🔴 软诊断：调用成功但**摘要不可用**（模型只吐思考 / 输出被截断）⇒ err 有值。
    //    结果字段照样回（think / system / user 都在）⇒ 用户能据此判断是模型还是模板的问题。
    o.obj["err"] = str(it->second.err);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
