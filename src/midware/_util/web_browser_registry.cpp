// web_browser_registry.cpp —— 内置浏览器 browser id 的登记集合（线程安全）。
#include "web_browser_registry.h"

#include <mutex>
#include <set>

namespace midware {
namespace {

// 进程级集合：内置浏览器的 browser id。读写各一把锁（CEF 回调与 bridge 命令分属不同线程）。
std::mutex& registryMutex() {
    static std::mutex m;
    return m;
}

std::set<int>& registrySet() {
    static std::set<int> s;
    return s;
}

} // namespace

void RegisterWebBrowserId(int id) {
    if (id <= 0) return;
    std::lock_guard<std::mutex> lk(registryMutex());
    registrySet().insert(id);
}

void UnregisterWebBrowserId(int id) {
    std::lock_guard<std::mutex> lk(registryMutex());
    registrySet().erase(id);
}

bool IsWebBrowserId(int id) {
    if (id <= 0) return false;
    std::lock_guard<std::mutex> lk(registryMutex());
    return registrySet().count(id) > 0;
}

} // namespace midware
