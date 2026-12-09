// runtime_events.cpp —— 安装事件队列：记事件 / 取增量（界面按 id 游标拉）。
#include "runtime_events.h"

namespace midware::runtime {

namespace {

// 队列最多留几条（超了淘汰最老的）—— 防长期开着浮层把内存吃光。
constexpr size_t kMaxEvents = 200;

}  // namespace

InstallEvents& InstallEvents::instance() {
    // 故意 new 不释放：静态析构顺序与后台安装线程不可控，
    // 进程退出时释放这张表可能正好撞上还在写它的线程 ⇒ 泄漏比崩溃安全。
    static InstallEvents* s = new InstallEvents();
    return *s;
}

long long InstallEvents::push(const std::string& lang, const std::string& version,
                              const std::string& type, const std::string& message) {
    std::lock_guard<std::mutex> g(mu_);
    InstallEvent ev;
    ev.id = ++seq_;
    ev.lang = lang;
    ev.version = version;
    ev.type = type;
    ev.message = message;
    events_.push_back(ev);
    while (events_.size() > kMaxEvents) events_.erase(events_.begin());
    return ev.id;
}

std::vector<InstallEvent> InstallEvents::since(long long afterId) {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<InstallEvent> out;
    for (const auto& ev : events_) {
        if (ev.id > afterId) out.push_back(ev);
    }
    return out;
}

}  // namespace midware::runtime
