// utils/support/warn_log.cpp —— warn.log 落盘实现：一把互斥锁保护进程级路径 + 会话路由表。
#include "support/warn_log.h"

#include "support/text_util.h"

#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>

namespace memoc::util {

namespace {
std::mutex g_warnMutex;
std::string g_warnPath = "warn.log";
bool g_warnEnabled = true;
std::unordered_map<std::string, std::string> g_sessionWarnPaths;

// 向 path 追加一行 "[时间] msg"，首次创建写 BOM，失败静默。
// 调用方必须已持有 g_warnMutex。
void appendWarnLine(const std::string& path, const std::string& message) {
    std::ofstream f(path, std::ios::app | std::ios::binary);
    if (!f) return;
    namespace fs = std::filesystem;
    if (fs::exists(path) && fs::file_size(path) == 0) {
        const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
        f.write(reinterpret_cast<const char*>(bom), 3);
    }
    f << "[" << nowIso8601() << "] " << message << "\n";
}
}  // namespace

void setWarnEnabled(bool on) {
    std::lock_guard<std::mutex> lk(g_warnMutex);
    g_warnEnabled = on;
}

void setWarnLog(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_warnMutex);
    g_warnPath = path.empty() ? "warn.log" : path;
}

void setSessionWarnLog(const std::string& route_key, const std::string& path) {
    std::lock_guard<std::mutex> lk(g_warnMutex);
    if (route_key.empty() || path.empty()) {
        if (!route_key.empty()) g_sessionWarnPaths.erase(route_key);
        return;
    }
    g_sessionWarnPaths[route_key] = path;
}

std::string warnRouteKey(const std::string& conversation_id, const std::string& warn_log_path) {
    return conversation_id.empty() ? warn_log_path : conversation_id;
}

void logWarn(const std::string& message) {
    std::lock_guard<std::mutex> lk(g_warnMutex);
    if (!g_warnEnabled) return;
    appendWarnLine(g_warnPath, message);
}

void logWarn(const std::string& route_key, const std::string& message) {
    std::lock_guard<std::mutex> lk(g_warnMutex);
    if (!g_warnEnabled) return;
    const auto it = route_key.empty() ? g_sessionWarnPaths.end() : g_sessionWarnPaths.find(route_key);
    appendWarnLine(it == g_sessionWarnPaths.end() ? g_warnPath : it->second, message);
}

}  // namespace memoc::util
