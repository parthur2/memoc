// builtin/web_search/web_url.cpp —— 请求 URL 组装（纯函数）
// 所有差异（参数名、基准、映射）都在配置里，代码只做替换与拼接。
#include "infra/tool/builtin/web_search/web_url.h"

#include "../../../../../utils/support/json_mini.h"
#include "../../../../../utils/support/url_util.h"

#include <string>

namespace agent::infra::builtin::web {

namespace {

/// 往 URL 追加一个查询参数（自动处理 ? 与 &）。
/// 参数：url = 原 URL；key = 参数名；value = 参数值（已编码）。
std::string appendParam(const std::string& url, const std::string& key, const std::string& value) {
    if (key.empty()) return url;
    std::string sep = url.find('?') == std::string::npos ? "?" : "&";
    return url + sep + memoc::util::urlEncode(key) + "=" + memoc::util::urlEncode(value);
}

/// 替换模板里的 {name} 占位符。
/// 参数：tpl = 模板；name = 占位名；value = 替换值（已编码）。
std::string replaceToken(const std::string& tpl, const std::string& name, const std::string& value) {
    std::string key = "{" + name + "}";
    size_t pos = tpl.find(key);
    if (pos == std::string::npos) return tpl;
    return tpl.substr(0, pos) + value + tpl.substr(pos + key.size());
}

/// 按 freshness_map（JSON 文本）映射时间范围取值；映射为空或查不到时原样返回。
/// 参数：mapJson = 映射 JSON；value = 原始取值。
std::string mapFreshness(const std::string& mapJson, const std::string& value) {
    if (mapJson.empty() || value.empty()) return value;
    try {
        json_mini::Value m = json_mini::parse(mapJson);
        const json_mini::Value* v = m.get(value);
        if (v && v->type == json_mini::Value::String) return v->asString();
    } catch (const std::exception&) {
    }
    return value;
}

}  // namespace

std::string buildRequestUrl(const WebEngineConfig& cfg, const std::string& query,
                            int count, int offset, const std::string& freshness) {
    const std::string encQuery = memoc::util::urlEncode(query);
    const bool hasQuery = cfg.endpoint.find("{query}") != std::string::npos;
    const bool hasCount = cfg.endpoint.find("{count}") != std::string::npos;
    const bool hasOffset = cfg.endpoint.find("{offset}") != std::string::npos;

    std::string url = cfg.endpoint;
    url = replaceToken(url, "query", encQuery);
    url = replaceToken(url, "count", std::to_string(count));
    url = replaceToken(url, "offset", std::to_string(offset + cfg.offset_base));

    if (!hasQuery && !cfg.query_param.empty())
        url = appendParam(url, cfg.query_param, query);
    if (!hasCount && !cfg.count_param.empty())
        url = appendParam(url, cfg.count_param, std::to_string(count));
    if (!hasOffset && !cfg.offset_param.empty() && offset > 0)
        url = appendParam(url, cfg.offset_param, std::to_string(offset + cfg.offset_base));
    if (!cfg.freshness_param.empty() && !freshness.empty())
        url = appendParam(url, cfg.freshness_param, mapFreshness(cfg.freshness_map, freshness));
    if (!cfg.extra_params.empty()) {
        std::string sep = url.find('?') == std::string::npos ? "?" : "&";
        url += sep + cfg.extra_params;
    }
    return url;
}

std::string buildRequestBody(const WebEngineConfig& cfg, const std::string& query,
                             int count, int offset) {
    if (cfg.body.empty()) return std::string();
    std::string body = cfg.body;
    body = replaceToken(body, "query", memoc::util::urlEncode(query));
    body = replaceToken(body, "query_raw", query);
    body = replaceToken(body, "count", std::to_string(count));
    body = replaceToken(body, "offset", std::to_string(offset + cfg.offset_base));
    return body;
}

}  // namespace agent::infra::builtin::web
