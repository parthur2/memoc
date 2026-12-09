// builtin/grep_search/grep_cache.cpp —— grep 结果缓存的落盘 / 读回 / 过期清理。
#include "infra/tool/builtin/grep_search/grep_cache.h"

#include "../../../../../utils/support/path_util.h"
#include "../../../../../utils/support/text_util.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace agent::infra::builtin::grep_cache {

namespace {

// 缓存文件的扩展名（正文 .txt + 元信息 .meta）。
constexpr const char* kBodyExt = ".txt";
constexpr const char* kMetaExt = ".meta";

// 短码只允许十六进制字符（防止路径穿越：缓存键来自模型给的参数）。
bool validKey(const std::string& key) {
    if (key.empty() || key.size() > 32) return false;
    for (char c : key) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!hex) return false;
    }
    return true;
}

// 缓存根目录：环境变量优先；否则 <项目目录>/memoc/tmp/tools/grep_search。
std::string resolveDir(const std::string& project_dir) {
    if (const char* env = std::getenv("MEMOC_GREP_CACHE_DIR")) {
        if (env[0] != '\0') return std::string(env);
    }
    if (project_dir.empty()) return std::string();
    return project_dir + "/" + kCacheDirRel;
}

}  // namespace

std::string cacheDir(const std::string& project_dir) {
    return resolveDir(project_dir);
}

std::string write(const std::string& dir, const std::string& key, const std::string& content,
                  std::string* err) {
    if (dir.empty()) {
        if (err) *err = "缓存目录未确定（会话没有项目目录）";
        return std::string();
    }
    if (!validKey(key)) {
        if (err) *err = "非法缓存短码: " + key;
        return std::string();
    }
    std::error_code ec;
    std::filesystem::create_directories(memoc::util::utf8Path(dir), ec);
    if (ec) {
        if (err) *err = "建缓存目录失败: " + dir + "（" + ec.message() + "）";
        return std::string();
    }
    const std::string body = dir + "/" + key + kBodyExt;
    std::ofstream f(memoc::util::utf8Path(body), std::ios::binary | std::ios::trunc);
    if (!f) {
        if (err) *err = "写缓存文件失败: " + body;
        return std::string();
    }
    f.write(content.data(), (std::streamsize)content.size());
    f.close();
    // 元信息：创建时间（毫秒）+ 总字节数 ⇒ 读回时能报「总长 / 已读」。
    const long long now_ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::ofstream m(memoc::util::utf8Path(dir + "/" + key + kMetaExt),
                    std::ios::binary | std::ios::trunc);
    if (m) {
        m << "created_ms=" << now_ms << "\nbytes=" << content.size() << "\n";
    }
    purgeExpired(dir);
    return key;
}

bool read(const std::string& dir, const std::string& key, long long offset, long long limit,
          long long tolBytes, std::string* out, std::size_t* nextOffset, bool* wholeLine,
          std::string* err) {
    if (out) out->clear();
    if (nextOffset) *nextOffset = 0;
    if (wholeLine) *wholeLine = false;
    if (dir.empty()) {
        if (err) *err = "缓存目录未确定";
        return false;
    }
    if (!validKey(key)) {
        if (err) *err = "非法缓存短码: " + key;
        return false;
    }
    const std::string body = dir + "/" + key + kBodyExt;
    std::ifstream f(memoc::util::utf8Path(body), std::ios::binary);
    if (!f) {
        if (err) *err = "缓存不存在或已过期: " + key;
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const std::size_t start = offset > 0 ? (std::size_t)offset : 0;
    if (start >= content.size()) {
        if (out) *out = std::string();
        if (nextOffset) *nextOffset = start;
        return true;
    }
    // 按整行取一段（末行读完整）；补齐整行超容差 ⇒ 按字节硬截断（切点落在 UTF-8 字符边界上）。
    const std::size_t cap = limit > 0 ? (std::size_t)limit : content.size();
    const memoc::util::LineSlice sl = memoc::util::sliceByLines(content, start, cap,
                                                                 (std::size_t)(tolBytes > 0 ? tolBytes : 0));
    if (out) *out = sl.text;
    if (nextOffset) *nextOffset = sl.next;
    if (wholeLine) *wholeLine = sl.whole_line;
    return true;
}

long long totalBytes(const std::string& dir, const std::string& key) {
    if (dir.empty() || !validKey(key)) return -1;
    std::error_code ec;
    const auto sz = std::filesystem::file_size(memoc::util::utf8Path(dir + "/" + key + kBodyExt), ec);
    if (ec) return -1;
    return (long long)sz;
}

int purgeExpired(const std::string& dir, int maxAgeHours) {
    if (dir.empty()) return 0;
    std::error_code ec;
    if (!std::filesystem::is_directory(memoc::util::utf8Path(dir), ec)) return 0;
    const auto now = std::filesystem::file_time_type::clock::now();
    const auto cutoff = now - std::chrono::hours(maxAgeHours > 0 ? maxAgeHours : 24);
    int removed = 0;
    for (const auto& entry : std::filesystem::directory_iterator(memoc::util::utf8Path(dir), ec)) {
        if (ec) break;
        std::error_code fec;
        const auto mt = std::filesystem::last_write_time(entry.path(), fec);
        if (fec) continue;
        if (mt < cutoff) {
            std::error_code rec;
            if (std::filesystem::remove(entry.path(), rec)) ++removed;
        }
    }
    return removed;
}

}  // namespace agent::infra::builtin::grep_cache
