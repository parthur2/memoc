// web_tools_test.cpp —— 内置网络工具 web_search 的回归测试。
// 覆盖:工具注册/schema / json_mini 的 \u 解码 / URL 编码与内网判定 / URL 组装 / rss+json+html 三种解析 / 正文抽取 / SSRF 拦截 / 参数与错误标记。
// 断言:每项独立 PASS/FAIL;任一 FAIL → 退出码 1。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"
#include "infra/entity/web_config.h"
#include "infra/tool/toolsmanager/tools_manager.h"
#include "infra/tool/builtin/web_search/web_guard.h"
#include "infra/tool/builtin/web_search/web_parse.h"
#include "infra/tool/builtin/web_search/web_text.h"
#include "infra/tool/builtin/web_search/web_search.h"
#include "infra/tool/builtin/web_search/web_url.h"
#include "support/http_client.h"
#include "support/json_mini.h"
#include "support/url_util.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define MEMOC_TEST_CLOSE_SOCKET closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define MEMOC_TEST_CLOSE_SOCKET close
#endif

using agent::infra::AgentContext;
using agent::infra::ToolCall;
using agent::infra::ToolResult;
using agent::infra::WebConfig;
using agent::infra::WebEngineConfig;
using agent::infra::builtin::web::WebResult;

namespace {

int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.empty() ? "" : " | ", detail.c_str());
    std::fflush(stdout);
    if (!ok) g_fail++;
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

/// 造一个带 web 配置的上下文。
/// 参数：enabled = 网络工具是否启用。
AgentContext makeCtx(bool enabled) {
    AgentContext ctx;
    ctx.session_id = "web_test";
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    ctx.web.enabled = enabled;
    ctx.web.max_results = 5;
    ctx.web.max_snippet_chars = 300;
    return ctx;
}

/// 用给定参数调用 web_search。
/// 参数：ctx = 上下文；args_json = 参数 JSON。
ToolResult callWeb(const AgentContext& ctx, const std::string& args_json) {
    ToolCall tc;
    tc.name = "web_search";
    tc.arguments_json = args_json;
    return agent::infra::builtin::web_search::run(ctx, tc);
}

/// 造一个 json 型引擎配置。
/// 参数：id = 引擎 id。
WebEngineConfig makeJsonEngine(const std::string& id) {
    WebEngineConfig e;
    e.id = id;
    e.type = "json";
    e.endpoint = "https://example.invalid/api";
    e.query_param = "q";
    e.title_field = "name";
    e.url_field = "url";
    e.snippet_field = "desc";
    return e;
}

const char* kRssSample =
    "<?xml version=\"1.0\" encoding=\"utf-8\" ?><rss version=\"2.0\"><channel>"
    "<title>demo</title>"
    "<item><title>第一条结果</title><link>https://a.example/1</link>"
    "<description>摘要一</description></item>"
    "<item><title>Second & result</title><link>https://b.example/2</link>"
    "<description><![CDATA[desc <b>two</b>]]></description></item>"
    "</channel></rss>";

const char* kGitHubJson =
    "{\"total_count\":2,\"items\":["
    "{\"full_name\":\"o/one\",\"html_url\":\"https://github.com/o/one\","
    "\"description\":\"first\",\"stargazers_count\":12,\"language\":\"Rust\"},"
    "{\"full_name\":\"o/two\",\"html_url\":\"https://github.com/o/two\","
    "\"description\":\"\\u4e2d\\u6587\\u7b80\\u4ecb\",\"stargazers_count\":3,\"language\":\"C++\"}]}";

const char* kHfJson =
    "[{\"id\":\"Qwen/Qwen3-8B\",\"downloads\":1234,\"likes\":56,\"pipeline_tag\":\"text-generation\"},"
    "{\"id\":\"ns/model-b\",\"downloads\":7,\"likes\":1,\"pipeline_tag\":\"fill-mask\"}]";

const char* kBaiduHtml =
    "<div class=\"result c-container\" data-click='{\"mu\":\"https://real.example/page1\"}'>"
    "<h3 class=\"t\"><a href=\"http://www.baidu.com/link?url=xxx\">\xe7\xac\xac\xe4\xb8\x80\xe6\x9d\xa1"
    "</a></h3><div class=\"c-abstract\">\xe6\x91\x98\xe8\xa6\x81\xe4\xb8\x80</div></div>"
    "<div class=\"result c-container\" data-click='{\"mu\":\"https://real.example/page2\"}'>"
    "<h3 class=\"t\"><a href=\"/link?url=yyy\">\xe7\xac\xac\xe4\xba\x8c\xe6\x9d\xa1</a></h3>"
    "<div class=\"c-abstract\">\xe6\x91\x98\xe8\xa6\x81\xe4\xba\x8c</div></div>";

/// 起一个只服务一次的本地 HTTP 服务器：回 302 跳到 location。
/// 参数：location = 302 的 Location 头；port = 出参（监听端口）。
int startRedirectServer(const std::string& location, int* port) {
    int fd = static_cast<int>(socket(AF_INET, SOCK_STREAM, 0));
    if (fd < 0) return -1;
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        MEMOC_TEST_CLOSE_SOCKET(fd);
        return -1;
    }
    socklen_t len = sizeof(addr);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&addr), &len) != 0) {
        MEMOC_TEST_CLOSE_SOCKET(fd);
        return -1;
    }
    if (listen(fd, 4) != 0) {
        MEMOC_TEST_CLOSE_SOCKET(fd);
        return -1;
    }
    *port = ntohs(addr.sin_port);
    std::thread([fd, location]() {
        int c = static_cast<int>(accept(fd, nullptr, nullptr));
        if (c >= 0) {
            char buf[2048];
            recv(c, buf, sizeof(buf), 0);
            const std::string resp =
                "HTTP/1.1 302 Found\r\nLocation: " + location +
                "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(c, resp.data(), static_cast<int>(resp.size()), 0);
            MEMOC_TEST_CLOSE_SOCKET(c);
        }
        MEMOC_TEST_CLOSE_SOCKET(fd);
    }).detach();
    return 0;
}

// ---- 1. 工具注册与 schema ----
static void testToolSchema() {
    bool found_def = false;
    for (const auto& t : agent::infra::builtinToolBaseline()) {
        if (t.name == "web_search") found_def = true;
    }
    check(found_def, "web_search 已注册进 builtin 工具基线");

    const auto defs = agent::infra::builtin::web_search::defs();
    check(defs.size() == 1, "toolDefs 返回 1 条定义", "size=" + std::to_string(defs.size()));
    if (!defs.empty()) {
        check(defs[0].name == "web_search", "工具名是 web_search", defs[0].name);
        check(defs[0].description.size() > 80, "工具说明足够长（策略闸门要求）",
              "len=" + std::to_string(defs[0].description.size()));
        bool schema_ok = false;
        std::string schema_err;
        try {
            json_mini::Value v = json_mini::parse(defs[0].parameters_json);
            const json_mini::Value* props = v.get("properties");
            const json_mini::Value* req = v.get("required");
            schema_ok = v.isObject() && props && props->isObject() && req && req->isArray();
            if (schema_ok) {
                for (const char* key : {"query", "mode", "engine", "count", "offset", "freshness", "method", "headers", "body"}) {
                    if (!props->get(key)) { schema_ok = false; schema_err = key; break; }
                }
            }
        } catch (const std::exception& e) {
            schema_err = e.what();
        }
        check(schema_ok, "参数 schema 是合法 JSON 且字段齐全",
              schema_err.empty() ? "" : schema_err);
    }
}

// ---- 2. json_mini 的 \uXXXX 解码 ----
static void testJsonUnicode() {
    try {
        json_mini::Value v = json_mini::parse("{\"t\":\"\\u4e2d\\u6587\",\"e\":\"\\ud83d\\ude00\"}");
        const json_mini::Value* t = v.get("t");
        const json_mini::Value* e = v.get("e");
        check(t && t->asString() == "\xe4\xb8\xad\xe6\x96\x87", "中文 \\uXXXX 正确还原",
              t ? t->asString() : "(null)");
        check(e && e->asString() == "\xf0\x9f\x98\x80", "代理对 \\ud83d\\ude00 正确还原",
              e ? e->asString() : "(null)");
    } catch (const std::exception& ex) {
        check(false, "json_mini 解析 \\u 转义", ex.what());
    }
}

// ---- 3. URL 编码与内网判定 ----
static void testUrlEncode() {
    check(memoc::util::urlEncode("a b&c=d") == "a%20b%26c%3Dd", "urlEncode 转义空格与 & =",
          memoc::util::urlEncode("a b&c=d"));
    check(memoc::util::urlDecode("a%20b%26c") == "a b&c", "urlDecode 还原",
          memoc::util::urlDecode("a%20b%26c"));
    check(memoc::util::isPrivateIpv4("127.0.0.1"), "127.0.0.1 判为内网");
    check(memoc::util::isPrivateIpv4("192.168.1.10"), "192.168.x 判为内网");
    check(memoc::util::isPrivateIpv4("172.16.0.1"), "172.16.x 判为内网");
    check(!memoc::util::isPrivateIpv4("8.8.8.8"), "8.8.8.8 不判为内网");
}

// ---- 4. URL 组装 ----
static void testUrlBuild() {
    {
        WebEngineConfig e = makeJsonEngine("mock");
        e.endpoint = "https://example.invalid/api?q={query}";
        e.count_param = "limit";
        const std::string url = agent::infra::builtin::web::buildRequestUrl(e, "a b&c", 7, 0, "");
        check(contains(url, "q=a%20b%26c"), "模板占位符替换并编码", url);
        check(contains(url, "limit=7"), "条数参数追加", url);
    }
    {
        WebEngineConfig e = makeJsonEngine("mock");
        e.endpoint = "https://example.invalid/api";
        e.query_param = "q";
        e.count_param = "limit";
        e.offset_param = "offset";
        e.offset_base = 1;
        e.freshness_param = "freshness";
        e.freshness_map = "{\"day\":\"pd\",\"week\":\"pw\"}";
        const std::string url = agent::infra::builtin::web::buildRequestUrl(e, "x", 5, 2, "day");
        check(contains(url, "q=x"), "query_param 追加", url);
        check(contains(url, "offset=3"), "offset 走 offset_base（1 起）", url);
        check(contains(url, "freshness=pd"), "freshness 走映射表", url);
    }
    {
        WebEngineConfig e;
        e.method = "POST";
        e.body = "{\"PageSize\":{count},\"Name\":\"{query_raw}\"}";
        const std::string body = agent::infra::builtin::web::buildRequestBody(e, "qwen", 6, 0);
        check(contains(body, "\"PageSize\":6"), "POST 体模板替换 count", body);
        check(contains(body, "\"Name\":\"qwen\""), "POST 体模板替换 query_raw", body);
    }
}

// ---- 5. rss 解析 ----
static void testParseRss() {
    {
        const auto results = agent::infra::builtin::web::parseRss(kRssSample);
        check(results.size() == 2, "rss 解析出 2 条", "size=" + std::to_string(results.size()));
        if (results.size() == 2) {
            check(results[0].title == "\xe7\xac\xac\xe4\xb8\x80\xe6\x9d\xa1\xe7\xbb\x93\xe6\x9e\x9c",
                  "rss 标题取对", results[0].title);
            check(results[0].url == "https://a.example/1", "rss 链接取对", results[0].url);
            check(results[0].snippet == "\xe6\x91\x98\xe8\xa6\x81\xe4\xb8\x80", "rss 摘要取对",
                  results[0].snippet);
            check(results[1].title == "Second & result", "rss 实体反转义", results[1].title);
            check(results[1].snippet == "desc two", "rss CDATA 去标签", results[1].snippet);
        }
    }
}

// ---- 6. json 解析 ----
static void testParseJson() {
    {
        WebEngineConfig e = makeJsonEngine("gh");
        e.results_path = "items";
        e.title_field = "full_name";
        e.url_field = "html_url";
        e.snippet_field = "description";
        e.extra_fields.push_back({"stars", "stargazers_count"});
        e.extra_fields.push_back({"lang", "language"});
        const auto results = agent::infra::builtin::web::parseJson(e, kGitHubJson);
        check(results.size() == 2, "json 解析出 2 条", "size=" + std::to_string(results.size()));
        if (results.size() == 2) {
            check(results[0].title == "o/one", "json 标题字段映射", results[0].title);
            check(results[0].url == "https://github.com/o/one", "json 链接字段映射", results[0].url);
            check(results[1].snippet == "\xe4\xb8\xad\xe6\x96\x87\xe7\xae\x80\xe4\xbb\x8b",
                  "json 中文 \\u 转义还原", results[1].snippet);
            check(results.size() > 0 && results[0].extras.size() == 2, "extra_fields 映射出附加字段",
                  results[0].extras.size() == 2 ? results[0].extras[0].second : "");
        }
    }
    {
        WebEngineConfig e = makeJsonEngine("hf");
        e.title_field = "id";
        e.url_field = "id";
        e.extra_fields.push_back({"downloads", "downloads"});
        const auto results = agent::infra::builtin::web::parseJson(e, kHfJson);
        check(results.size() == 2, "json 根即数组时也能解析", "size=" + std::to_string(results.size()));
        if (!results.empty())
            check(results[0].title == "Qwen/Qwen3-8B", "hf 模型 id 取对", results[0].title);
    }
}

// ---- 7. html 解析 ----
static void testParseHtml() {
    {
        WebEngineConfig e;
        e.type = "html";
        e.item_pattern = "<div[^>]*class=\"[^\"]*c-container[^\"]*\"[\\s\\S]*?(?=<div[^>]*class=\"[^\"]*c-container|$)";
        e.title_regex = "<h3[^>]*>[\\s\\S]{0,400}?<a[^>]*>([^<]{1,200})</a>";
        e.url_regex = "\"mu\":\"([^\"]+)\"";
        e.snippet_regex = "<div[^>]*class=\"[^\"]*c-abstract[^\"]*\"[^>]*>([\\s\\S]{0,600}?)</div>";
        const auto results = agent::infra::builtin::web::parseHtml(e, kBaiduHtml);
        check(results.size() == 2, "html 切出 2 个结果块", "size=" + std::to_string(results.size()));
        if (results.size() == 2) {
            check(results[0].title == "\xe7\xac\xac\xe4\xb8\x80\xe6\x9d\xa1", "html 标题取对",
                  results[0].title);
            check(results[0].url == "https://real.example/page1", "html 用 mu 取真实链接",
                  results[0].url);
            check(results[0].snippet == "\xe6\x91\x98\xe8\xa6\x81\xe4\xb8\x80", "html 摘要取对",
                  results[0].snippet);
        }
    }
}

// ---- 8. 正文抽取 ----
static void testExtractText() {
    {
        const std::string html =
            "<html><head><title> 标题页 </title><style>b{}</style></head><body>"
            "<script>evil()</script><nav>导航</nav><h1>正文标题</h1>"
            "<p>第一段&第二</p><p>第三段</p></body></html>";
        const auto page = agent::infra::builtin::web::extractPageText(html, 1000);
        check(page.title == "\u6807\u9898\u9875", "抽取 <title>", page.title);
        check(contains(page.text, "\u7b2c\u4e00\u6bb5") && contains(page.text, "\u7b2c\u4e09\u6bb5"),
              "正文保留段落", page.text);
        check(!contains(page.text, "evil()"), "正文剔除 script", page.text);
        check(!contains(page.text, "\u5bfc\u822a"), "正文剔除 nav", page.text);
        check(contains(page.text, "&"), "实体 & 反转义成 &", page.text);
        const auto short1 = agent::infra::builtin::web::extractPageText(html, 5);
        check(short1.text.size() < 40, "正文按字符数截断", "len=" + std::to_string(short1.text.size()));
    }
}

// ---- 9. SSRF 防护 ----
static void testSsrfGuard() {
    {
        std::string err;
        check(!agent::infra::builtin::web::checkFetchUrl("http://127.0.0.1/x", {}, false, &err),
              "内网回环地址被拦截", err);
        err.clear();
        check(!agent::infra::builtin::web::checkFetchUrl("file:///etc/passwd", {}, false, &err),
              "非 http(s) 协议被拦截", err);
        err.clear();
        check(!agent::infra::builtin::web::checkFetchUrl("http://192.168.0.1/x", {}, false, &err),
              "内网地址被拦截", err);
        err.clear();
        check(agent::infra::builtin::web::checkFetchUrl("http://8.8.8.8/x", {}, false, &err),
              "公网 IP 放行", err);
        err.clear();
        check(!agent::infra::builtin::web::checkFetchUrl("http://8.8.8.8/x", {"example.com"}, false, &err),
              "域名白名单生效", err);
        err.clear();
        check(agent::infra::builtin::web::checkFetchUrl("http://8.8.8.8/x", {"8.8.8.8"}, false, &err),
              "白名单命中放行", err);
        err.clear();
        check(agent::infra::builtin::web::checkFetchUrl("http://127.0.0.1/x", {}, true, &err),
              "显式允许内网时放行", err);
    }
}

// ---- 10. 重定向守卫（公网 URL 302 到内网是 SSRF 绕过） ----
static void testRedirectGuard() {
    {
        int port = 0;
        const std::string target = "http://127.0.0.1:9/secret";
        const int rc = startRedirectServer(target, &port);
        check(rc == 0 && port > 0, "本地 302 服务器起得来", "port=" + std::to_string(port));
        if (rc == 0 && port > 0) {
            std::string guarded_url;
            agent::http::HttpOptions opt;
            opt.timeout_sec = 5;
            opt.max_redirects = 3;
            opt.redirect_guard = [&guarded_url](const std::string& u, std::string* err) {
                guarded_url = u;
                if (err) *err = "内网地址被拦下";
                return false;
            };
            const agent::http::Response resp = agent::http::request(
                "http://127.0.0.1:" + std::to_string(port) + "/start", opt);
            check(!resp.ok, "守卫拒绝时请求失败", resp.error);
            check(resp.error_kind == "redirect", "错误分类是 redirect", resp.error_kind);
            check(guarded_url == target, "守卫拿到了重定向目标地址", guarded_url);
        }
    }
}

/// 从连接里读完整的一个 HTTP 请求（头 + 体）。
std::string readHttpRequest(int c) {
    std::string req;
    char buf[4096];
    int got = 0;
    while ((got = recv(c, buf, sizeof(buf), 0)) > 0) {
        req.append(buf, (size_t)got);
        const size_t head_end = req.find("\r\n\r\n");
        if (head_end == std::string::npos) continue;
        const std::string head = req.substr(0, head_end);
        size_t content_len = 0;
        const size_t cl = head.find("Content-Length:");
        if (cl != std::string::npos) content_len = (size_t)atoi(head.c_str() + cl + 15);
        if (req.size() >= head_end + 4 + content_len) break;
    }
    return req;
}

/// 把一个请求回显成 JSON（验「参数真发出去了」）。
std::string echoPayload(const std::string& req) {
    const size_t head_end = req.find("\r\n\r\n");
    const std::string head = head_end == std::string::npos ? req : req.substr(0, head_end);
    const std::string body = head_end == std::string::npos ? "" : req.substr(head_end + 4);
    const size_t eol = head.find("\r\n");
    const std::string line = head.substr(0, eol);
    const size_t sp1 = line.find(' ');
    const size_t sp2 = sp1 == std::string::npos ? std::string::npos : line.find(' ', sp1 + 1);
    const std::string method = sp1 == std::string::npos ? "" : line.substr(0, sp1);
    const std::string path = sp2 == std::string::npos ? "" : line.substr(sp1 + 1, sp2 - sp1 - 1);
    return "{\"method\":\"" + method + "\",\"path\":\"" + path + "\",\"raw\":\"" + head +
           "\",\"body\":\"" + body + "\"}";
}

/// 起一个本地 echo 服务器：把收到的请求行/头/体回显成 JSON（验「参数真发出去了」）。
/// 参数：port = 出参（监听端口）。
int startEchoServer(int* port) {
    int fd = static_cast<int>(socket(AF_INET, SOCK_STREAM, 0));
    if (fd < 0) return -1;
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        MEMOC_TEST_CLOSE_SOCKET(fd);
        return -1;
    }
    socklen_t len = sizeof(addr);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&addr), &len) != 0) {
        MEMOC_TEST_CLOSE_SOCKET(fd);
        return -1;
    }
    if (listen(fd, 4) != 0) {
        MEMOC_TEST_CLOSE_SOCKET(fd);
        return -1;
    }
    *port = ntohs(addr.sin_port);
    std::thread([fd]() {
        // 服务多次（一个测试用例一次请求，服务器要能接多轮）。
        for (int round = 0; round < 8; ++round) {
            int c = static_cast<int>(accept(fd, nullptr, nullptr));
            if (c < 0) break;
            const std::string json = echoPayload(readHttpRequest(c));
            const std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                                    std::to_string(json.size()) + "\r\nConnection: close\r\n\r\n" + json;
            send(c, resp.data(), static_cast<int>(resp.size()), 0);
            MEMOC_TEST_CLOSE_SOCKET(c);
        }
        MEMOC_TEST_CLOSE_SOCKET(fd);
    }).detach();
    return 0;
}

// ---- 12. mode=request（自定义 HTTP 请求：method / headers / body） ----
/// 基本用法：POST + 自定义头 + 请求体，回执写清状态码与 Content-Type。
void checkRequestBasics(const std::string& url) {
    AgentContext ctx = makeCtx(true);
    // 本机 mock 服务 ⇒ 显式放开内网。
    ctx.web.fetch_allow_private = true;
    ctx.web.timeout_sec = 5;
    const std::string args = "{\"query\":\"" + url + "\",\"mode\":\"request\",\"method\":\"POST\","
                             "\"headers\":\"{\\\"X-Api-Key\\\":\\\"k123\\\"}\","
                             "\"body\":\"{\\\"hello\\\":\\\"world\\\"}\"}";
    ToolResult r = callWeb(ctx, args);
    check(r.ok, "request 模式请求成功", r.error);
    check(contains(r.output, "\"method\":\"POST\""), "服务器收到的确实是 POST",
          r.output.substr(0, 200));
    check(contains(r.output, "X-Api-Key: k123"), "自定义请求头真发出去了",
          r.output.substr(0, 300));
    check(contains(r.output, "hello"), "请求体真发出去了", r.output.substr(0, 300));
    check(contains(r.output, "状态: 200"), "回执写清状态码", r.output.substr(0, 120));
    check(contains(r.output, "application/json"), "回执写清 Content-Type",
          r.output.substr(0, 120));
}

/// 不传 method 时默认 GET。
void checkRequestDefaults(const std::string& url) {
    AgentContext ctx = makeCtx(true);
    ctx.web.fetch_allow_private = true;
    ctx.web.timeout_sec = 5;
    ToolResult r = callWeb(ctx, "{\"query\":\"" + url + "\",\"mode\":\"request\"}");
    check(r.ok, "不传 method 时默认 GET", r.error);
    check(contains(r.output, "\"method\":\"GET\""), "默认方法是 GET", r.output.substr(0, 200));
}

/// SSRF：内网默认必须被拦（request 模式与 fetch 同一套防护）。
void checkRequestBlocked(const std::string& url) {
    AgentContext ctx = makeCtx(true);
    ctx.web.fetch_allow_private = false;
    ToolResult r = callWeb(ctx, "{\"query\":\"" + url + "\",\"mode\":\"request\"}");
    check(!r.ok && contains(r.error, "[web_request_blocked]"),
          "内网地址被 request 模式拦下", r.error);
}

/// 危险方法 / 危险头 / 非法 headers 都要被拒。
void checkRequestGuards() {
    {
        AgentContext ctx = makeCtx(true);
        ToolResult r = callWeb(ctx, "{\"query\":\"https://x.example\",\"mode\":\"request\","
                                     "\"method\":\"TRACE\"}");
        check(!r.ok && contains(r.error, "[web_bad_method]"), "危险方法被拒", r.error);
    }
    {
        AgentContext ctx = makeCtx(true);
        ToolResult r = callWeb(ctx, "{\"query\":\"https://x.example\",\"mode\":\"request\","
                                     "\"headers\":\"{\\\"Host\\\":\\\"evil.example\\\"}\"}");
        check(!r.ok && contains(r.error, "[web_forbidden_header]"),
              "禁止自定义 Host 头", r.error);
    }
    {
        AgentContext ctx = makeCtx(true);
        ToolResult r = callWeb(ctx, "{\"query\":\"https://x.example\",\"mode\":\"request\","
                                     "\"headers\":\"not json\"}");
        check(!r.ok && contains(r.error, "[web_bad_arguments]"), "headers 非法 JSON 报参数错",
              r.error);
    }
}

static void testRequestMode() {
    int port = 0;
    const int rc = startEchoServer(&port);
    check(rc == 0 && port > 0, "本地 echo 服务器起得来", "port=" + std::to_string(port));
    if (rc != 0 || port <= 0) return;
    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/api/echo";
    checkRequestBasics(url);
    checkRequestDefaults(url);
    checkRequestBlocked(url);
    checkRequestGuards();
}

// ---- 13. 工具错误语义 ----
static void testErrorSemantics() {
    {
        ToolResult r = callWeb(makeCtx(false), "{\"query\":\"x\"}");
        check(!r.ok && contains(r.error, "[web_disabled]"), "未启用时给出 web_disabled 标记", r.error);
    }
    {
        ToolResult r = callWeb(makeCtx(true), "{}");
        check(!r.ok && contains(r.error, "[web_bad_arguments]"), "缺 query 报参数错误", r.error);
    }
    {
        ToolResult r = callWeb(makeCtx(true), "{\"query\":\"x\",\"mode\":\"bogus\"}");
        check(!r.ok && contains(r.error, "[web_bad_arguments]"), "非法 mode 报参数错误", r.error);
    }
    {
        ToolResult r = callWeb(makeCtx(true), "{\"query\":\"x\",\"engine\":\"nope\"}");
        check(!r.ok && contains(r.error, "[web_unknown_engine]"), "未知引擎有专门标记", r.error);
    }
    {
        ToolResult r = callWeb(makeCtx(true), "not json");
        check(!r.ok && contains(r.error, "[web_bad_arguments]"), "非法参数 JSON 有专门标记", r.error);
    }
}

}  // namespace

int main() {
#ifdef _WIN32
    WSADATA wsa_data;
    WSAStartup(MAKEWORD(2, 2), &wsa_data);
#endif
    testToolSchema();
    testJsonUnicode();
    testUrlEncode();
    testUrlBuild();
    testParseRss();
    testParseJson();
    testParseHtml();
    testExtractText();
    testSsrfGuard();
    testRedirectGuard();
    testRequestMode();
    testErrorSemantics();
    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return g_fail == 0 ? 0 : 1;
}