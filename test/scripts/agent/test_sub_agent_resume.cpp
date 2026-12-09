// test_sub_agent_resume.cpp —— 子 Agent「重开（resume）」的准入判定、重开链深度与血缘。
// 覆盖:judgeResume 的五条准入 + 派生方式口径 + 落库层的 launch_kind / resumed_from。
#include "product/subagent/sub_agent_resume.h"
#include "product/subagent/sub_agent_types.h"

#include "infra/entity/context.h"
#include "storage/model/entity/session.h"
#include "storage/product/bridge/facade/storage.h"

#include <filesystem>
#include <iostream>
#include <string>

using namespace agent::product::subagent;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "PASS " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "FAIL " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

// 测试用的存储根(基于源文件路径自定位 ⇒ 不写死绝对路径)。
std::string runRoot() {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::path(__FILE__).parent_path();
    return (dir / "_run" / "resume").string();
}

// 造一个子 Agent 行(纯逻辑用)。
agent::storage::model::entity::SubAgentRow makeRow(int runstatus, long long msg_id) {
    agent::storage::model::entity::SubAgentRow row;
    row.subid = 7;
    row.conv_id = 3;
    row.msg_id = msg_id;
    row.runstatus = runstatus;
    return row;
}

// ---- 1. judgeResume 的准入判定 ----
void test_admission() {
    std::cout << "-- judgeResume 准入 --\n";
    const int depth_max = 1;
    const long long cur_msg = 100;
    auto row = makeRow(kSubAgentFailed, cur_msg);
    auto a = judgeResume(row, kLaunchParallel, 0, false, cur_msg, depth_max);
    check(a.allowed, "失败 + 并行 + 当前消息 + 未重开 ⇒ 放行", a.reason);
    row = makeRow(kSubAgentInterrupted, cur_msg);
    a = judgeResume(row, kLaunchParallel, 0, false, cur_msg, depth_max);
    check(a.allowed, "中断 + 并行 + 当前消息 + 未重开 ⇒ 放行", a.reason);
    row = makeRow(kSubAgentDone, cur_msg);
    row.result = "失败前写下的部分产出";
    a = judgeResume(row, kLaunchParallel, 0, false, cur_msg, depth_max);
    check(!a.allowed, "已完成 ⇒ 拒（判完成看 runstatus，不看 result 是否非空）", a.reason);
    row = makeRow(kSubAgentRunning, cur_msg);
    a = judgeResume(row, kLaunchParallel, 0, false, cur_msg, depth_max);
    check(!a.allowed, "还在跑 ⇒ 拒（该用 agent_wait）", a.reason);
    row = makeRow(kSubAgentCreated, cur_msg);
    a = judgeResume(row, kLaunchParallel, 0, false, cur_msg, depth_max);
    check(!a.allowed, "还没起来 ⇒ 拒", a.reason);
    row = makeRow(kSubAgentFailed, cur_msg);
    a = judgeResume(row, kLaunchSerial, 0, false, cur_msg, depth_max);
    check(!a.allowed, "串行派生的 ⇒ 拒（只有 agent_spawn 派生的才重开）", a.reason);
    a = judgeResume(row, kLaunchUnknown, 0, false, cur_msg, depth_max);
    check(!a.allowed, "派生方式认不出 ⇒ 拒", a.reason);
    row = makeRow(kSubAgentFailed, 99);
    a = judgeResume(row, kLaunchParallel, 0, false, cur_msg, depth_max);
    check(!a.allowed, "不在当前这条消息 ⇒ 拒", a.reason);
    row = makeRow(kSubAgentFailed, cur_msg);
    a = judgeResume(row, kLaunchParallel, 0, true, cur_msg, depth_max);
    check(!a.allowed, "已被重开过 ⇒ 拒（不能无限重开）", a.reason);
    a = judgeResume(row, kLaunchParallel, 1, false, cur_msg, depth_max);
    check(!a.allowed, "重开链深度到上限 ⇒ 拒", a.reason);
    a = judgeResume(row, kLaunchParallel, 1, false, cur_msg, 2);
    check(a.allowed, "深度上限调大 ⇒ 放行", a.reason);
}

// ---- 2. 派生方式口径 ----
void test_launch_kind() {
    std::cout << "-- 派生方式口径 --\n";
    check(std::string(launchKindText(kLaunchParallel)) == "parallel", "并行 ⇒ parallel");
    check(std::string(launchKindText(kLaunchSerial)) == "serial", "串行 ⇒ serial");
    check(std::string(launchKindText(kLaunchUnknown)) == "unknown", "未知 ⇒ unknown");
    check(effectiveLaunchKind(kLaunchParallel, kLaunchSerial) == kLaunchParallel, "列值优先于反推值");
    check(effectiveLaunchKind(kLaunchUnknown, kLaunchParallel) == kLaunchParallel, "列值未知 ⇒ 用反推值");
    check(effectiveLaunchKind(kLaunchUnknown, kLaunchUnknown) == kLaunchUnknown, "两边都未知 ⇒ 未知");
}

// ---- 3. 落库层:派生方式 / 重开血缘 / 深度 ----
void test_storage(long long pid, long long conv_id) {
    std::cout << "-- 落库层 --\n";
    std::string err;
    auto& st = agent::storage::Storage::instance();
    const long long base = st.subagents(pid).create(pid, conv_id, 501, 3, 9, kLaunchParallel, 0,
                                                   "原始并行子Agent", "任务书", &err);
    check(base > 0, "原始并行子 Agent 行建成功", err);
    const long long reopened = st.subagents(pid).create(pid, conv_id, 501, 3, 9, kLaunchParallel, base,
                                                        "重开的子Agent", "任务书", &err);
    check(reopened > 0, "重开出来的子 Agent 行建成功", err);
    agent::storage::model::entity::SubAgentRow row;
    check(st.subagents(pid).get(pid, reopened, &row, &err), "读回重开行", err);
    check(row.launch_kind == kLaunchParallel, "读回的 launch_kind=并行", std::to_string(row.launch_kind));
    check(row.resumed_from == base, "读回的 resumed_from=原始行 subid", std::to_string(row.resumed_from));
    const auto kids = st.subagents(pid).listResumedFrom(pid, conv_id, base, &err);
    check(kids.size() == 1, "listResumedFrom 反查到 1 行", std::to_string(kids.size()));
    check(!kids.empty() && kids[0].subid == reopened, "反查到的就是重开行",
          kids.empty() ? "空" : std::to_string(kids[0].subid));
    check(alreadyResumed(pid, conv_id, base), "alreadyResumed(原始行)=true");
    check(!alreadyResumed(pid, conv_id, reopened), "alreadyResumed(重开行)=false");
    check(resumeDepthOf(pid, row, &err) == 1, "重开行的链深度=1", std::to_string(resumeDepthOf(pid, row, &err)));
    agent::storage::model::entity::SubAgentRow orig;
    check(st.subagents(pid).get(pid, base, &orig, &err), "读回原始行", err);
    check(resumeDepthOf(pid, orig, &err) == 0, "原始行的链深度=0", std::to_string(resumeDepthOf(pid, orig, &err)));
}

}  // namespace

int main() {
    std::cout << "==== sub_agent_resume_test ====\n";
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(runRoot()), ec);
    std::filesystem::create_directories(std::filesystem::path(runRoot()), ec);
    std::string err;
    if (!agent::storage::Storage::instance().open(runRoot(), &err)) {
        std::cout << "FAIL 打开存储库失败: " << err << "\n";
        return 1;
    }
    auto& st = agent::storage::Storage::instance();
    const long long pid = st.projects().ensureProject(1, "/tmp/subagent_resume", "resume", &err);
    if (pid <= 0) {
        std::cout << "FAIL 建项目失败: " << err << "\n";
        return 1;
    }
    agent::storage::model::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "cid-resume-1";
    spec.title = "resume 测试会话";
    const long long conv_id = st.sessions(pid).createSession(spec, &err);
    if (conv_id <= 0) {
        std::cout << "FAIL 建会话失败: " << err << "\n";
        return 1;
    }
    test_admission();
    test_launch_kind();
    test_storage(pid, conv_id);
    std::cout << "================================\n";
    std::cout << "== sub_agent_resume: " << g_pass << "/" << (g_pass + g_fail) << " PASS ==\n";
    return g_fail;
}
