// file_payload.cpp —— 附件字节的读取与编码（10MB 上限 / 截断 / base64）。
#include "upload_internal.h"

#include "../../utils/support/base64.h"
#include "../../utils/support/path_util.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace midware {
namespace upload {
namespace {

// 读文件最多 cap 字节；*truncated 标记「文件比 cap 大」。
bool readCapped(const std::string& path, size_t cap, std::string* out, bool* truncated) {
    std::error_code ec;
    const std::filesystem::path fp = memoc::util::utf8Path(path);
    if (!std::filesystem::exists(fp, ec) || ec) return false;
    if (!std::filesystem::is_regular_file(fp, ec) || ec) return false;
    const auto sz = std::filesystem::file_size(fp, ec);
    if (ec) return false;
    const size_t want = static_cast<size_t>(std::min<uintmax_t>(sz, cap + 1));
    std::ifstream f(fp, std::ios::binary);
    if (!f) return false;
    out->assign(want, '\0');
    if (want > 0) f.read(&(*out)[0], static_cast<std::streamsize>(want));
    out->resize(static_cast<size_t>(f.gcount() < 0 ? 0 : f.gcount()));
    if (truncated) *truncated = sz > cap;
    return true;
}

}  // namespace

bool looksBinary(const std::string& data) {
    const size_t n = std::min<size_t>(data.size(), 4096);
    for (size_t i = 0; i < n; i++) {
        if (data[i] == '\0') return true;
    }
    return false;
}

bool fileToText(const std::string& path, std::string* out_text, std::string* note) {
    std::string data;
    bool truncated = false;
    if (!readCapped(path, kMaxFileBytes, &data, &truncated)) return false;
    if (truncated) {
        data.resize(kMaxFileBytes);
        *note = "文件超过 10MB，已截断到 10MB";
    }
    *out_text = data;
    return true;
}

bool fileToDataUri(const std::string& path, std::string* out_uri, std::string* note) {
    std::string data;
    bool truncated = false;
    if (!readCapped(path, kMaxFileBytes, &data, &truncated)) return false;
    std::string mime = imageMimeOf(path);
    if (truncated) {
        std::string jpg;
        std::string err;
        const bool okJpg = !mime.empty() && compressToJpeg(path, &jpg, &err) &&
                           jpg.size() <= kMaxFileBytes;
        if (okJpg) {
            data = jpg;
            mime = "image/jpeg";
            *note = "图片超过 10MB，已压缩成 jpeg";
        } else {
            data.resize(kMaxFileBytes);
            *note = mime.empty() ? "文件超过 10MB，已截断到 10MB"
                                  : "图片超过 10MB 且压缩失败，已截断到 10MB";
        }
    }
    if (mime.empty()) mime = "application/octet-stream";
    *out_uri = "data:" + mime + ";base64," + memoc::util::base64Encode(data);
    return true;
}

}  // namespace upload
}  // namespace midware
