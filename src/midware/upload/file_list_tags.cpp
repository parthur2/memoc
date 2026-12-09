// file_list_tags.cpp —— <filelist> 标签的扫描与属性解析（不碰文件系统）。
#include "upload_internal.h"

#include <cctype>
#include <string>

namespace midware {
namespace upload {
namespace {

// 读一个属性值：引号包裹或裸串。返回 false = 解析不到。
bool readAttrValue(const std::string& t, size_t& p, std::string* out) {
    while (p < t.size() && std::isspace(static_cast<unsigned char>(t[p]))) p++;
    if (p >= t.size()) return false;
    const char q = t[p];
    if (q == '"' || q == '\'') {
        p++;
        const size_t start = p;
        while (p < t.size() && t[p] != q) p++;
        if (p >= t.size()) return false;
        *out = t.substr(start, p - start);
        p++;
        return true;
    }
    const size_t start = p;
    while (p < t.size() && !std::isspace(static_cast<unsigned char>(t[p])) &&
           t[p] != '>' && t[p] != '/')
        p++;
    if (p == start) return false;
    *out = t.substr(start, p - start);
    return true;
}

// 解析标签属性段（"<filelist" 之后、">" 之前的内容）。
void parseAttrs(const std::string& attrs, FileRef* ref) {
    size_t p = 0;
    while (p < attrs.size()) {
        while (p < attrs.size() && std::isspace(static_cast<unsigned char>(attrs[p]))) p++;
        if (p >= attrs.size()) break;
        const size_t ns = p;
        while (p < attrs.size() && attrs[p] != '=' &&
               !std::isspace(static_cast<unsigned char>(attrs[p])))
            p++;
        const std::string name = attrs.substr(ns, p - ns);
        while (p < attrs.size() && std::isspace(static_cast<unsigned char>(attrs[p]))) p++;
        if (name.empty() || p >= attrs.size() || attrs[p] != '=') {
            if (p == ns) p++;
            continue;
        }
        p++;
        std::string value;
        if (!readAttrValue(attrs, p, &value)) break;
        if (name == "src") ref->path = value;
        else if (name == "type") ref->type = value;
    }
}

}  // namespace

// 找下一个 <filelist> 标签；闭合形式两种都认：</filelist> 与 <filelist/>。
bool nextFileListTag(const std::string& t, size_t from, size_t* begin, size_t* end,
                     FileRef* ref) {
    const size_t open = t.find("<filelist", from);
    if (open == std::string::npos) return false;
    const size_t p = open + 9;
    if (p < t.size() && t[p] != '>' && t[p] != '/' &&
        !std::isspace(static_cast<unsigned char>(t[p])))
        return false;
    const size_t gt = t.find('>', p);
    if (gt == std::string::npos) return false;
    const std::string attrs = t.substr(p, gt - p);
    const bool selfClose = !attrs.empty() && attrs.back() == '/';
    ref->path.clear();
    ref->type.clear();
    parseAttrs(attrs, ref);

    size_t closeEnd = gt + 1;
    if (!selfClose) {
        const size_t c1 = t.find("</filelist>", gt + 1);
        const size_t c2 = t.find("<filelist/>", gt + 1);
        size_t c = c1;
        if (c1 == std::string::npos || (c2 != std::string::npos && c2 < c1)) c = c2;
        if (c == std::string::npos) return false;
        closeEnd = c + 10;
    }
    *begin = open;
    *end = closeEnd;
    return true;
}

}  // namespace upload
}  // namespace midware
