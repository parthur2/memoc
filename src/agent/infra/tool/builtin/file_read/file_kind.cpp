// builtin/file_read/file_kind.cpp —— 文件类型判定实现。
#include "infra/tool/builtin/file_read/file_kind.h"

#include "../../../../../utils/support/path_util.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace agent::infra::builtin::file_read {

namespace {

/// 读文件头（最多 head_bytes 字节）与总字节数；文件读不到 ⇒ 头为空。
std::string readHead(const std::string& abs_path, long long* total) {
    std::ifstream f(memoc::util::utf8Path(abs_path), std::ios::binary);
    if (!f) return std::string();
    f.seekg(0, std::ios::end);
    const std::streamoff size = f.tellg();
    if (total) *total = (long long)size;
    f.seekg(0, std::ios::beg);
    std::string head;
    head.resize(8192);
    f.read(&head[0], (std::streamsize)head.size());
    head.resize((size_t)f.gcount());
    return head;
}

/// 小写扩展名（不含点）；没有扩展名 ⇒ 空串。
std::string extOf(const std::string& abs_path) {
    const std::string name = memoc::util::baseName(abs_path);
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return std::string();
    std::string ext = name.substr(dot + 1);
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    return ext;
}

/// 是否在给定扩展名集合里。
bool inSet(const std::string& ext, const std::vector<std::string>& set) {
    for (const std::string& e : set) {
        if (ext == e) return true;
    }
    return false;
}

/// PNG 尺寸（IHDR 在第 16 字节起，宽高各 4 字节大端）；不是 PNG ⇒ 空串。
std::string pngSize(const std::string& head) {
    const unsigned char sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (head.size() < 24) return std::string();
    for (int i = 0; i < 8; ++i) {
        if ((unsigned char)head[i] != sig[i]) return std::string();
    }
    const unsigned char* p = (const unsigned char*)head.data() + 16;
    const unsigned long w = ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
                           ((unsigned long)p[2] << 8) | p[3];
    const unsigned long h = ((unsigned long)p[4] << 24) | ((unsigned long)p[5] << 16) |
                           ((unsigned long)p[6] << 8) | p[7];
    return std::to_string(w) + "x" + std::to_string(h);
}

/// JPEG 尺寸（找 SOFn 段）；不是 JPEG ⇒ 空串。
std::string jpegSize(const std::string& head) {
    if (head.size() < 4 || (unsigned char)head[0] != 0xFF || (unsigned char)head[1] != 0xD8)
        return std::string();
    size_t i = 2;
    while (i + 9 < head.size()) {
        if ((unsigned char)head[i] != 0xFF) {
            ++i;
            continue;
        }
        const unsigned char marker = (unsigned char)head[i + 1];
        if (marker == 0xD8 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            i += 2;
            continue;
        }
        const size_t seglen = ((size_t)(unsigned char)head[i + 2] << 8) |
                              (size_t)(unsigned char)head[i + 3];
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 &&
            marker != 0xCC) {
            const unsigned char* p = (const unsigned char*)head.data() + i + 5;
            const unsigned long h = ((unsigned long)p[1] << 8) | p[2];
            const unsigned long w = ((unsigned long)p[3] << 8) | p[4];
            return std::to_string(w) + "x" + std::to_string(h);
        }
        if (seglen < 2) break;
        i += 2 + seglen;
    }
    return std::string();
}

/// 内容里有没有 "<svg"（无扩展名的 svg 文件靠它认出来）。
bool looksLikeSvg(const std::string& head) {
    std::string low;
    low.reserve(head.size());
    for (char c : head) low += (char)std::tolower((unsigned char)c);
    return low.find("<svg") != std::string::npos;
}

/// 内容里有没有 NUL 字节（有 ⇒ 二进制）。
bool hasNul(const std::string& head) {
    return head.find('\0') != std::string::npos;
}

}  // namespace

FileInfo inspectFile(const std::string& abs_path) {
    FileInfo info;
    long long total = 0;
    const std::string head = readHead(abs_path, &total);
    info.bytes = total;
    const std::string ext = extOf(abs_path);
    if (inSet(ext, {"md", "markdown", "mdown", "mdx"})) {
        info.kind = FileKind::Markdown;
        info.label = "markdown";
        return info;
    }
    if (ext == "svg" || looksLikeSvg(head)) {
        info.kind = FileKind::Svg;
        info.label = "svg";
        return info;
    }
    if (inSet(ext, {"png", "jpg", "jpeg", "gif", "bmp", "webp", "ico", "tif", "tiff"})) {
        info.kind = FileKind::Image;
        info.label = "image";
        std::string size = pngSize(head);
        if (size.empty()) size = jpegSize(head);
        info.detail = size.empty() ? "" : ("尺寸 " + size);
        return info;
    }
    if (hasNul(head)) {
        info.kind = FileKind::Binary;
        info.label = "binary";
        return info;
    }
    info.kind = FileKind::Text;
    info.label = "text";
    return info;
}

}  // namespace agent::infra::builtin::file_read
