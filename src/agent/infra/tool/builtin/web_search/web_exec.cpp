// builtin/web_search/web_exec.cpp —— 搜索与抓取的执行与渲染
#include "infra/tool/builtin/web_search/web_exec.h"

#include "infra/tool/builtin/web_search/web_guard.h"
#include "infra/tool/builtin/web_search/web_parse.h"
#include "infra/tool/builtin/web_search/web_text.h"
#include "infra/tool/builtin/web_search/web_url.h"

#include "../../../../../utils/support/http_client.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace agent::infra::builtin::web {

namespace {

constexpr int kMaxResults = 20;
constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36";

/// 各引擎最近一次请求的时刻（限流用）。
std::map<std::string, std::chrono::steady_clock::time_point>& lastHitMap() {
    static std::map<std::string, std::chrono::steady_clock::time_point> m;
    return m;
}

std::mutex& lastHitMutex() {
    static std::mutex m;
    return m;
}

/// 同引擎请求间隔不足时补等待（防搜狗/百度这类后端限流封禁）。
/// 参数：cfg = 网络配置；engineId = 引擎 id。
void waitEngineInterval(const WebConfig& cfg, const std::string& engineId) {
    const int gap = cfg.engine_min_interval_ms;
    if (gap <= 0) return;
    std::lock_guard<std::mutex> lk(lastHitMutex());
    auto& map = lastHitMap();
    const auto now = std::chrono::steady_clock::now();
    auto it = map.find(engineId);
    if (it != map.end()) {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second).count();
        if (elapsed < gap) std::this_thread::sleep_for(std::chrono::milliseconds(gap - elapsed));
    }
    map[engineId] = std::chrono::steady_clock::now();
}

/// 按 id 或 auto 路由挑引擎；挑不到时把原因写进 r 并返回 nullptr。
/// 参数：cfg = 网络配置；engineId = 指定引擎（空/auto = 自动）；query = 查询词；r = 出参。
const WebEngineConfig* pickEngine(const WebConfig& cfg, const std::string& engineId,
                                  const std::string& query, ToolResult* r) {
    if (!engineId.empty() && engineId != "auto") {
        const WebEngineConfig* e = cfg.findEngine(engineId);
        if (!e) {
            std::string ids;
            for (const auto& x : cfg.engines) { if (!ids.empty()) ids += ", "; ids += x.id; }
            r->ok = false;
            r->error = "[web_unknown_engine] 未知引擎: " + engineId + "（可用: " + ids + "）";
            return nullptr;
        }
        if (!e->enabled) {
            r->ok = false;
            r->error = "[web_unknown_engine] 引擎已禁用: " + engineId;
            return nullptr;
        }
        return e;
    }
    std::string low;
    for (char c : query) low += (char)std::tolower((unsigned char)c);
    for (const auto& route : cfg.auto_routes) {
        if (route.first.empty()) continue;
        if (low.find(route.first) == std::string::npos) continue;
        const WebEngineConfig* e = cfg.findEngine(route.second);
        if (e && e->enabled) return e;
    }
    const WebEngineConfig* e = cfg.findEngine(cfg.default_engine);
    if (!e) {
        r->ok = false;
        r->error = "[web_unknown_engine] 未配置默认引擎（agent.tool.web.default_engine）";
        return nullptr;
    }
    return e;
}

/// 按引擎配置组装 HTTP 选项（请求头/鉴权/上限/校验）。
/// 参数：cfg = 网络配置；eng = 引擎配置；verify = 是否校验证书。
agent::http::HttpOptions buildOptions(const WebConfig& cfg, const WebEngineConfig& eng, bool verify) {
    agent::http::HttpOptions opt;
    opt.method = eng.method.empty() ? "GET" : eng.method;
    opt.user_agent = kUserAgent;
    opt.accept = "text/html,application/xhtml+xml,application/json,application/xml;q=0.9,*/*;q=0.8";
    opt.timeout_sec = cfg.timeout_sec;
    opt.max_body_bytes = cfg.max_response_bytes;
    opt.max_redirects = 3;
    opt.verify_ssl = verify;
    for (const auto& kv : eng.headers) opt.headers.push_back(kv);
    if (!eng.api_key.empty() && !eng.auth_header.empty())
        opt.headers.push_back({eng.auth_header, eng.auth_prefix + eng.api_key});
    return opt;
}

/// 把 HTTP 失败翻译成带 marker 的错误文本。
/// 参数：resp = 响应；marker = 对应 marker。
std::string httpErrorText(const agent::http::Response& resp, const char* marker) {
    return std::string("[") + marker + "] " + resp.error;
}

/// 渲染搜索结果为文本。
/// 参数：args = 调用参数；eng = 引擎；results = 结果；total = 后端总条数；ms = 耗时；cfg = 配置。
std::string renderResults(const WebArgs& args, const WebEngineConfig& eng,
                          const std::vector<WebResult>& results, size_t total, long long ms,
                          const WebConfig& cfg) {
    std::string out = "搜索: \"" + args.query + "\" | 引擎: " + eng.id +
                      " | 用时: " + std::to_string(ms) + "ms | 返回: " +
                      std::to_string(results.size()) + " 条(共 " + std::to_string(total) + " 条)\n";
    for (size_t i = 0; i < results.size(); ++i) {
        const WebResult& r = results[i];
        out += "[" + std::to_string(i + 1) + "] " + (r.title.empty() ? r.url : r.title) + "\n";
        if (!r.url.empty()) out += "    " + r.url + "\n";
        if (!r.snippet.empty()) out += "    " + truncateChars(r.snippet, cfg.max_snippet_chars) + "\n";
        if (!r.extras.empty()) {
            out += "    附加: ";
            for (size_t k = 0; k < r.extras.size(); ++k) {
                if (k) out += " | ";
                out += r.extras[k].first + " " + r.extras[k].second;
            }
            out += "\n";
        }
    }
    if (results.empty()) out += "未找到匹配结果。\n";
    return out;
}

/// 渲染抓取结果为文本。
/// 参数：url = 目标 URL；page = 抽取到的正文；rawBytes = 原始字节数；ms = 耗时。
std::string renderFetch(const std::string& url, const PageText& page, size_t rawBytes, long long ms) {
    std::string out = "抓取: " + url + " | 用时: " + std::to_string(ms) + "ms | 正文 " +
                      std::to_string(page.text.size()) + " 字(原始 " + std::to_string(rawBytes) + " B)\n";
    if (!page.title.empty()) out += "标题: " + page.title + "\n";
    out += "正文:\n" + page.text + "\n";
    return out;
}

}  // namespace

void doSearch(const WebConfig& cfg, const WebArgs& args, ToolResult* r) {
    const WebEngineConfig* eng = pickEngine(cfg, args.engine, args.query, r);
    if (!eng) return;
    const int count = args.count > 0 ? std::min(args.count, kMaxResults)
                                     : std::min(cfg.max_results, kMaxResults);
    if (args.offset > 0 && eng->offset_param.empty() &&
        eng->endpoint.find("{offset}") == std::string::npos) {
        r->ok = false;
        r->error = "[web_no_paging] 引擎 " + eng->id + " 不支持翻页（offset 只能为 0）。";
        return;
    }
    const std::string url = buildRequestUrl(*eng, args.query, count, args.offset, args.freshness);
    waitEngineInterval(cfg, eng->id);
    const auto t0 = std::chrono::steady_clock::now();
    agent::http::HttpOptions opt = buildOptions(cfg, *eng, cfg.verify_ssl);
    opt.body = buildRequestBody(*eng, args.query, count, args.offset);
    const agent::http::Response resp = agent::http::request(url, opt);
    r->duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - t0).count();
    if (!resp.ok) {
        r->ok = false;
        const char* marker = "web_http_error";
        if (resp.error_kind == "timeout") marker = "web_timeout";
        else if (resp.error_kind == "too_large") marker = "web_response_too_large";
        else if (resp.error_kind == "encoding") marker = "web_gzip_unsupported";
        else if (resp.error_kind == "redirect") marker = "web_http_error";
        r->error = httpErrorText(resp, marker);
        return;
    }
    const std::vector<WebResult> all = parseByType(*eng, resp.body);
    std::vector<WebResult> shown(all.begin(),
                                 all.begin() + std::min<size_t>(all.size(), (size_t)count));
    for (auto& x : shown) {
        if (!eng->url_prefix.empty() && !x.url.empty() && x.url.rfind("http", 0) != 0)
            x.url = eng->url_prefix + x.url;
    }
    r->ok = true;
    r->output = renderResults(args, *eng, shown, all.size(), r->duration_ms, cfg);
    // 结构化元信息（进「发给 LLM 的信封」；不进落库 output）：
    // 总条数 / 本次显示条数 ⇒ 模型据此判断"还有没有更多、要不要翻页"。
    r->meta.emplace_back("results", std::to_string(all.size()));
    r->meta.emplace_back("shown", std::to_string(shown.size()));
}

void doFetch(const WebConfig& cfg, const WebArgs& args, ToolResult* r) {
    std::string err;
    if (!checkFetchUrl(args.query, cfg.fetch_allow_hosts, cfg.fetch_allow_private, &err)) {
        r->ok = false;
        r->error = "[web_fetch_blocked] " + err;
        return;
    }
    WebEngineConfig plain;
    plain.id = "fetch";
    plain.type = "json";
    const agent::http::HttpOptions opt = buildOptions(cfg, plain, true);
    agent::http::HttpOptions o = opt;
    o.max_body_bytes = cfg.fetch_max_bytes;
    o.redirect_guard = [&cfg](const std::string& next, std::string* err) {
        return checkFetchUrl(next, cfg.fetch_allow_hosts, cfg.fetch_allow_private, err);
    };
    const auto t0 = std::chrono::steady_clock::now();
    const agent::http::Response resp = agent::http::request(args.query, o);
    r->duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - t0).count();
    if (!resp.ok) {
        r->ok = false;
        const char* marker = "web_http_error";
        if (resp.error_kind == "timeout") marker = "web_timeout";
        else if (resp.error_kind == "too_large") marker = "web_response_too_large";
        else if (resp.error_kind == "encoding") marker = "web_gzip_unsupported";
        else if (resp.error_kind == "redirect") marker = "web_fetch_blocked";
        r->error = httpErrorText(resp, marker);
        return;
    }
    const std::string ct = resp.content_type;
    if (!ct.empty() && ct.find("text/") == std::string::npos &&
        ct.find("json") == std::string::npos && ct.find("xml") == std::string::npos) {
        r->ok = false;
        r->error = "[web_fetch_not_text] 目标不是文本内容（Content-Type: " + ct + "）";
        return;
    }
    const PageText page = extractPageText(resp.body, cfg.fetch_max_chars);
    r->ok = true;
    r->output = renderFetch(resp.final_url.empty() ? args.query : resp.final_url, page,
                            resp.body.size(), r->duration_ms);
}

}  // namespace agent::infra::builtin::web
