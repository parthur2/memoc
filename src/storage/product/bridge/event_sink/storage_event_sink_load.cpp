// storage_event_sink_load.cpp —— 路由表（event_to_store.yaml）的定位、读取与解析。
// 与派发逻辑分开：yaml 解析只决定「事件 → 存储方法」的映射，不碰任何写入。
#include "storage/product/bridge/event_sink/storage_event_sink.h"

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "support/yaml_mini.h"

#include "storage/product/register/paths/paths.h"

namespace agent::storage::product::bridge {

// 就绪标记只置一次：找不到 yaml 也算「就绪」（后续事件按 warn-and-skip 处理）。
bool StorageEventSink::init(std::string* err) {
    if (initialized_) return true;
    for (const auto& p : candidatePaths()) {
        std::string e;
        if (loadFromFile(p, &e)) {
            initialized_ = true;
            return true;
        }
    }
    initialized_ = true;
    if (err) *err = "no event_to_store.yaml found; sink will warn-and-skip events";
    return false;
}

bool StorageEventSink::loadFromFile(const std::string& abs_path, std::string* err) {
    std::ifstream f(abs_path);
    if (!f) { if (err) *err = "open failed: " + abs_path; return false; }
    std::stringstream ss; ss << f.rdbuf();
    return parseYaml(ss.str(), err);
}

// yaml 根必须是 map；version 只认 1；每条映射必须有 store / method / args。
bool StorageEventSink::parseYaml(const std::string& text, std::string* err) {
    if (text.empty()) { if (err) *err = "empty yaml"; return false; }
    auto v = agent::yaml_parse(text);
    if (!v.isMap()) { if (err) *err = "yaml root not a map"; return false; }
    auto ver = v.get("version");
    if (ver && ver->isNumber() && (int)ver->num != 1) {
        if (err) *err = "yaml version unsupported";
        return false;
    }
    std::vector<RouteMapping> out;
    for (const auto& kv : v.map) {
        if (kv.first == "version") continue;
        const auto& item = kv.second;
        if (!item.isMap()) continue;
        auto st = item.get("store");
        auto mt = item.get("method");
        auto ag = item.get("args");
        if (!st || !mt || !ag || !ag->isArray()) continue;
        RouteMapping r;
        r.event = kv.first;
        r.store = st->strOr("");
        r.method = mt->strOr("");
        for (const auto& a : ag->arr) r.args.push_back(a.strOr(""));
        if (r.event.empty() || r.store.empty() || r.method.empty()) continue;
        out.push_back(std::move(r));
    }
    if (out.empty()) { if (err) *err = "yaml parsed but no valid mappings"; return false; }
    mappings_ = std::move(out);
    return true;
}

// 查找顺序：exe 目录的 bridge → 存储根的 bridge → exe 目录的 agent（历史位置）。
std::vector<std::string> StorageEventSink::candidatePaths() const {
    std::vector<std::string> out;
    std::string exe = agent::storage::product::paths::exeDir();
    std::string root = agent::storage::product::paths::storageRoot();
    auto join = [](const std::string& a, const std::string& b) {
        if (a.empty()) return b;
        char sep = (a.back() == '/' || a.back() == '\\') ? '\0' : '/';
        return sep ? (a + sep + b) : (a + b);
    };
    out.push_back(join(exe, ".memoc/bridge/event_to_store.yaml"));
    out.push_back(join(root, ".memoc/bridge/event_to_store.yaml"));
    out.push_back(join(exe, ".memoc/agent/event_to_store.yaml"));
    return out;
}

}  // namespace agent::storage::product::bridge
