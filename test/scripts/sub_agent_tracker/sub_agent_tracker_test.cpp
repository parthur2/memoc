// sub_agent_tracker_test —— 「会话级文件改动收集器表」的回收验证（进程内可观测）。
// 起因：收集器表是进程级 map，takeChangelist 只清内容不删键 ⇒ 每跑一次子 Agent 就永久多一个空条目。
// 本测试锁：取走即释放 / 显式释放 / 重复释放幂等 / 取走后再用会重新建档（不残留旧内容）。
#include "product/subagent/sub_agent_tracker.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

int g_pass = 0;
int g_fail = 0;

// 记一条断言结果。
void check(const char* name, bool cond, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
        std::printf("  PASS  %s\n", name);
    } else {
        ++g_fail;
        std::printf("  FAIL  %s%s%s\n", name, detail.empty() ? "" : " - ", detail.c_str());
    }
}

// 建一个待改的文件并返回路径字符串（收集器按路径快照/对比）。
std::string makeFile(const fs::path& p, const char* content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream(p, std::ios::binary | std::ios::trunc) << content;
    return std::string(reinterpret_cast<const char*>(p.u8string().c_str()));
}

}  // namespace

// 取走即释放：takeChangelist 之后表里不该还留着这个 sid 的空条目。
static void testTakeReleasesEntry() {
    using namespace agent::product::subagent;

    const size_t base = trackerCount();
    const std::string sid = "sid-take-1";
    trackerFor(sid);
    check("追踪/建档后表里多一条", trackerCount() == base + 1);

    const std::string xml = takeChangelist(sid);
    // 🔴 空收集器返回的是**空壳** `<changelist>\n</changelist>`（不是空串）⇒
    //    「有没有改动」的判据是里面有没有 <filechange 条目，别拿空串判。
    check("取走/没有改动时 XML 里没有 filechange 条目",
          xml.find("<filechange") == std::string::npos, xml);
    check("取走/取走即释放条目（不留空条目）", trackerCount() == base,
          "count=" + std::to_string(trackerCount()));
}

// 显式释放：eraseTracker 之后表里没有该 sid；重复释放是空操作。
static void testEraseIsIdempotent() {
    using namespace agent::product::subagent;

    const size_t base = trackerCount();
    trackerFor("sid-erase-1");
    trackerFor("sid-erase-2");
    check("释放/建档两条", trackerCount() == base + 2);

    eraseTracker("sid-erase-1");
    check("释放/删掉指定 sid", trackerCount() == base + 1);
    eraseTracker("sid-erase-1");
    check("释放/重复释放是空操作", trackerCount() == base + 1);
    eraseTracker("sid-not-exist");
    check("释放/不存在的 sid 是空操作", trackerCount() == base + 1);

    eraseTracker("sid-erase-2");
    check("释放/全部释放后回落", trackerCount() == base);
}

// 取走后再用：重新建档是空收集器（不残留上一轮内容）。
static void testTakeThenReuseIsClean() {
    using namespace agent::product::subagent;

    const fs::path dir = fs::temp_directory_path() / "memoc_sub_agent_tracker_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const std::string path = makeFile(dir / "a.txt", "one\ntwo\n");
    const std::string sid = "sid-reuse-1";

    trackerFor(sid).snapshotBefore(path, "file_write");
    trackerFor(sid).collectAfter(path, "file_write", true, 5);
    const std::string first = takeChangelist(sid);
    check("取走/第一轮有改动 ⇒ XML 带 filechange 条目",
          first.find("<filechange") != std::string::npos, first.substr(0, 40));

    const std::string second = takeChangelist(sid);
    check("取走/取走后条目已释放 ⇒ 再取没有条目",
          second.find("<filechange") == std::string::npos, second);

    trackerFor(sid).snapshotBefore(path, "file_write");
    trackerFor(sid).collectAfter(path, "file_write", true, 5);
    const std::string third = takeChangelist(sid);
    check("取走/重新建档可用（内容是本轮的）",
          third.find("<filechange") != std::string::npos &&
          third.find("a.txt") != std::string::npos,
          third.substr(0, 40));
    check("取走/收尾后表里没留条目", trackerCount() == 0,
          "count=" + std::to_string(trackerCount()));
    fs::remove_all(dir, ec);
}

int main() {
    testTakeReleasesEntry();
    testEraseIsIdempotent();
    testTakeThenReuseIsClean();

    std::printf("----\nPASS %d  FAIL %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
