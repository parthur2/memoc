// product/bridge/web_config_loader.cpp —— 读 agent.tool.web.* → WebConfig
#include "storage/product/bridge/web_config_loader.h"

#include "storage/model/entity/config.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/config/config_store.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace agent::storage::product::bridge {

namespace {

constexpr const char* kWebKeypath = "agent.tool.web";
constexpr const char* kEnginePrefix = "agent.tool.web.engine.";

/// 拆 "k=v" 形式的列表（引号内可含逗号；值里的 '=' 取第一个）。
/// 参数：text = 列表文本；out = 出参。
void splitPairs(const std::string& text, std::vector<std::pair<std::string, std::string>>* out) {
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t sep = text.find('=', pos);
        if (sep == std::string::npos) break;
        std::string key = text.substr(pos, sep - pos);
        size_t valStart = sep + 1;
        size_t next = text.find('=', valStart);
        std::string val = text.substr(valStart, next == std::string::npos ? std::string::npos : next - valStart);
        if (!key.empty()) out->emplace_back(key, val);
        if (next == std::string::npos) break;
        pos = next + 1;
    }
}

/// 拆多行文本（每行一条 "名=值" 或 "Name: value"）。
/// 参数：text = 列表文本；out = 出参。
void splitHeaders(const std::string& text, std::vector<std::pair<std::string, std::string>>* out) {
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t sep = line.find_first_of("=:");
        if (sep != std::string::npos && sep > 0) {
            std::string name = line.substr(0, sep);
            std::string val = line.substr(sep + 1);
            size_t v = val.find_first_not_of(" \t");
            val = (v == std::string::npos) ? std::string() : val.substr(v);
            while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.pop_back();
            out->emplace_back(name, val);
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
}

/// 把某引擎的一行配置灌进引擎结构。
/// 参数：e = 引擎结构；key = 键名；val = 值。
void applyEngineField(agent::infra::WebEngineConfig* e, const std::string& key, const std::string& val) {
    if (key == "type") e->type = val;
    else if (key == "label") e->label = val;
    else if (key == "endpoint") e->endpoint = val;
    else if (key == "method") e->method = val;
    else if (key == "body") e->body = val;
    else if (key == "url_prefix") e->url_prefix = val;
    else if (key == "query_param") e->query_param = val;
    else if (key == "headers") splitHeaders(val, &e->headers);
    else if (key == "api_key") e->api_key = val;
    else if (key == "auth_header") e->auth_header = val;
    else if (key == "auth_prefix") e->auth_prefix = val;
    else if (key == "results_path") e->results_path = val;
    else if (key == "title_field") e->title_field = val;
    else if (key == "url_field") e->url_field = val;
    else if (key == "snippet_field") e->snippet_field = val;
    else if (key == "extra_fields") splitPairs(val, &e->extra_fields);
    else if (key == "item_pattern") e->item_pattern = val;
    else if (key == "title_regex") e->title_regex = val;
    else if (key == "url_regex") e->url_regex = val;
    else if (key == "snippet_regex") e->snippet_regex = val;
    else if (key == "count_param") e->count_param = val;
    else if (key == "offset_param") e->offset_param = val;
    else if (key == "offset_base") e->offset_base = std::atoi(val.c_str());
    else if (key == "freshness_param") e->freshness_param = val;
    else if (key == "freshness_map") e->freshness_map = val;
    else if (key == "extra_params") e->extra_params = val;
    else if (key == "charset") e->charset = val;
    else if (key == "enabled") e->enabled = (val != "0" && val != "false");
}

/// 按 id 找到引擎行（不存在则新建）。
/// 参数：map = 引擎 id → 引擎结构；id = 引擎 id。
agent::infra::WebEngineConfig* engineOf(std::map<std::string, agent::infra::WebEngineConfig>* map,
                                         const std::string& id) {
    auto it = map->find(id);
    if (it != map->end()) return &it->second;
    agent::infra::WebEngineConfig e;
    e.id = id;
    e.label = id;
    e.title_field = "title";
    e.url_field = "url";
    e.snippet_field = "description";
    (*map)[id] = e;
    return &map->at(id);
}

/// 读全局项（agent.tool.web.*）到配置结构。
/// 参数：cs = 配置存储；cfg = 出参。
void readGlobals(agent::storage::product::ConfigStore& cs, agent::infra::WebConfig* cfg) {
    using agent::storage::model::entity::CfgTable;
    cfg->enabled = cs.getBool(CfgTable::Agent, kWebKeypath, "enabled", false, nullptr, "web.enabled");
    cfg->timeout_sec = cs.getInt(CfgTable::Agent, kWebKeypath, "timeout_sec", 15, nullptr, "web.timeout_sec");
    cfg->max_response_bytes = (long long)cs.getInt(CfgTable::Agent, kWebKeypath, "max_response_kb",
                                                    512, nullptr, "web.max_response_kb") * 1024;
    cfg->max_results = cs.getInt(CfgTable::Agent, kWebKeypath, "max_results", 5, nullptr, "web.max_results");
    cfg->max_snippet_chars = cs.getInt(CfgTable::Agent, kWebKeypath, "max_snippet_chars", 300,
                                       nullptr, "web.max_snippet_chars");
    cfg->verify_ssl = cs.getBool(CfgTable::Agent, kWebKeypath, "verify_ssl", false, nullptr, "web.verify_ssl");
    cfg->fetch_allow_private = cs.getBool(CfgTable::Agent, kWebKeypath, "fetch_allow_private", false,
                                           nullptr, "web.fetch_allow_private");
    cfg->fetch_max_bytes = (long long)cs.getInt(CfgTable::Agent, kWebKeypath, "fetch_max_kb",
                                                 512, nullptr, "web.fetch_max_kb") * 1024;
    cfg->fetch_max_chars = cs.getInt(CfgTable::Agent, kWebKeypath, "fetch_max_chars", 20000,
                                      nullptr, "web.fetch_max_chars");
    cfg->engine_min_interval_ms = cs.getInt(CfgTable::Agent, kWebKeypath, "engine_min_interval_ms",
                                             1000, nullptr, "web.engine_min_interval_ms");
    cfg->default_engine = cs.getStr(CfgTable::Agent, kWebKeypath, "default_engine", "",
                                     nullptr, "web.default_engine");
    splitPairs(cs.getStr(CfgTable::Agent, kWebKeypath, "auto_routes", "", nullptr, "web.auto_routes"),
               &cfg->auto_routes);
}

/// 读 fetch 域名白名单（逗号分隔）。
/// 参数：cs = 配置存储；out = 出参。
void readAllowHosts(agent::storage::product::ConfigStore& cs, std::vector<std::string>* out) {
    const std::string list = cs.getStr(agent::storage::model::entity::CfgTable::Agent, kWebKeypath,
                                       "fetch_allow_hosts", "", nullptr, "web.fetch_allow_hosts");
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t comma = list.find(',', pos);
        std::string h = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        if (!h.empty()) out->push_back(h);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}

/// 读引擎清单（agent.tool.web.engine.<id>.*）到配置结构。
/// 参数：cs = 配置存储；cfg = 出参。
void readEngines(agent::storage::product::ConfigStore& cs, agent::infra::WebConfig* cfg) {
    std::map<std::string, agent::infra::WebEngineConfig> engines;
    const auto rows = cs.listPrefix(agent::storage::model::entity::CfgTable::Agent, kEnginePrefix);
    for (const auto& row : rows) {
        if (row.keypath.size() <= std::string(kEnginePrefix).size()) continue;
        const std::string id = row.keypath.substr(std::string(kEnginePrefix).size());
        applyEngineField(engineOf(&engines, id), row.keyname, row.val);
    }
    for (auto& kv : engines) cfg->engines.push_back(kv.second);
}

}  // namespace

bool loadWebSearchConfig(agent::infra::WebConfig* out, std::string* err) {
    if (!out) { if (err) *err = "out null"; return false; }
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return false; }
    auto& cs = st.configs();
    agent::infra::WebConfig cfg;
    readGlobals(cs, &cfg);
    readAllowHosts(cs, &cfg.fetch_allow_hosts);
    readEngines(cs, &cfg);
    *out = cfg;
    return true;
}

}  // namespace agent::storage::product::bridge
