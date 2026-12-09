// runtime_events_test.cpp —— 归位后端的一批：安装事件流 / 体积文案 / 版本行的安装字段。
#include "../../../src/midware/runtime/runtime_events.h"
#include "../../../src/midware/runtime/runtime_manager.h"
#include "../../../src/midware/runtime/runtime_types.h"
#include "runtime_test_shared.h"

#include <cstdio>
#include <string>

namespace {

using memoc_test::g_fail;
using memoc_test::g_pass;
using midware::runtime::InstallEvents;
using midware::runtime::RuntimeManager;
using midware::runtime::Scope;

/// 断言一条；失败会把名字打出来（与其它 runtime 场景同一套计数）。
void check(bool ok, const std::string& name) {
    if (ok) {
        g_pass += 1;
        std::printf("[PASS] %s\n", name.c_str());
    } else {
        g_fail += 1;
        std::printf("[FAIL] %s\n", name.c_str());
    }
}

/// 断言两个字符串相等（不一致时把两边都打出来）。
void checkStr(const std::string& got, const std::string& want, const std::string& name) {
    check(got == want, name + "（期望 " + want + "，实际 " + got + "）");
}

/// 场景 D：安装事件流（后端判定安装完成 / 失败，界面按 id 游标拉增量）。
void scenarioInstallEvents() {
    InstallEvents& evs = InstallEvents::instance();
    const long long before = evs.push("node", "1.0.0", "installed", "Node 1.0.0 安装完成");
    const long long after = evs.push("node", "2.0.0", "failed", "解压失败");
    check(after > before, "事件 id 递增");
    const auto all = evs.since(0);
    check(all.size() >= 2, "since(0) 能取到全部事件");
    bool foundOk = false;
    bool foundFail = false;
    for (const auto& e : all) {
        if (e.lang != "node") continue;
        if (e.version == "1.0.0" && e.type == "installed" && e.message == "Node 1.0.0 安装完成") foundOk = true;
        if (e.version == "2.0.0" && e.type == "failed" && e.message == "解压失败") foundFail = true;
    }
    check(foundOk, "安装完成事件带类型与文案");
    check(foundFail, "安装失败事件带类型与文案");
    const auto tail = evs.since(before);
    check(tail.size() == 1 && tail[0].id == after, "since(游标) 只回更新的事件");
    const auto none = evs.since(after);
    check(none.empty(), "游标追平后没有新事件");
}

/// 场景 E：体积文案（后端格式化，界面直接显示）。
void scenarioFormatBytes() {
    checkStr(midware::runtime::formatBytes(0), "", "0 字节返回空串");
    checkStr(midware::runtime::formatBytes(512), "512 B", "字节不带小数");
    checkStr(midware::runtime::formatBytes(1024), "1.0 KB", "1024 字节 = 1.0 KB");
    checkStr(midware::runtime::formatBytes(1572864), "1.5 MB", "1.5 MB");
    checkStr(midware::runtime::formatBytes(1024LL * 1024 * 1024), "1.0 GB", "1.0 GB");
}

/// 场景 F：版本行的安装字段（进度百分比 + 安装态由后端给）。
void scenarioVersionInstallFields(RuntimeManager& mgr) {
    std::string err;
    const midware::runtime::Snapshot snap = mgr.list(Scope::Global, std::string(), &err);
    check(err.empty(), "取快照没有报错");
    bool sawRow = false;
    for (const auto& lang : snap.languages) {
        for (const auto& v : lang.versions) {
            sawRow = true;
            check(v.installPercent >= 0 && v.installPercent <= 100, "安装百分比在 0-100 之间");
            check(!v.tag.empty(), "版本行带下载任务 tag（后端据此聚合进度）");
        }
    }
    check(sawRow, "快照里有版本行");
}

}  // namespace

void runEventScenarios(RuntimeManager& mgr) {
    scenarioInstallEvents();
    scenarioFormatBytes();
    scenarioVersionInstallFields(mgr);
}
