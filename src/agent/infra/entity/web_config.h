// infra/entity/web_config.h —— 网络工具配置（纯数据，infra 不读库）
// 配置真源 = registry.db 的 agent_config 表（keypath=agent.tool.web / agent.tool.web.engine.<id>）。
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace agent::infra {

/// 一个搜索引擎/站点的调用与解析规则（全部来自配置，代码不写死引擎）。
struct WebEngineConfig {
    std::string id;                     // 引擎 id（如 bing / github / hf）
    std::string label;                  // 展示名（空 = 用 id）
    std::string type;                   // 解析器类型：rss | json | html
    std::string endpoint;               // URL 模板（{query}/{count}/{offset} 占位）
    std::string method = "GET";         // 请求方法（GET / POST）
    std::string body;                   // POST 请求体模板（{query}/{count}/{offset} 占位）
    std::string query_param;            // json 型：query 放进哪个查询参数
    std::string url_prefix;             // 链接前缀（字段值不是完整 URL 时拼在前面）
    std::vector<std::pair<std::string, std::string>> headers;  // 额外请求头
    std::string api_key;                // 鉴权值（只进请求头，不进日志）
    std::string auth_header;            // 鉴权头名（如 X-Subscription-Token）
    std::string auth_prefix;            // 鉴权值前缀（如 "Bearer "）
    std::string results_path;           // json 型：结果数组点路径（空 = 根即数组）
    std::string title_field;            // json 型：标题字段
    std::string url_field;              // json 型：链接字段
    std::string snippet_field;          // json 型：摘要字段
    std::vector<std::pair<std::string, std::string>> extra_fields;  // 附加字段：显示名 → 字段路径
    std::string item_pattern;           // html 型：切结果块的正则（匹配整块）
    std::string title_regex;            // html 型：块内抽标题的正则（组 1）
    std::string url_regex;              // html 型：块内抽链接的正则（组 1）
    std::string snippet_regex;          // html 型：块内抽摘要的正则（组 1）
    std::string count_param;            // 条数参数名（空 = 不传）
    std::string offset_param;           // 翻页参数名（空 = 不支持）
    int offset_base = 0;                // 翻页基准（0 起 / 1 起）
    std::string freshness_param;        // 时间范围参数名（空 = 不支持）
    std::string freshness_map;          // 时间范围取值映射（JSON 文本，空 = 直通）
    std::string extra_params;           // 固定查询参数（k=v&k2=v2）
    std::string charset;                // 响应编码（空 = 按 Content-Type 猜）
    bool enabled = true;                // 该引擎是否启用
};

/// 网络工具的全局配置。
struct WebConfig {
    bool enabled = false;               // 总开关
    int timeout_sec = 15;               // 单次请求超时（秒）
    long long max_response_bytes = 512 * 1024;   // 响应体上限（字节）
    int max_results = 5;                // 默认返回条数
    int max_snippet_chars = 300;        // 单条摘要最大字符数
    bool verify_ssl = false;            // search 模式是否校验证书
    long long fetch_max_bytes = 512 * 1024;       // fetch 模式下载上限（字节）
    int fetch_max_chars = 20000;        // fetch 模式正文最大字符数
    std::vector<std::string> fetch_allow_hosts;   // fetch 域名白名单（空 = 任意公网）
    bool fetch_allow_private = false;               // fetch 是否允许内网地址（默认 0，防 SSRF）
    std::vector<std::pair<std::string, std::string>> auto_routes;  // 匹配词 → 引擎 id
    std::string default_engine;         // auto 未命中时用的引擎
    int engine_min_interval_ms = 1000;  // 同引擎两次请求最小间隔（防限流）
    std::vector<WebEngineConfig> engines;

    /// 按 id 找引擎；找不到返回 nullptr。
    /// 参数：id = 引擎 id。
    const WebEngineConfig* findEngine(const std::string& id) const;
};

}  // namespace agent::infra
