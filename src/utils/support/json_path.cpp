// json_path.cpp —— 按路径从 JSON 里取值的实现
#include "support/json_path.h"

#include <cstdlib>
#include <memory>
#include <vector>

namespace memoc::util {

namespace {

// 拆路径：'a[0].b' ⇒ {"a", "[0]", "b"}。
std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        const char c = path[i];
        if (c == '.') {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
            continue;
        }
        if (c == '[') {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
            const size_t end = path.find(']', i);
            if (end == std::string::npos) return parts;
            parts.push_back(path.substr(i, end - i + 1));
            i = end;
            continue;
        }
        cur.push_back(c);
    }
    if (!cur.empty()) parts.push_back(cur);
    return parts;
}

// 取 "a[0]" 这种段的字段名与下标（无下标 ⇒ idx = -1）。
void parseSegment(const std::string& seg, std::string* key, int* idx) {
    *key = seg;
    *idx = -1;
    const size_t br = seg.find('[');
    if (br == std::string::npos) return;
    *key = seg.substr(0, br);
    const size_t end = seg.find(']', br);
    if (end == std::string::npos) return;
    *idx = std::atoi(seg.substr(br + 1, end - br - 1).c_str());
}

}  // namespace

// 文本 → JSON：解析不出来返回 false（不抛异常）。
bool tryParseJson(const std::string& s, json_mini::Value* out) {
    if (s.empty()) return false;
    try {
        *out = json_mini::parse(s);
    } catch (...) {
        return false;
    }
    return true;
}

std::string jsonPathString(const json_mini::Value& root, const std::string& path) {
    if (path.empty()) return std::string();
    const std::vector<std::string> parts = splitPath(path);
    // 解出来的中间层要活到函数结束 ⇒ 存进 layers（unique_ptr 的指向稳定）。
    std::vector<std::unique_ptr<json_mini::Value>> layers;
    const json_mini::Value* cur = &root;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (!cur) return std::string();
        // 兼容「数组/对象以 JSON 文本存储」：路径还要往下走时，字符串是合法 JSON 就先解一层。
        // 例：agent_spawn 的 tasks 落库形态是 JSON 文本 ⇒ "tasks[0].title" 才能取到。
        if (cur->type == json_mini::Value::String && i + 1 < parts.size()) {
            auto layer = std::unique_ptr<json_mini::Value>(new json_mini::Value());
            if (!tryParseJson(cur->str, layer.get())) return std::string();
            cur = layer.get();
            layers.push_back(std::move(layer));
        }
        std::string key;
        int idx = -1;
        parseSegment(parts[i], &key, &idx);
        if (idx >= 0) {
            if (!cur->isArray() || (size_t)idx >= cur->arr.size()) return std::string();
            cur = &cur->arr[(size_t)idx];
            continue;
        }
        const json_mini::Value* next = cur->get(key);
        if (!next) return std::string();
        cur = next;
    }
    if (!cur) return std::string();
    if (cur->type == json_mini::Value::String) return cur->str;
    return json_mini::dump(*cur);
}

std::string jsonPathStringFromText(const std::string& text, const std::string& path) {
    if (text.empty() || path.empty()) return std::string();
    json_mini::Value root;
    if (!tryParseJson(text, &root)) return std::string();
    return jsonPathString(root, path);
}

}  // namespace memoc::util
