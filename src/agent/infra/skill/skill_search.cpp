// infra/skill/skill_search.cpp —— 官方 skillhub 商店搜索结果解析
#include "infra/skill/skill_search.h"

#include "support/json_mini.h"

#include <exception>
#include <string>
#include <vector>

namespace agent::infra::skill {

namespace {

/// 取对象里的字符串字段（没有或不是字符串 ⇒ 空串）。
std::string fieldOf(const json_mini::Value& obj, const char* key) {
    const json_mini::Value* f = obj.get(key);
    return f ? f->asString() : std::string();
}

/// 从 @命名空间/名字 里取出命名空间部分。
std::string nsOf(const std::string& canonical) {
    if (canonical.empty() || canonical[0] != '@') return std::string();
    const size_t slash = canonical.find('/');
    return slash == std::string::npos ? canonical.substr(1) : canonical.substr(1, slash - 1);
}

/// 取命名空间 handle（namespace.handle；缺失则从 canonicalName 里拆）。
std::string nsFieldOf(const json_mini::Value& item) {
    const json_mini::Value* nsv = item.get("namespace");
    if (!nsv) return std::string();
    const json_mini::Value* h = nsv->get("handle");
    if (h) {
        const std::string handle = h->asString();
        if (!handle.empty()) return handle;
    }
    const json_mini::Value* c = nsv->get("canonicalName");
    return c ? nsOf(c->asString()) : std::string();
}

}  // namespace

bool parseStoreHits(const std::string& json, std::vector<StoreHit>* hits) {
    if (!hits) return false;
    hits->clear();
    // CLI 偶尔在 JSON 之前先打一行自升级提示 ⇒ 从第一个 '{' 起解析。
    const size_t start = json.find('{');
    if (start == std::string::npos) return false;
    json_mini::Value root;
    try {
        root = json_mini::parse(json.substr(start));
    } catch (const std::exception&) {
        return false;
    }
    const json_mini::Value* results = root.get("results");
    if (!results || !results->isArray()) return false;
    for (size_t i = 0; i < results->arr.size(); ++i) {
        const json_mini::Value& item = results->arr[i];
        StoreHit hit;
        hit.slug = fieldOf(item, "slug");
        if (hit.slug.empty()) continue;
        hit.name = fieldOf(item, "name");
        hit.description = fieldOf(item, "description");
        hit.version = fieldOf(item, "version");
        hit.source = fieldOf(item, "source");
        hit.ns = nsFieldOf(item);
        hits->push_back(hit);
    }
    return true;
}

}  // namespace agent::infra::skill
