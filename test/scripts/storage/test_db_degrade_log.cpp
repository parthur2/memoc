// test_db_degrade_log.cpp —— 写库失败的**降级落盘**闸门。
// 锁住：写库失败不判 Agent 失败；失败行落 db 降级日志；降级文件带回灌载荷且异常都有日志。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "storage/product/bridge/event_sink/db_degrade_log.h"
#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
#include "storage/product/register/paths/paths.h"

namespace fs = std::filesystem;

using agent::storage::product::bridge::StorageEvent;
using agent::storage::product::bridge::StorageEventKind;
using agent::storage::product::bridge::StorageEventSink;
using agent::storage::product::bridge::appendDegradedRow;
using agent::storage::product::bridge::degradeStoreWrite;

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

static std::string readAll(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// 降级文件路径（口径：<logsRoot>/db/<dbname>.<pid>.<table>.log）。
static std::string degradeFile(long long pid, const std::string& table) {
    return agent::storage::product::paths::logsRoot() + "/db/project." + std::to_string(pid) +
           "." + table + ".log";
}

// T1：直接调降级接口 ⇒ 文件被创建，文件名口径正确。
static void testT1(long long pid) {
    Checker c{"T1 降级落盘：文件按 <dbname>.<pid>.<table>.log 命名", true, {}};
    const std::string file = degradeFile(pid, "roundlist");
    std::error_code ec;
    fs::remove(file, ec);
    StorageEvent ev;
    ev.kind = StorageEventKind::ContentDelta;
    ev.ctx.project_id = pid;
    ev.ctx.conversation_id = 777;
    ev.ctx.message_id = 55;
    ev.ctx.round_id = 3;
    ev.text = "降级测试正文";
    appendDegradedRow("project", pid, "roundlist", "write failed", "kind=6 pid=4242 text=降级测试正文");
    const std::string body = readAll(file);
    c.req(fs::exists(file), "降级文件存在", file);
    c.req(body.find("write failed") != std::string::npos, "含失败原因", body);
    c.req(body.find("降级测试正文") != std::string::npos, "含载荷", body);
    c.report();
}

// T2：路由名 ⇒ 表名映射（写侧口径：round→roundlist / message→messagelist …）。
static void testT2(long long pid) {
    Checker c{"T2 降级：store 名映射到真实表名", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::LogReported;
    ev.ctx.project_id = pid;
    ev.log_msg = "映射测试";
    degradeStoreWrite(ev, "round/appendThink", "boom");
    const std::string body = readAll(degradeFile(pid, "roundlist"));
    c.req(body.find("boom") != std::string::npos, "roundlist 文件里有内容", body);
    c.req(fs::exists(degradeFile(pid, "messagelist")) == false, "不产生多余表文件", "");
    c.report();
}

// T3：写库失败**不判对话失败**（consume 恒返回 true）。
static void testT3(long long pid) {
    Checker c{"T3 写库失败不判 Agent 对话失败（consume 恒 true）", true, {}};
    auto& sink = StorageEventSink::instance();
    std::string err;
    StorageEvent ev;
    ev.kind = StorageEventKind::ContentDelta;
    ev.ctx.project_id = pid;
    ev.ctx.conversation_id = 888;
    ev.text = "失败也不判对话失败";
    const bool ok = sink.consume(ev, &err);
    c.req(ok, "consume=true（对话不被判失败）", ok ? "true" : "false");
    const std::string body = readAll(degradeFile(pid, "roundlist"));
    c.req(!body.empty(), "降级文件里有内容", body);
    // 🔴 cid 是 long long ⇒ 载荷里必须是**十进制数字**，不能是内存垃圾。
    c.req(body.find("cid=888") != std::string::npos, "cid 正确序列化", body);
    c.report();
}

int main() {
    const long long pid = 4242;
    testT1(pid);
    testT2(pid);
    testT3(pid);
    std::printf("\n== db_degrade_log: %d failure(s) / %d case(s) ==\n", g_fail, g_total);
    return g_fail == 0 ? 0 : 1;
}
