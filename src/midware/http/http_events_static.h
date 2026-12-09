// midware/http_events_static.h —— 本地事件服务器静态文件端点（/static）的请求解析与工具函数。
// 用途：前端「内置浏览器」用 /static?path=<URL 编码绝对路径>&token=<握手令牌> 打开本机网页文件。
#pragma once

#include <string>

namespace midware {
namespace httpstatic {

// /static 请求解析结果（只取端点需要的字段）。
struct StaticRequest {
    std::string method;   // HTTP 方法；HEAD 与 GET 同分支（只回头不送体）
    std::string query;    // 请求 query（不含 '?'，没有则空）
};

// 解析请求行：必须是 "<METHOD> /static HTTP/x.y"。不是 /static 端点 ⇒ 返回 false（交回主路由）。
bool parseStaticRequest(const std::string& headerBlock, StaticRequest& out);

// 解 %XX 转义（'+' 不当空格：路径里的 '+' 是字面字符）；非法转义原样保留。
std::string urlDecode(const std::string& s);

// 按扩展名查 MIME（文本类带 "; charset=utf-8"）；未知扩展名给 application/octet-stream。
std::string mimeTypeFor(const std::string& file_path);

}  // namespace httpstatic
}  // namespace midware
