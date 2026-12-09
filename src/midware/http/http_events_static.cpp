// midware/http_events_static.cpp —— 静态文件端点（/static）的请求解析与工具函数实现。
// 纯函数层：不碰 socket、不依赖 HttpEventsServer ⇒ 可被独立单测直接链接。
#include "http_events_static.h"

#include <cctype>
#include <cstddef>

namespace midware {
namespace httpstatic {

namespace {

// 十六进制字符 → 数值；非十六进制返回 -1。
int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// MIME 表：扩展名（不含点）→ Content-Type。文本类直接带 charset ⇒ 发送侧不必再拼。
struct MimeEntry {
    const char* ext;
    const char* type;
};

const MimeEntry kMimeTable[] = {
    {"html", "text/html; charset=utf-8"},
    {"htm", "text/html; charset=utf-8"},
    {"css", "text/css; charset=utf-8"},
    {"js", "text/javascript; charset=utf-8"},
    {"mjs", "text/javascript; charset=utf-8"},
    {"json", "application/json; charset=utf-8"},
    {"xml", "application/xml; charset=utf-8"},
    {"svg", "image/svg+xml; charset=utf-8"},
    {"md", "text/markdown; charset=utf-8"},
    {"txt", "text/plain; charset=utf-8"},
    {"png", "image/png"},
    {"jpg", "image/jpeg"},
    {"jpeg", "image/jpeg"},
    {"gif", "image/gif"},
    {"webp", "image/webp"},
    {"ico", "image/x-icon"},
    {"woff", "font/woff"},
    {"woff2", "font/woff2"},
    {"ttf", "font/ttf"},
    {"otf", "font/otf"},
    {"wasm", "application/wasm"},
    {"pdf", "application/pdf"},
};

// 取小写扩展名（不含点）；无扩展名返回空串。
std::string lowerExtension(const std::string& file_path) {
    const size_t slash = file_path.find_last_of("/\\");
    const size_t dot = file_path.find_last_of('.');
    if (dot == std::string::npos) return "";
    if (slash != std::string::npos && dot < slash) return "";
    std::string ext = file_path.substr(dot + 1);
    for (auto& ch : ext) ch = (char)std::tolower((unsigned char)ch);
    return ext;
}

}  // anonymous

// 解析请求行：取方法与 query；目标路径不是 /static ⇒ 返回 false。
bool parseStaticRequest(const std::string& headerBlock, StaticRequest& out) {
    out = StaticRequest();
    size_t eol = headerBlock.find("\r\n");
    if (eol == std::string::npos) eol = headerBlock.find('\n');
    if (eol == std::string::npos) return false;
    const std::string line = headerBlock.substr(0, eol);
    const size_t sp1 = line.find(' ');
    if (sp1 == std::string::npos) return false;
    const size_t sp2 = line.find(' ', sp1 + 1);
    if (sp2 == std::string::npos) return false;
    out.method = line.substr(0, sp1);
    const std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    const size_t q = target.find('?');
    const std::string path = (q == std::string::npos) ? target : target.substr(0, q);
    if (path != "/static") return false;
    if (q != std::string::npos) out.query = target.substr(q + 1);
    return true;
}

// 解 %XX 转义；非法转义与截断的 '%' 原样保留（宁可回原值也不要静默吞字符）。
std::string urlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%' || i + 2 >= s.size()) {
            out.push_back(s[i]);
            continue;
        }
        const int hi = hexVal(s[i + 1]);
        const int lo = hexVal(s[i + 2]);
        if (hi < 0 || lo < 0) {
            out.push_back(s[i]);
            continue;
        }
        out.push_back((char)((hi << 4) | lo));
        i += 2;
    }
    return out;
}

// 按扩展名查 MIME 表；查不到给 application/octet-stream（浏览器自行嗅探）。
std::string mimeTypeFor(const std::string& file_path) {
    const std::string ext = lowerExtension(file_path);
    for (const auto& e : kMimeTable) {
        if (ext == e.ext) return e.type;
    }
    return "application/octet-stream";
}

}  // namespace httpstatic
}  // namespace midware
