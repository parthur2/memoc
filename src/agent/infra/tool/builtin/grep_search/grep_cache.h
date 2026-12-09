// builtin/grep_search/grep_cache.h —— grep_search 结果的「超限缓存」：落文件 + 凭短码分页读回。
// 缓存目录 = <项目目录>/memoc/tmp/tools/grep_search/（可用环境变量 MEMOC_GREP_CACHE_DIR 覆盖）。
// 缓存文件超过 1 天自动清理（每次写缓存时顺手清一遍）。
#pragma once

#include <cstdint>
#include <string>

namespace agent::infra::builtin::grep_cache {

// 缓存目录（相对项目目录）—— 同时用作 grep_search「搜索时自我排除」的路径。
inline constexpr const char* kCacheDirRel = "memoc/tmp/tools/grep_search";

// 缓存目录（绝对路径）；项目目录为空 ⇒ 空串。
std::string cacheDir(const std::string& project_dir);

// 把内容写进缓存，返回短串码（失败 ⇒ 空串）。
// 参数：dir = 缓存目录；key = 短码（调用方用请求参数的 MD5 短码）；content = 全文；err = 失败原因。
std::string write(const std::string& dir, const std::string& key, const std::string& content,
                  std::string* err);

// 按短码读一段内容（offset/limit = 字节偏移与字节数；offset<0 ⇒ 从头读）。
// 参数：dir = 缓存目录；key = 短码；offset/limit = 读取窗口；tolBytes = 补齐整行的容差；
//       out = 内容；nextOffset = 下一段的**真实**起点（硬截断时 = 截断位置）；wholeLine = 是否整行读完。
// 返回：true = 读到（out 可能为空串 = 窗口在末尾之外）；false = 失败（err 有原因）。
bool read(const std::string& dir, const std::string& key, long long offset, long long limit,
          long long tolBytes, std::string* out, std::size_t* nextOffset, bool* wholeLine,
          std::string* err);

// 缓存文件的总字节数（读不到 ⇒ -1）。
long long totalBytes(const std::string& dir, const std::string& key);

// 清理过期缓存（超过 maxAgeHours 小时的文件删除）。
// 参数：dir = 缓存目录；maxAgeHours = 保留时长（默认 24 = 一天）。
int purgeExpired(const std::string& dir, int maxAgeHours = 24);

}  // namespace agent::infra::grep_cache
