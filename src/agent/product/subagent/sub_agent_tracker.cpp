// product/subagent/sub_agent_tracker.cpp —— 子 Agent 的文件改动收集实现
// 收集器按会话 sid 分桶:子 Agent 用自己的 sid ⇒ 与主会话的改动清单互不干扰。
#include "product/subagent/sub_agent_tracker.h"

#include <algorithm>

namespace agent::product::subagent {

namespace {

// 收集器表(会话 sid → 收集器);进程级,加锁访问。
std::mutex& trackerMutex() {
    static std::mutex m;
    return m;
}

std::map<std::string, memoc::util::FileChangeTracker>& trackerMap() {
    static std::map<std::string, memoc::util::FileChangeTracker> m;
    return m;
}

}  // namespace

memoc::util::FileChangeTracker& trackerFor(const std::string& sid) {
    std::lock_guard<std::mutex> g(trackerMutex());
    return trackerMap()[sid];
}

std::string takeChangelist(const std::string& sid) {
    std::lock_guard<std::mutex> g(trackerMutex());
    auto it = trackerMap().find(sid);
    if (it == trackerMap().end()) return std::string();
    std::string xml = it->second.toXml();
    trackerMap().erase(it);
    return xml;
}

// 释放该会话的收集器条目：会话收尾/子 Agent 结束时调。
// 🔴 只清内容不删键 ⇒ 每跑一次子 Agent 就永久多一个空条目（键数只增不减）。
void eraseTracker(const std::string& sid) {
    std::lock_guard<std::mutex> g(trackerMutex());
    trackerMap().erase(sid);
}

// 收集器表条目数（诊断口）：会话收尾后应回落。
size_t trackerCount() {
    std::lock_guard<std::mutex> g(trackerMutex());
    return trackerMap().size();
}

std::vector<std::string> changedFilePaths(const std::string& xml) {
    std::vector<std::string> out;
    const std::string open = "<filechange";
    const std::string close = "</filechange>";
    size_t pos = 0;
    while (true) {
        const size_t b = xml.find(open, pos);
        if (b == std::string::npos) break;
        const size_t tag_end = xml.find('>', b);
        if (tag_end == std::string::npos) break;
        const size_t e = xml.find(close, tag_end);
        if (e == std::string::npos) break;
        const std::string path = xml.substr(tag_end + 1, e - tag_end - 1);
        if (!path.empty() &&
            std::find(out.begin(), out.end(), path) == out.end()) {
            out.push_back(path);
        }
        pos = e + close.size();
    }
    return out;
}

}  // namespace agent::product::subagent
