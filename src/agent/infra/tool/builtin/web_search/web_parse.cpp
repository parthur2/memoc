// builtin/web_search/web_parse.cpp —— 三种引擎解析器（纯函数）
#include "infra/tool/builtin/web_search/web_parse.h"

#include "infra/tool/builtin/web_search/web_text.h"

#include "../../../../../utils/support/json_mini.h"

#include <regex>
#include <string>
#include <vector>

namespace agent::infra::builtin::web {

namespace {

/// 按点路径取值（"web.results" / "package.name"）；取不到返回 nullptr。
/// 参数：root = 根对象；path = 点路径（空 = 根自身）。
const json_mini::Value* valueAtPath(const json_mini::Value& root, const std::string& path) {
    if (path.empty()) return &root;
    const json_mini::Value* cur = &root;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t dot = path.find('.', pos);
        std::string seg = path.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
        const json_mini::Value* next = cur->get(seg);
        if (!next) return nullptr;
        cur = next;
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    return cur;
}

/// 取字段的文本值（字符串直取；数字/布尔转文本；取不到返回空串）。
/// 参数：item = 元素；path = 字段路径（空 = 空串）。
std::string fieldText(const json_mini::Value& item, const std::string& path) {
    if (path.empty()) return std::string();
    const json_mini::Value* v = valueAtPath(item, path);
    if (!v) return std::string();
    if (v->type == json_mini::Value::String) return v->asString();
    if (v->type == json_mini::Value::Number) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", v->num);
        return buf;
    }
    if (v->type == json_mini::Value::Bool) return v->b ? "true" : "false";
    return std::string();
}

/// 取 XML/HTML 标签内的文本（去 CDATA 包裹、反转义、去标签）。
/// 参数：block = 片段；tag = 标签名。
std::string tagText(const std::string& block, const std::string& tag) {
    const std::string open = "<" + tag;
    const std::string close = "</" + tag + ">";
    size_t s = block.find(open);
    if (s == std::string::npos) return std::string();
    size_t se = block.find('>', s);
    if (se == std::string::npos) return std::string();
    size_t e = block.find(close, se);
    if (e == std::string::npos) return std::string();
    std::string inner = block.substr(se + 1, e - se - 1);
    if (inner.rfind("<![CDATA[", 0) == 0) {
        size_t end = inner.find("]]>");
        if (end != std::string::npos) inner = inner.substr(9, end - 9);
    }
    return stripTags(inner);
}

/// 在文本里按正则抽一个值（组 1）；抽不到返回空串。
/// 参数：text = 文本；pattern = 正则（空 = 不抽）；strip = 是否去标签。
std::string extractByRegex(const std::string& text, const std::string& pattern, bool strip) {
    if (pattern.empty()) return std::string();
    std::regex re;
    try {
        re.assign(pattern, std::regex::ECMAScript);
    } catch (const std::exception&) {
        return std::string();
    }
    std::cmatch m;
    if (!std::regex_search(text.c_str(), m, re) || m.size() < 2) return std::string();
    const std::string v = m[1].str();
    return strip ? stripTags(v) : v;
}

}  // namespace

std::vector<WebResult> parseRss(const std::string& body) {
    std::vector<WebResult> out;
    size_t pos = 0;
    while (pos < body.size()) {
        size_t s = body.find("<item", pos);
        if (s == std::string::npos) break;
        size_t se = body.find('>', s);
        if (se == std::string::npos) break;
        size_t e = body.find("</item>", se);
        if (e == std::string::npos) break;
        const std::string block = body.substr(se + 1, e - se - 1);
        WebResult r;
        r.title = tagText(block, "title");
        r.url = tagText(block, "link");
        r.snippet = tagText(block, "description");
        if (!r.title.empty() || !r.url.empty()) out.push_back(r);
        pos = e + 7;
    }
    return out;
}

std::vector<WebResult> parseJson(const WebEngineConfig& cfg, const std::string& body) {
    std::vector<WebResult> out;
    json_mini::Value root;
    try {
        root = json_mini::parse(body);
    } catch (const std::exception&) {
        return out;
    }
    const json_mini::Value* arr = valueAtPath(root, cfg.results_path);
    if (!arr || !arr->isArray()) return out;
    for (size_t i = 0; i < arr->size(); ++i) {
        const json_mini::Value* item = arr->at(i);
        if (!item) continue;
        WebResult r;
        r.title = fieldText(*item, cfg.title_field);
        r.url = fieldText(*item, cfg.url_field);
        r.snippet = fieldText(*item, cfg.snippet_field);
        for (const auto& kv : cfg.extra_fields) {
            const std::string v = fieldText(*item, kv.second);
            if (!v.empty()) r.extras.emplace_back(kv.first, v);
        }
        if (r.title.empty() && r.url.empty()) continue;
        out.push_back(r);
    }
    return out;
}

std::vector<WebResult> parseHtml(const WebEngineConfig& cfg, const std::string& body) {
    std::vector<WebResult> out;
    if (cfg.item_pattern.empty()) return out;
    std::regex re;
    try {
        re.assign(cfg.item_pattern, std::regex::ECMAScript);
    } catch (const std::exception&) {
        return out;
    }
    auto begin = std::sregex_iterator(body.begin(), body.end(), re);
    auto end = std::sregex_iterator();
    for (auto it = begin; it != end; ++it) {
        const std::string block = (*it).str();
        WebResult r;
        r.title = extractByRegex(block, cfg.title_regex, true);
        r.url = extractByRegex(block, cfg.url_regex, false);
        r.snippet = extractByRegex(block, cfg.snippet_regex, true);
        if (!r.title.empty() || !r.url.empty()) out.push_back(r);
    }
    return out;
}

std::vector<WebResult> parseByType(const WebEngineConfig& cfg, const std::string& body) {
    if (cfg.type == "rss") return parseRss(body);
    if (cfg.type == "html") return parseHtml(cfg, body);
    return parseJson(cfg, body);
}

}  // namespace agent::infra::builtin::web
